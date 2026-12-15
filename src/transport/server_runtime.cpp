#include "transport/server.hpp"
#include "transport/server_internal.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/observability.hpp"

#include <drogon/drogon.h>

#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace hub::transport {
namespace {

using ResponseCallback = std::function<void(const drogon::HttpResponsePtr&)>;

class WorkerPool {
  public:
    WorkerPool(std::size_t worker_count, std::size_t capacity) : capacity_(capacity) {
        for (std::size_t i = 0; i < worker_count; ++i) {
            workers_.emplace_back([this] {
                for (;;) {
                    std::function<void()> task;
                    {
                        std::unique_lock lock(mutex_);
                        ready_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                        if (tasks_.empty() && stopping_) {
                            return;
                        }
                        task = std::move(tasks_.front());
                        tasks_.pop();
                    }
                    task();
                }
            });
        }
    }

    ~WorkerPool() { StopAndDrain(); }

    bool Submit(std::function<void()> task) {
        {
            std::lock_guard lock(mutex_);
            if (stopping_ || tasks_.size() >= capacity_) {
                return false;
            }
            tasks_.push(std::move(task));
        }
        ready_.notify_one();
        return true;
    }

    void StopAndDrain() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& worker : workers_) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }

  private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::queue<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    std::size_t capacity_;
    bool stopping_{};
};

}  // namespace

drogon::HttpResponsePtr LivenessResponse(const std::string& request_id) {
    Json::Value body(Json::objectValue);
    body["status"] = "ok";
    return JsonResponse(body, 200, request_id);
}

int RunHttpServer(std::shared_ptr<Application> application, const std::string& host,
                  std::uint16_t port) {
    auto pool = std::make_shared<WorkerPool>(4, 128);
    auto git_pool = std::make_shared<WorkerPool>(2, 16);
    drogon::app().setThreadNum(2).setClientMaxBodySize(kMaxTransportBodySize)
        .setClientMaxMemoryBodySize(kMaxTransportBodySize).addListener(host, port);
    drogon::app().registerHandlerViaRegex(
        "/.*",
        [application, pool, git_pool](const drogon::HttpRequestPtr& request,
                                      ResponseCallback&& callback) {
            const auto request_id = platform::NewId();
            const auto started = std::chrono::steady_clock::now();
            const auto transport = platform::TransportCategory(request->path());
            platform::RecordHttpStarted();
            auto completion = std::make_shared<ResponseCallback>(
                [callback = std::move(callback), started, transport](const drogon::HttpResponsePtr& response) {
                    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
                    const int status = static_cast<int>(response->statusCode());
                    platform::RecordHttpCompleted(transport, status, seconds);
                    platform::LogEvent("info", "http.completed", {{"transport", transport},
                        {"status", std::to_string(status)}, {"duration_ms", std::to_string(seconds * 1000)}});
                    callback(response);
                });
            if (request->method() == drogon::Get && request->path() == "/health/live") {
                platform::RequestScope scope({request_id, {}});
                (*completion)(LivenessResponse(request_id));
                return;
            }
            const bool git = std::string_view(request->path()).rfind("/git/", 0) == 0;
            const bool accepted = (git ? git_pool : pool)->Submit(
                [application, request, request_id, completion, transport] {
                    platform::RequestScope scope({request_id, {}});
                    drogon::HttpResponsePtr response;
                    try {
                        response = Dispatch(*application, request, request_id);
                    } catch (const ApiError& error) {
                        platform::LogEvent("warn", "http.api_error", {{"error_code", error.code()},
                            {"status", std::to_string(error.status())}, {"transport", transport}});
                        application->RecordRequestFailure(transport, error.status());
                        response = ErrorResponse(error.status(), error.code(), error.what(), request_id);
                    } catch (...) {
                        platform::LogEvent("error", "http.unknown_exception", {{"transport", transport}});
                        application->RecordRequestFailure(transport, 500);
                        response = ErrorResponse(500, "INTERNAL_ERROR",
                                                 "An internal error occurred", request_id);
                    }
                    (*completion)(response);
                });
            if (!accepted) {
                platform::RequestScope scope({request_id, {}});
                platform::RecordQueueRejected(git);
                platform::LogEvent("warn", "http.queue_rejected", {{"queue", git ? "git" : "api"}});
                (*completion)(ErrorResponse(429, "CAPACITY_LIMIT", "Request queue is full", request_id));
            }
        },
        {drogon::Get, drogon::Post, drogon::Put, drogon::Patch, drogon::Delete,
         drogon::Options, drogon::Head});
    drogon::app().setCustomErrorHandler([](drogon::HttpStatusCode status) {
        const auto request_id = platform::NewId();
        platform::RequestScope scope({request_id, {}});
        const int code = static_cast<int>(status);
        platform::RecordHttpStarted();
        platform::RecordHttpCompleted("other", code, 0);
        platform::LogEvent("warn", "http.transport_rejected", {{"status", std::to_string(code)}});
        platform::LogEvent("info", "http.completed", {{"transport", "other"}, {"status", std::to_string(code)}});
        if (code == 413) {
            return ErrorResponse(413, "PAYLOAD_TOO_LARGE", "Request body exceeds 128 MiB", request_id);
        }
        if (code == 404) {
            return ErrorResponse(404, "NOT_FOUND", "Route not found", request_id);
        }
        return ErrorResponse(code, "INVALID_ARGUMENT", "The HTTP request was rejected", request_id);
    });
    const auto drain = [pool, git_pool] {
        pool->StopAndDrain();
        git_pool->StopAndDrain();
        drogon::app().quit();
    };
    drogon::app().setTermSignalHandler(drain).setIntSignalHandler(drain);
    drogon::app().registerBeginningAdvice([] { platform::LogEvent("info", "server.started"); });
    drogon::app().run();
    pool->StopAndDrain();
    git_pool->StopAndDrain();
    platform::LogEvent("info", "server.stopped");
    return 0;
}

}  // namespace hub::transport
