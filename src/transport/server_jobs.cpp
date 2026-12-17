#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/runner_paths.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <json/writer.h>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace hub::transport {

namespace {

std::int64_t FencingToken(const drogon::HttpRequestPtr& request) {
    const std::string& value = request->getHeader("x-fencing-token");
    std::int64_t token{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), token);
    if (error != std::errc{} || end != value.data() + value.size() || token < 1) {
        Invalid("X-Fencing-Token is required");
    }
    return token;
}

void ValidatePipelinePath(const std::string& path, const char* label) {
    platform::ValidatePortableRelativePath(path, label);
}

void RejectFields(const Json::Value& value, std::initializer_list<const char*> allowed) {
    for (const auto& name : value.getMemberNames()) {
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end()) {
            Invalid("Unknown pipeline field: " + name);
        }
    }
}

void ValidatePipeline(const std::string& text) {
    if (text.empty() || text.size() > 64 * 1024) Invalid("Pipeline must be 1 to 64 KiB");
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["allowComments"] = false;
    builder["allowTrailingCommas"] = false;
    builder["strictRoot"] = true;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value root;
    std::string errors;
    if (!reader->parse(text.data(), text.data() + text.size(), &root, &errors) || !root.isObject()) {
        Invalid("Pipeline must be a JSON object");
    }
    RejectFields(root, {"version", "steps", "artifact_paths", "platform", "labels"});
    if (!root.isMember("version") || !root["version"].isInt() || root["version"].asInt() != 1) {
        Invalid("Pipeline version must be 1");
    }
    if (!root.isMember("steps") || !root["steps"].isArray() || root["steps"].empty() ||
        root["steps"].size() > 50) {
        Invalid("Pipeline steps must contain 1 to 50 items");
    }
    for (const auto& step : root["steps"]) {
        if (!step.isObject()) Invalid("Pipeline steps must be objects");
        RejectFields(step, {"executable", "args", "timeout_seconds"});
        if (!step.isMember("executable") || !step["executable"].isString()) {
            Invalid("Step executable is required");
        }
        const auto executable = step["executable"].asString();
        if (executable.empty() || executable.size() > 255 ||
            executable.find('\0') != std::string::npos || executable.find('\n') != std::string::npos) {
            Invalid("Step executable is invalid");
        }
        if (step.isMember("args")) {
            if (!step["args"].isArray() || step["args"].size() > 100) {
                Invalid("Step args must be an array of at most 100 strings");
            }
            for (const auto& argument : step["args"]) {
                if (!argument.isString() || argument.asString().size() > 4096) {
                    Invalid("Step args must be strings of at most 4096 bytes");
                }
            }
        }
        if (step.isMember("timeout_seconds")) {
            if (!step["timeout_seconds"].isInt() || step["timeout_seconds"].asInt() < 1 ||
                step["timeout_seconds"].asInt() > 3600) {
                Invalid("timeout_seconds must be from 1 to 3600");
            }
        }
    }
    if (root.isMember("artifact_paths")) {
        if (!root["artifact_paths"].isArray() || root["artifact_paths"].size() > 50) {
            Invalid("artifact_paths must be an array of at most 50 paths");
        }
        for (const auto& path : root["artifact_paths"]) {
            if (!path.isString()) Invalid("artifact_paths must contain strings");
            ValidatePipelinePath(path.asString(), "artifact path");
        }
    }
}

drogon::HttpResponsePtr BytesResponse(std::string content, const std::string& content_type,
                                      const std::string& request_id) {
    auto response = drogon::HttpResponse::newHttpResponse();
    response->setStatusCode(drogon::k200OK);
    response->setContentTypeString(content_type);
    response->addHeader("X-Request-Id", request_id);
    response->addHeader("Cache-Control", "no-store");
    response->setBody(std::move(content));
    return response;
}

} // namespace

bool IsJobUploadPath(std::string_view path) {
    return path.rfind("/api/v1/runner/attempts/", 0) == 0 && path.size() >= 10 &&
           path.compare(path.size() - 10, 10, "/artifacts") == 0;
}

