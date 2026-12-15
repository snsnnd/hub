#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/process.hpp"
#include "platform/runner_paths.hpp"

#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <json/json.h>
#include <trantor/net/EventLoopThread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Endpoint {
    std::string host;
    std::uint16_t port{80};
};

struct Response {
    int status{};
    std::string body;
};

struct Options {
    std::string server;
    std::string token;
    std::string name;
    fs::path work_dir;
    bool once{};
    int poll_seconds{2};
};

[[noreturn]] void Fail(const std::string& message) {
    std::cerr << "hub-runner: " << message << '\n';
    std::exit(1);
}

Endpoint ParseEndpoint(const std::string& text) {
    constexpr std::string_view prefix = "http://";
    if (text.rfind(prefix, 0) != 0) Fail("--server must be an http:// URL");
    auto rest = text.substr(prefix.size());
    const auto slash = rest.find('/');
    if (slash != std::string::npos) rest = rest.substr(0, slash);
    Endpoint endpoint;
    const auto colon = rest.rfind(':');
    if (colon == std::string::npos) {
        endpoint.host = rest;
    } else {
        endpoint.host = rest.substr(0, colon);
        const auto value = std::stoul(rest.substr(colon + 1));
        if (value == 0 || value > 65535) Fail("Invalid --server port");
        endpoint.port = static_cast<std::uint16_t>(value);
    }
    if (endpoint.host.empty()) Fail("Invalid --server URL");
    return endpoint;
}

class Client {
public:
    Client(const Endpoint& endpoint, std::string token)
        : token_(std::move(token)) {
        loop_.run();
        client_ = drogon::HttpClient::newHttpClient(endpoint.host, endpoint.port, false, loop_.getLoop());
    }

    Response Send(const std::string& method, const std::string& path,
                  const std::string& body = {}, const std::string& content_type = {},
                  const std::map<std::string, std::string>& headers = {}, double timeout = 60) {
        auto request = drogon::HttpRequest::newHttpRequest();
        request->setMethod(method == "GET" ? drogon::Get : method == "PUT" ? drogon::Put : drogon::Post);
        request->setPathEncode(false);
        request->setPath(path);
        request->addHeader("authorization", "Bearer " + token_);
        request->addHeader("accept", "application/json, application/x-tar, */*");
        for (const auto& [name, value] : headers) request->addHeader(name, value);
        if (!content_type.empty()) request->setContentTypeString(content_type);
        if (!body.empty()) request->setBody(body);
        std::lock_guard<std::mutex> lock(mutex_);
        auto [result, response] = client_->sendRequest(request, timeout);
        if (result != drogon::ReqResult::Ok || response == nullptr) {
            throw std::runtime_error("HTTP request failed");
        }
        return {static_cast<int>(response->statusCode()), std::string(response->body())};
    }

private:
    std::string token_;
    trantor::EventLoopThread loop_;
    drogon::HttpClientPtr client_;
    std::mutex mutex_;
};

Json::Value ParseJson(const std::string& text) {
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["strictRoot"] = true;
    builder["failIfExtra"] = true;
    Json::Value value;
    std::string errors;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(text.data(), text.data() + text.size(), &value, &errors)) {
        throw std::runtime_error("Invalid JSON from server");
    }
    return value;
}

void RequireStatus(const Response& response, int expected, const char* what) {
    if (response.status != expected) {
        throw std::runtime_error(std::string(what) + " failed with status " +
                                 std::to_string(response.status) + ": " + response.body.substr(0, 512));
    }
}

std::string JsonBody(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}

class LogUploader {
public:
    LogUploader(Client& client, std::string attempt_id, std::int64_t fencing)
        : client_(client), attempt_id_(std::move(attempt_id)), fencing_(fencing) {}

