#include "transport/server_internal.hpp"
#include "transport/server_json.hpp"

#include "app/application.hpp"
#include "contracts/error.hpp"

#include <optional>

namespace hub::transport {

std::optional<drogon::HttpResponsePtr> DispatchRepositoryRoutes(
    Application& application, const drogon::HttpRequestPtr& request,
    const std::string& request_id, const std::vector<std::string>& parts,
    const std::string& resource, const std::string& id) {
    const auto method = request->method();
    if (resource == "knowledge" && parts.size() == 4 && id == "search" && method == drogon::Get) {
        const auto token = Token(request);
        const auto query = QueryParams(request, {"q", "limit"});
        const auto text = QueryString(query, "q");
        if (!text) Invalid("q is required");
        const auto limit = static_cast<int>(IntegerParam(query, "limit", 20, 1, 50));
        return JsonResponse(
            GlobalKnowledgeSearchJson(application.SearchAllKnowledge(token, *text, limit)),
            200, request_id);
    }
if (resource == "repositories" && parts.size() == 5 &&
    ((parts[4] == "refs" &&
      (method == drogon::Get || method == drogon::Post || method == drogon::Delete)) ||
     (method == drogon::Get &&
      (parts[4] == "commits" || parts[4] == "tree" || parts[4] == "diff")))) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    if (parts[4] == "refs" && method == drogon::Get) {
        Json::Value body(Json::objectValue);
        body["items"] = Json::Value(Json::arrayValue);
        for (const auto& ref : application.ListRepositoryRefs(token, id)) {
            body["items"].append(GitRefJson(ref));
        }
        return JsonResponse(body, 200, request_id);
    }
    if (parts[4] == "refs" && method == drogon::Post) {
        const auto body = ParseObject(request, {"name", "oid"});
        const auto ref = application.CreateRepositoryRef(
            token, id, RequiredString(body, "name"), RequiredString(body, "oid"));
        auto response = JsonResponse(GitRefJson(ref), 201, request_id);
        response->addHeader("Location", "/api/v1/repositories/" + id + "/refs");
        return response;
    }
    if (parts[4] == "refs" && method == drogon::Delete) {
        const auto body = ParseObject(request, {"name", "expected_oid"});
        application.DeleteRepositoryRef(
            token, id, RequiredString(body, "name"), RequiredString(body, "expected_oid"));
        return NoContent(request_id);
    }
    if (parts[4] == "commits") {
        const auto query = QueryParams(request, {"ref", "limit", "offset"});
        const auto limit = IntegerParam(query, "limit", 30, 1, 100);
        const auto offset = IntegerParam(query, "offset", 0, 0, 1000000);
        return JsonResponse(CommitPageJson(application.ListRepositoryCommits(
                               token, id, QueryString(query, "ref"), static_cast<int>(limit),
                               offset)),
                           200, request_id);
    }
    if (parts[4] == "tree") {
        const auto query = QueryParams(request, {"ref", "path"});
        return JsonResponse(TreeListingJson(application.GetRepositoryTree(
                               token, id, QueryString(query, "ref"),
                               QueryString(query, "path").value_or(""))),
                           200, request_id);
    }
    if (parts[4] == "diff") {
        const auto query = QueryParams(request, {"base", "head"});
        const auto base = QueryString(query, "base");
        const auto head = QueryString(query, "head");
        if (!base || !head) {
            Invalid("base and head are required");
        }
        return JsonResponse(
            DiffJson(application.GetRepositoryDiff(token, id, *base, *head)), 200, request_id);
    }
}
if (resource == "repositories" && parts.size() == 5 && parts[4] == "commits" &&
    method == drogon::Post) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    const auto body =
        ParseObject(request, {"branch", "expected_head_oid", "message", "changes"});
    const auto receipt = application.CommitRepositoryChanges(token, id, ParseCommitCommand(body));
    auto response = JsonResponse(CommitReceiptJson(receipt), 201, request_id);
    response->addHeader("Location",
                        "/api/v1/repositories/" + id + "/commits/" + receipt.commit_oid);
    return response;
}
if (resource == "repositories" && parts.size() == 6 && parts[4] == "knowledge") {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    if (parts[5] == "commits" && method == drogon::Post) {
        const auto body =
            ParseObject(request, {"branch", "expected_head_oid", "message", "changes"});
        const auto receipt =
            application.CommitKnowledgeChanges(token, id, ParseCommitCommand(body));
        auto response = JsonResponse(CommitReceiptJson(receipt), 201, request_id);
        response->addHeader("Location",
                            "/api/v1/repositories/" + id + "/commits/" + receipt.commit_oid);
        return response;
    }
    if (parts[5] == "reindex" && method == drogon::Post) {
        return JsonResponse(KnowledgeStatusJson(application.ReindexKnowledge(token, id)),
                            200, request_id);
    }
    if (method != drogon::Get) {
        throw ApiError(404, "NOT_FOUND", "Route not found");
    }
    if (parts[5] == "tree") {
        const auto query = QueryParams(request, {"ref"});
        return JsonResponse(
            KnowledgeTreeJson(
                application.GetKnowledgeTree(token, id, QueryString(query, "ref"))),
            200, request_id);
    }
    if (parts[5] == "page") {
        const auto query = QueryParams(request, {"ref", "oid", "path"});
        const auto path = QueryString(query, "path");
        if (!path) {
            Invalid("path is required");
        }
        return JsonResponse(
            KnowledgePageJson(application.GetKnowledgePage(
                token, id, QueryString(query, "ref"), QueryString(query, "oid"), *path)),
            200, request_id);
    }
    if (parts[5] == "search") {
        const auto query = QueryParams(request, {"q", "limit"});
        const auto text = QueryString(query, "q");
        if (!text) {
            Invalid("q is required");
        }
        const auto limit = static_cast<int>(IntegerParam(query, "limit", 20, 1, 50));
        return JsonResponse(
            KnowledgeSearchJson(application.SearchKnowledge(token, id, *text, limit)), 200,
            request_id);
    }
    if (parts[5] == "index-status") {
        const auto query = QueryParams(request, {});
        (void)query;
        return JsonResponse(KnowledgeStatusJson(application.GetKnowledgeStatus(token, id)),
                            200, request_id);
    }
    throw ApiError(404, "NOT_FOUND", "Route not found");
}
if (resource == "repositories" && parts.size() == 6 && method == drogon::Get &&
    (parts[4] == "commits" || parts[4] == "blobs")) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    if (parts[4] == "commits") {
        return JsonResponse(
            CommitDetailJson(application.GetRepositoryCommit(token, id, parts[5])), 200,
            request_id);
    }
    return JsonResponse(BlobJson(application.GetRepositoryBlob(token, id, parts[5])), 200,
                        request_id);
}
if (resource == "repositories" && parts.size() == 4 &&
    (method == drogon::Get || method == drogon::Patch || method == drogon::Delete)) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    if (method == drogon::Get) {
        return EntityResponse(application.GetRepository(token, id), RepositoryJson, 200, request_id);
    }
    const auto version = Version(request);
    if (method == drogon::Delete) {
        application.DeleteRepository(token, id, version);
        return NoContent(request_id);
    }
    const auto body = ParseObject(request, {"name", "slug", "description", "default_branch"});
    const auto name = OptionalString(body, "name");
    const auto slug = OptionalString(body, "slug");
    const auto description = OptionalString(body, "description");
    const auto default_branch = OptionalString(body, "default_branch");
    if (!name && !slug && !description && !default_branch) {
        Invalid("At least one repository field is required");
    }
    return EntityResponse(application.UpdateRepository(token, id, version, name, slug, description,
                                                       default_branch),
                          RepositoryJson, 200, request_id);
}
if (resource == "repositories" && parts.size() == 5 &&
    (parts[4] == "archive" || parts[4] == "restore" || parts[4] == "recover") && method == drogon::Post) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Repository id must be a UUID");
    }
    const auto version = Version(request);
    if (parts[4] == "archive") {
        return EntityResponse(application.ArchiveRepository(token, id, version), RepositoryJson,
                              200, request_id);
    }
    if (parts[4] == "recover") {
        return EntityResponse(application.RecoverRepository(token, id, version), RepositoryJson,
                              200, request_id);
    }
    return EntityResponse(application.RestoreRepository(token, id, version), RepositoryJson,
                          200, request_id);
}
if (resource == "projects" && parts.size() == 5 && parts[4] == "repositories" &&
    (method == drogon::Get || method == drogon::Post)) {
    const auto token = Token(request);
    if (!IsUuid(id)) {
        Invalid("Project id must be a UUID");
    }
    if (method == drogon::Get) {
        const auto limit = Limit(request);
        const auto& params = request->getParameters();
        const auto del_it = params.find("deleted");
        const bool show_deleted = del_it != params.end() &&
            (del_it->second == "1" || del_it->second == "true");
        auto page = show_deleted
            ? application.ListDeletedRepositories(token, id, limit, Cursor(request))
            : application.ListRepositories(token, id, limit, Cursor(request));
        return JsonResponse(PageJson(std::move(page), RepositoryJson), 200, request_id);
    }
    const auto body = ParseObject(request, {"slug", "name", "description", "default_branch"});
    const auto repository = application.CreateRepository(
        token, id, RequiredString(body, "slug"), RequiredString(body, "name"),
        OptionalString(body, "description").value_or(""),
        OptionalString(body, "default_branch").value_or("main"));
    auto response = EntityResponse(repository, RepositoryJson, 201, request_id);
    response->addHeader("Location", "/api/v1/repositories/" + repository.id);
    return response;
}
    return std::nullopt;
}

}  // namespace hub::transport