std::optional<drogon::HttpResponsePtr> DispatchJobRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::string& path,
    const std::vector<std::string>& parts) {
    const auto method = request->method();

    if (path == "/api/v1/runners" && (method == drogon::Get || method == drogon::Post)) {
        const auto token = Token(request);
        if (method == drogon::Post) {
            const auto body = ParseObject(request, {"name", "platform", "labels"});
            if (body.isMember("labels") && !body["labels"].isObject()) {
                Invalid("labels must be an object of string values");
            }
            Json::StreamWriterBuilder writer;
            writer["indentation"] = "";
            const auto labels = body.isMember("labels")
                                    ? Json::writeString(writer, body["labels"]) : "{}";
            const auto created = application.CreateJobRunner(
                token, RequiredString(body, "name"),
                OptionalString(body, "platform").value_or(""), labels);
            auto response = JsonResponse(CreatedJobRunnerJson(created), 201, request_id);
            response->addHeader("ETag", Etag(created.runner));
            response->addHeader("Location", "/api/v1/runners/" + created.runner.id);
            response->addHeader("Cache-Control", "no-store");
            return response;
        }
        const auto limit = Limit(request);
        return JsonResponse(PageJson(application.ListJobRunners(token, limit, Cursor(request)),
                                     JobRunnerJson),
                            200, request_id);
    }
    if (parts.size() >= 4 && parts[2] == "runners") {
        const auto token = Token(request);
        const auto& id = parts[3];
        if (!IsUuid(id)) Invalid("Runner id must be a UUID");
        if (parts.size() == 4 && method == drogon::Get) {
            return EntityResponse(application.GetJobRunner(token,id),JobRunnerJson,200,request_id);
        }
        if (parts.size() == 5 && parts[4] == "restore" && method == drogon::Post) {
            return EntityResponse(application.RestoreJobRunner(token, id, Version(request)),
                                  JobRunnerJson, 200, request_id);
        }
        if (parts.size() == 5 && parts[4] == "permanent" && method == drogon::Delete) {
            application.PurgeJobRunner(token, id);
            return NoContent(request_id);
        }
        if (parts.size() == 4 && method == drogon::Patch) {
            const auto version = Version(request);
            const auto body = ParseObject(request, {"name","platform","labels","max_concurrency","status"});
            std::optional<std::string> labels;
            if (body.isMember("labels")) {
                if (!body["labels"].isObject()) Invalid("labels must be an object of string values");
                Json::StreamWriterBuilder writer;
                writer["indentation"] = "";
                labels = Json::writeString(writer,body["labels"]);
            }
            std::optional<std::int64_t> concurrency;
            if (body.isMember("max_concurrency")) {
                if (!body["max_concurrency"].isInt64()) Invalid("max_concurrency must be an integer");
                concurrency = body["max_concurrency"].asInt64();
            }
            return EntityResponse(application.UpdateJobRunner(token,id,version,
                OptionalString(body,"name"),OptionalString(body,"platform"),labels,concurrency,
                OptionalString(body,"status")),JobRunnerJson,200,request_id);
        }
        if (parts.size() == 6 && parts[4] == "credentials" && parts[5] == "rotate" && method == drogon::Post) {
            const auto version = Version(request);
            if (!request->body().empty()) ParseObject(request, {});
            const auto created = application.RotateJobRunnerCredential(token,id,version);
            auto response = JsonResponse(CreatedJobRunnerJson(created),200,request_id);
            response->addHeader("ETag", Etag(created.runner));
            return response;
        }
        if (parts.size() == 5 && parts[4] == "attempts" && method == drogon::Get) {
            const auto limit = Limit(request);
            return JsonResponse(PageJson(application.ListRunnerAttempts(token,id,limit,Cursor(request)),
                                JobAttemptJson),200,request_id);
        }
        throw ApiError(404,"NOT_FOUND","Route not found");
    }
    if (path == "/api/v1/runner/claim" && method == drogon::Post) {
        const auto claimed = application.ClaimJob(Token(request));
        if (!claimed) return NoContent(request_id);
        return JsonResponse(ClaimedJobJson(*claimed), 200, request_id);
    }
    if (parts.size() >= 3 && parts[0] == "api" && parts[1] == "v1") {
        const auto& resource = parts[2];
        if (resource == "jobs" && parts.size() >= 4) {
            const auto& id = parts[3];
            if (!IsUuid(id)) Invalid("Job id must be a UUID");
            if (parts.size() == 4 && method == drogon::Get) {
                return JsonResponse(JobJson(application.GetJob(Token(request), id)), 200, request_id);
            }
            if (parts.size() == 5 && parts[4] == "logs" && method == drogon::Get) {
                const auto query = QueryParams(request, {"after", "limit"});
                const auto after = IntegerParam(query, "after", 0, 0, 1000000000);
                const auto limit = static_cast<int>(IntegerParam(query, "limit", 100, 1, 200));
                return JsonResponse(
                    PageJson(application.ListJobLogs(Token(request), id, after, limit), JobLogJson),
                    200, request_id);
            }
            if (parts.size() == 5 && parts[4] == "cancel" && method == drogon::Post) {
                return JsonResponse(JobJson(application.CancelJob(Token(request), id)),
                                    200, request_id);
            }
            if (parts.size() == 5 && parts[4] == "artifacts" && method == drogon::Get) {
                return JsonResponse(
                    PageJson(application.ListJobArtifacts(Token(request), id), JobArtifactJson),
                    200, request_id);
            }
        }
        if (resource == "artifacts" && parts.size() >= 4) {
            const auto& id = parts[3];
            if (!IsUuid(id)) Invalid("Artifact id must be a UUID");
            const auto artifact = application.GetJobArtifact(Token(request), id);
            if (parts.size() == 5 && parts[4] == "content" && method == drogon::Get) {
                std::ifstream input(artifact.path, std::ios::binary);
                if (!input) throw ApiError(503, "STORAGE_UNAVAILABLE", "Artifact content is unavailable");
                std::string content((std::istreambuf_iterator<char>(input)),
                                    std::istreambuf_iterator<char>());
                auto response = drogon::HttpResponse::newHttpResponse();
                response->setStatusCode(drogon::k200OK);
                response->setContentTypeString("application/octet-stream");
                response->addHeader("Content-Disposition",
                                    "attachment; filename=\"" + artifact.name + "\"");
                response->addHeader("X-Request-Id", request_id);
                response->addHeader("Cache-Control", "no-store");
                response->setBody(std::move(content));
                return response;
            }
            if (parts.size() == 4 && method == drogon::Get) {
                return JsonResponse(JobArtifactJson(artifact), 200, request_id);
            }
        }
        if (resource == "repositories" && parts.size() == 5 && parts[4] == "jobs") {
            const auto& id = parts[3];
            if (!IsUuid(id)) Invalid("Repository id must be a UUID");
            if (method == drogon::Get) {
                const auto token = Token(request);
                return JsonResponse(
                    PageJson(application.ListRepositoryJobs(token, id, Limit(request), Cursor(request)),
                             JobJson),
                    200, request_id);
            }
            if (method == drogon::Post) {
                const auto token = Token(request);
                const auto body = ParseObject(request, {"commit_oid", "pipeline_path"});
                const auto commit = RequiredString(body, "commit_oid");
                const auto pipeline_path = OptionalString(body, "pipeline_path")
                                               .value_or(".hub/pipeline.json");
                const auto pipeline = application.ReadRepositoryFile(token, id, commit, pipeline_path);
                ValidatePipeline(pipeline);
                const auto job = application.CreateBuildJob(token, id, commit, pipeline_path, pipeline);
                auto response = JsonResponse(JobJson(job), 201, request_id);
                response->addHeader("Location", "/api/v1/jobs/" + job.id);
                return response;
            }
        }
        if (resource == "runner" && parts.size() >= 6 && parts[3] == "attempts") {
            const auto& attempt_id = parts[4];
            if (!IsUuid(attempt_id)) Invalid("Attempt id must be a UUID");
            const auto& action = parts[5];
            if (parts.size() == 6 && action == "start" && method == drogon::Post) {
                application.StartJobAttempt(Token(request), attempt_id, FencingToken(request));
                return NoContent(request_id);
            }
            if (parts.size() == 6 && action == "heartbeat" && method == drogon::Post) {
                const bool cancel =
                    application.HeartbeatJobAttempt(Token(request), attempt_id, FencingToken(request));
                Json::Value body(Json::objectValue);
                body["cancel_requested"] = cancel;
                return JsonResponse(body, 200, request_id);
            }
            if (parts.size() == 6 && action == "logs" && method == drogon::Post) {
                const auto body = ParseObject(request, {"sequence", "stream", "text"});
                if (!body["sequence"].isInt() || !body["stream"].isString() || !body["text"].isString()) {
                    Invalid("sequence, stream and text are required");
                }
                JobLog log;
                log.sequence = body["sequence"].asInt64();
                log.stream = body["stream"].asString();
                log.text = body["text"].asString();
                application.AppendJobLog(Token(request), attempt_id, FencingToken(request), log);
                return NoContent(request_id);
            }
            if (parts.size() == 6 && action == "result" && method == drogon::Post) {
                const auto body = ParseObject(
                    request, {"state", "exit_code", "error_code", "error_message", "result_json"});
                if (!body["state"].isString()) Invalid("state is required");
                if (body.isMember("exit_code") && !body["exit_code"].isInt()) {
                    Invalid("exit_code must be an integer");
                }
                application.FinishJobAttempt(
                    Token(request), attempt_id, FencingToken(request),
                    body["state"].asString(),
                    body.isMember("exit_code") ? body["exit_code"].asInt() : -1,
                    OptionalString(body, "error_code").value_or(""),
                    OptionalString(body, "error_message").value_or(""),
                    OptionalString(body, "result_json").value_or("{}"));
                return NoContent(request_id);
            }
            if (parts.size() == 6 && action == "source" && method == drogon::Get) {
                return BytesResponse(application.ArchiveJobSource(Token(request), attempt_id),
                                     "application/x-tar", request_id);
            }
            if (parts.size() == 6 && action == "artifacts" && method == drogon::Post) {
                const std::string name = request->getHeader("x-artifact-name");
                const auto artifact = application.StoreJobArtifact(
                    Token(request), attempt_id, FencingToken(request), name,
                    std::string_view(request->body().data(), request->body().size()));
                return JsonResponse(JobArtifactJson(artifact), 201, request_id);
            }
        }
    }
    return std::nullopt;
}

} // namespace hub::transport
