#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <json/writer.h>

#include <optional>

namespace hub::transport {
namespace {

std::string LabelsJson(const Json::Value& body) {
    if (!body.isMember("target_labels")) return "{}";
    if (!body["target_labels"].isObject()) {
        Invalid("target_labels must be an object of string values");
    }
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, body["target_labels"]);
}

} // namespace

std::optional<drogon::HttpResponsePtr> DispatchDeploymentRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts) {
    const auto method = request->method();
    if (parts.size() < 4 || parts[0] != "api" || parts[1] != "v1") return std::nullopt;
    const auto& resource = parts[2];
    const auto& id = parts[3];

    if (resource == "repositories" && parts.size() == 5 && parts[4] == "releases" &&
        (method == drogon::Get || method == drogon::Post)) {
        const auto token = Token(request);
        if (!IsUuid(id)) Invalid("Repository id must be a UUID");
        if (method == drogon::Get) {
            return JsonResponse(
                PageJson(application.ListRepositoryReleases(token, id, Limit(request),
                                                            Cursor(request)),
                         ReleaseJson),
                200, request_id);
        }
        const auto body = ParseObject(request, {"build_job_id", "version_label"});
        const auto release = application.CreateRelease(
            token, id, RequiredString(body, "build_job_id"),
            RequiredString(body, "version_label"));
        auto response = JsonResponse(ReleaseJson(release), 201, request_id);
        response->addHeader("Location", "/api/v1/releases/" + release.id);
        return response;
    }

    if (resource == "releases" && parts.size() == 4 && method == drogon::Get) {
        if (!IsUuid(id)) Invalid("Release id must be a UUID");
        return JsonResponse(ReleaseJson(application.GetRelease(Token(request), id)), 200,
                            request_id);
    }

    if (resource == "projects" && parts.size() == 5 && parts[4] == "environments" &&
        (method == drogon::Get || method == drogon::Post)) {
        const auto token = Token(request);
        if (!IsUuid(id)) Invalid("Project id must be a UUID");
        if (method == drogon::Get) {
            const auto& params = request->getParameters();
            const auto q_it = params.find("q");
            const std::string q = q_it != params.end() ? q_it->second : std::string{};
            return JsonResponse(
                PageJson(application.ListProjectEnvironments(token, id, Limit(request, {"q"}),
                                                             Cursor(request), q),
                         EnvironmentJson),
                200, request_id);
        }
        const auto body = ParseObject(
            request, {"slug", "name", "description", "target_platform", "target_labels"});
        const auto environment = application.CreateEnvironment(
            token, id, RequiredString(body, "slug"), RequiredString(body, "name"),
            OptionalString(body, "description").value_or(""),
            OptionalString(body, "target_platform").value_or(""), LabelsJson(body));
        auto response = EntityResponse(environment, EnvironmentJson, 201, request_id);
        response->addHeader("Location", "/api/v1/environments/" + environment.id);
        return response;
    }

    if (resource == "environments" && parts.size() == 4) {
        const auto token = Token(request);
        if (!IsUuid(id)) Invalid("Environment id must be a UUID");
        if (method == drogon::Get) {
            return EntityResponse(application.GetEnvironment(token, id), EnvironmentJson, 200,
                                  request_id);
        }
        if (method == drogon::Patch) {
            const auto version = Version(request);
            const auto body = ParseObject(
                request,
                {"name", "description", "target_platform", "target_labels", "state"});
            std::optional<std::string> labels;
            if (body.isMember("target_labels")) {
                if (!body["target_labels"].isObject()) {
                    Invalid("target_labels must be an object of string values");
                }
                Json::StreamWriterBuilder writer;
                writer["indentation"] = "";
                labels = Json::writeString(writer, body["target_labels"]);
            }
            return EntityResponse(
                application.UpdateEnvironment(
                    token, id, version, OptionalString(body, "name"),
                    OptionalString(body, "description"), OptionalString(body, "target_platform"),
                    labels, OptionalString(body, "state")),
                EnvironmentJson, 200, request_id);
        }
        if (method == drogon::Delete) {
            application.DeleteEnvironment(token, id, Version(request));
            return NoContent(request_id);
        }
    }

    if (resource == "environments" && parts.size() == 5 && parts[4] == "deployments" &&
        (method == drogon::Get || method == drogon::Post)) {
        const auto token = Token(request);
        if (!IsUuid(id)) Invalid("Environment id must be a UUID");
        if (method == drogon::Get) {
            return JsonResponse(
                PageJson(application.ListEnvironmentDeployments(token, id, Limit(request),
                                                                Cursor(request)),
                         DeploymentJson),
                200, request_id);
        }
        const auto body = ParseObject(request, {"release_id"});
        const auto deployment =
            application.CreateDeployment(token, id, RequiredString(body, "release_id"));
        auto response = EntityResponse(deployment, DeploymentJson, 201, request_id);
        response->addHeader("Location", "/api/v1/deployments/" + deployment.id);
        return response;
    }

    if (resource == "deployments" && parts.size() == 4 && method == drogon::Get) {
        if (!IsUuid(id)) Invalid("Deployment id must be a UUID");
        return EntityResponse(application.GetDeployment(Token(request), id), DeploymentJson, 200,
                              request_id);
    }

    if (resource == "deployments" && parts.size() == 5) {
        const auto token = Token(request);
        if (!IsUuid(id)) Invalid("Deployment id must be a UUID");
        if (parts[4] == "cancel" && method == drogon::Post) {
            const auto version = Version(request);
            if (!request->body().empty()) ParseObject(request, {});
            return EntityResponse(application.CancelDeployment(token, id, version),
                                  DeploymentJson, 200, request_id);
        }
        if (parts[4] == "reconcile" && method == drogon::Post) {
            const auto version = Version(request);
            const auto body = ParseObject(request, {"observed", "release_id"});
            const auto observed = RequiredString(body, "observed");
            const auto release = OptionalString(body, "release_id");
            return EntityResponse(
                application.ReconcileDeployment(token, id, version, observed, release),
                DeploymentJson, 200, request_id);
        }
        if (parts[4] == "rollback" && method == drogon::Post) {
            const auto version = Version(request);
            if (!request->body().empty()) ParseObject(request, {});
            const auto deployment = application.RollbackDeployment(token, id, version);
            auto response = EntityResponse(deployment, DeploymentJson, 201, request_id);
            response->addHeader("Location", "/api/v1/deployments/" + deployment.id);
            return response;
        }
    }

    return std::nullopt;
}

} // namespace hub::transport