    void Write(const std::string& stream, const std::string& text) {
        for (std::size_t offset = 0; offset < text.size(); offset += kChunk) {
            std::size_t end = std::min(text.size(), offset + kChunk);
            // Do not split a UTF-8 sequence across log entries.
            while (end < text.size() && end > offset &&
                   (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
                --end;
            }
            const auto part = text.substr(offset, end - offset);
            Json::Value body(Json::objectValue);
            body["sequence"] = Json::Int64(sequence_++);
            body["stream"] = stream;
            body["text"] = part;
            const auto response = client_.Send(
                "POST", "/api/v1/runner/attempts/" + attempt_id_ + "/logs", JsonBody(body),
                "application/json", {{"X-Fencing-Token", std::to_string(fencing_)}});
            RequireStatus(response, 204, "log upload");
        }
    }

private:
    static constexpr std::size_t kChunk = 60 * 1024;
    Client& client_;
    std::string attempt_id_;
    std::int64_t fencing_;
    std::int64_t sequence_{1};
};

std::string PathString(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

fs::path CheckedArtifactPath(const fs::path& workspace, const fs::path& relative) {
    hub::platform::ValidatePortableRelativePath(PathString(relative), "artifact path");
    auto full = workspace;
    for (const auto& segment : relative) {
        full /= segment;
        std::error_code error;
        const auto status = fs::symlink_status(full, error);
        if (error && error != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("Unable to inspect artifact path");
        }
        if (fs::is_symlink(status)) throw std::runtime_error("Artifact links are not allowed");
    }
    // Also protects against Windows junctions/reparse points resolving outside the workspace.
    const auto root = fs::weakly_canonical(workspace);
    const auto resolved = fs::weakly_canonical(full);
    auto root_part = root.begin();
    auto file_part = resolved.begin();
    for (; root_part != root.end(); ++root_part, ++file_part) {
        if (file_part == resolved.end() || *root_part != *file_part) {
            throw std::runtime_error("Artifact path escapes workspace");
        }
    }
    return full;
}

std::vector<fs::path> ArtifactFiles(const fs::path& workspace, const fs::path& relative) {
    std::vector<fs::path> files;
    const auto full = CheckedArtifactPath(workspace, relative);
    if (!fs::exists(full)) return files;
    if (fs::is_regular_file(full)) return {relative};
    if (!fs::is_directory(full)) return files;
    for (const auto& entry : fs::recursive_directory_iterator(full)) {
        const auto file = entry.path().lexically_relative(workspace);
        CheckedArtifactPath(workspace, file);
        if (entry.is_regular_file()) {
            files.push_back(file);
            if (files.size() > 100) throw std::runtime_error("Too many artifact files");
        }
    }
    return files;
}

class Heartbeat {
public:
    Heartbeat(Client& client, std::string attempt_id, std::int64_t fencing, std::atomic<bool>& cancel)
        : thread_([this, &client, attempt_id = std::move(attempt_id), fencing, &cancel]
                  (std::stop_token stop) {
            std::unique_lock lock(mutex_);
            while (!wake_.wait_for(lock, stop, std::chrono::seconds(20), [] { return false; })) {
                if (stop.stop_requested()) break;
                lock.unlock();
                try {
                    const auto response = client.Send(
                        "POST", "/api/v1/runner/attempts/" + attempt_id + "/heartbeat", "{}",
                        "application/json", {{"X-Fencing-Token", std::to_string(fencing)}}, 10);
                    if (response.status == 200) {
                        if (ParseJson(response.body)["cancel_requested"].asBool()) cancel.store(true);
                    } else if (response.status == 409 || response.status == 401 || response.status == 403) {
                        // A lost lease or revoked credential must stop the currently running step.
                        cancel.store(true);
                    }
                } catch (const std::exception&) {
                }
                lock.lock();
            }
        }) {}

    ~Heartbeat() { Stop(); }
    void Stop() {
        thread_.request_stop();
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::jthread thread_;
};

int RunOnce(Client& client, const Options& options, const fs::path& root) {
    const auto claim = client.Send("POST", "/api/v1/runner/claim", "{}", "application/json");
    if (claim.status == 204) return 0;
    if (claim.status != 200) {
        std::cerr << "hub-runner: claim failed with status " << claim.status << '\n';
        return 1;
    }
    const auto claimed = ParseJson(claim.body);
    const std::string job_id = claimed["id"].asString();
    const std::string attempt_id = claimed["attempt_detail"]["id"].asString();
    const std::int64_t fencing = claimed["attempt_detail"]["fencing_token"].asInt64();
    const auto pipeline = ParseJson(claimed["pipeline_json"].asString());
    std::cout << "hub-runner: claimed job " << job_id << " attempt " << attempt_id << '\n';

    hub::platform::ValidatePortableRelativePath(attempt_id, "attempt id");
    if (attempt_id.find('/') != std::string::npos) throw std::runtime_error("Invalid attempt id");
    if (pipeline.isMember("artifact_paths")) {
        for (const auto& path : pipeline["artifact_paths"]) {
            hub::platform::ValidatePortableRelativePath(path.asString(), "artifact path");
        }
    }
    const auto workspace = root / fs::u8path(attempt_id);
    std::error_code error;
    if (!fs::create_directory(workspace, error) || error) {
        throw std::runtime_error("Unable to create a fresh workspace");
    }

    try {
        const auto source = client.Send(
            "GET", "/api/v1/runner/attempts/" + attempt_id + "/source", {}, {}, {}, 300);
        RequireStatus(source, 200, "source export");
        const auto archive = workspace / "source.tar";
        {
            std::ofstream output(archive, std::ios::binary | std::ios::trunc);
            output.write(source.body.data(), static_cast<std::streamsize>(source.body.size()));
        }
        const auto extract = hub::platform::RunProcess(
            {{"tar", "-xf", PathString(archive), "-C", PathString(workspace)}, {}, {}, 1024 * 1024,
             std::chrono::seconds(120)});
        if (extract.exit_code != 0) {
            throw std::runtime_error("Unable to extract source archive: " + extract.error);
        }
        fs::remove(archive, error);

        RequireStatus(client.Send("POST", "/api/v1/runner/attempts/" + attempt_id + "/start", "{}",
                                  "application/json", {{"X-Fencing-Token", std::to_string(fencing)}}),
                      204, "start");

        LogUploader logs(client, attempt_id, fencing);
        logs.Write("system", "hub-runner started attempt " + attempt_id + "\n");

        std::atomic<bool> cancel{false};
        Heartbeat heartbeat(client, attempt_id, fencing, cancel);

        std::string state = "succeeded";
        std::string error_code;
        std::string error_message;
        int exit_code = 0;
        std::int64_t step_index = 0;
        for (const auto& step : pipeline["steps"]) {
            ++step_index;
            if (cancel.load()) {
                state = "canceled";
                break;
            }
            std::vector<std::string> arguments;
            arguments.push_back(step["executable"].asString());
            if (step.isMember("args")) {
                for (const auto& argument : step["args"]) arguments.push_back(argument.asString());
            }
            const auto timeout_seconds = step.isMember("timeout_seconds")
                                             ? step["timeout_seconds"].asInt()
                                             : 1800;
            logs.Write("system", "step " + std::to_string(step_index) + ": " +
                                     step["executable"].asString() + "\n");
            hub::platform::ProcessResult result;
            try {
                result = hub::platform::RunProcess(
                    {arguments, {}, {}, 256 * 1024, std::chrono::seconds(timeout_seconds),
                     workspace, &cancel});
            } catch (const hub::ApiError& error) {
                state = error.code() == "PROCESS_CANCELED" || cancel.load() ? "canceled" : "failed";
                error_code = error.code();
                error_message = "step " + std::to_string(step_index) + " could not run";
                logs.Write("system", error_message + "\n");
                break;
            }
            if (!result.output.empty()) logs.Write("stdout", result.output);
            if (!result.error.empty()) logs.Write("stderr", result.error);
            if (cancel.load()) {
                state = "canceled";
                break;
            }
            if (result.exit_code != 0) {
                state = "failed";
                error_code = "STEP_FAILED";
                error_message = "step " + std::to_string(step_index) + " exited with " +
                                std::to_string(result.exit_code);
                exit_code = result.exit_code;
                break;
            }
        }

        if (state == "succeeded" && pipeline.isMember("health_check")) {
            const auto& health = pipeline["health_check"];
            if (!health.isObject() || !health.isMember("executable") ||
                !health["executable"].isString()) {
                state = "failed";
                error_code = "HEALTH_CHECK_FAILED";
                error_message = "health_check must declare an executable";
                logs.Write("system", error_message + "\n");
            } else {
                std::vector<std::string> arguments;
                arguments.push_back(health["executable"].asString());
                if (health.isMember("args")) {
                    for (const auto& argument : health["args"]) {
                        arguments.push_back(argument.asString());
                    }
                }
                const auto timeout_seconds = health.isMember("timeout_seconds") &&
                                                     health["timeout_seconds"].isInt()
                                                 ? health["timeout_seconds"].asInt()
                                                 : 300;
                logs.Write("system", "health check: " + health["executable"].asString() + "\n");
                hub::platform::ProcessResult result;
                try {
                    result = hub::platform::RunProcess(
                        {arguments, {}, {}, 256 * 1024, std::chrono::seconds(timeout_seconds),
                         workspace, &cancel});
                } catch (const hub::ApiError& error) {
                    if (error.code() == "PROCESS_CANCELED" || cancel.load()) {
                        state = "canceled";
                    } else {
                        state = "failed";
                        error_code = "HEALTH_CHECK_FAILED";
                        error_message = "health check could not run";
                        logs.Write("system", error_message + "\n");
                    }
                }
                if (!result.output.empty()) logs.Write("stdout", result.output);
                if (!result.error.empty()) logs.Write("stderr", result.error);
                if (cancel.load()) {
                    state = "canceled";
                } else if (state != "failed" && result.exit_code != 0) {
                    state = "failed";
                    error_code = "HEALTH_CHECK_FAILED";
                    error_message = "health check exited with " +
                                    std::to_string(result.exit_code);
                    exit_code = result.exit_code;
                }
            }
        }

        if (state == "succeeded" && pipeline.isMember("artifact_paths")) {
            std::size_t uploaded = 0;
            for (const auto& relative : pipeline["artifact_paths"]) {
                if (cancel.load()) { state = "canceled"; break; }
                for (const auto& file : ArtifactFiles(workspace, fs::u8path(relative.asString()))) {
                    if (cancel.load()) { state = "canceled"; break; }
                    std::ifstream input(CheckedArtifactPath(workspace, file), std::ios::binary);
                    if (!input) continue;
                    std::string content((std::istreambuf_iterator<char>(input)),
                                        std::istreambuf_iterator<char>());
                    if (content.size() > 100u * 1024 * 1024) {
                        state = "failed";
                        error_code = "ARTIFACT_TOO_LARGE";
                        error_message = "artifact exceeds 100 MiB: " + PathString(file);
                        break;
                    }
                    const auto response = client.Send(
                        "POST", "/api/v1/runner/attempts/" + attempt_id + "/artifacts", content,
                        "application/octet-stream",
                        {{"X-Fencing-Token", std::to_string(fencing)},
                         {"X-Artifact-Name", PathString(file)}}, 300);
                    if (response.status != 201) {
                        state = "failed";
                        error_code = "ARTIFACT_UPLOAD_FAILED";
                        error_message = "artifact upload failed: " + PathString(file);
                        break;
                    }
                    ++uploaded;
                }
                if (state != "succeeded") break;
            }
            logs.Write("system", "uploaded " + std::to_string(uploaded) + " artifact(s)\n");
        }

        heartbeat.Stop();
        if (cancel.load() && state == "succeeded") state = "canceled";

        Json::Value result(Json::objectValue);
        result["state"] = state;
        result["exit_code"] = exit_code;
        result["error_code"] = error_code;
        result["error_message"] = error_message;
        result["result_json"] = "{}";
        RequireStatus(client.Send("POST", "/api/v1/runner/attempts/" + attempt_id + "/result",
                                  JsonBody(result), "application/json",
                                  {{"X-Fencing-Token", std::to_string(fencing)}}),
                      204, "result");
        std::cout << "hub-runner: job " << job_id << " " << state << '\n';
    } catch (...) {
        fs::remove_all(workspace, error);
        throw;
    }
    fs::remove_all(workspace, error);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        const auto value = [&]() -> std::string {
            if (index + 1 >= argc) Fail("Missing value for " + argument);
            return argv[++index];
        };
        if (argument == "--server") options.server = value();
        else if (argument == "--token") options.token = value();
        else if (argument == "--name") options.name = value();
        else if (argument == "--work-dir") options.work_dir = value();
        else if (argument == "--poll-seconds") options.poll_seconds = std::stoi(value());
        else if (argument == "--once") options.once = true;
        else Fail("Unknown option: " + argument);
    }
    if (options.token.empty()) {
        if (const char* value = std::getenv("HUB_RUNNER_TOKEN"); value != nullptr) {
            options.token = value;
        }
    }
    if (options.server.empty() || options.token.empty()) {
        Fail("Usage: hub-runner --server URL --token TOKEN [--work-dir DIR] [--once]");
    }
    if (options.token.rfind("hub_runner_", 0) != 0) Fail("--token must be a runner token");
    try {
        const auto endpoint = ParseEndpoint(options.server);
        Client client(endpoint, options.token);
        const auto root = options.work_dir.empty()
                              ? fs::temp_directory_path() / ("hub-runner-" + hub::platform::NewId())
                              : fs::absolute(options.work_dir);
        fs::create_directories(root);
        for (;;) {
            const int result = RunOnce(client, options, root);
            if (result != 0) return result;
            if (options.once) break;
            std::this_thread::sleep_for(std::chrono::seconds(options.poll_seconds));
        }
    } catch (const std::exception& error) {
        Fail(error.what());
    }
    return 0;
}
