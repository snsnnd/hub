#include "app/application_internal.hpp"

#include <cctype>

namespace hub {

using namespace app_detail;

namespace {

std::string TrimText(std::string_view value) {
    std::size_t start{};
    while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start]))) ++start;
    std::size_t end = value.size();
    while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return std::string(value.substr(start, end - start));
}

} // namespace

CommitReceipt Application::CommitKnowledgeChanges(const std::string& token, const std::string& id,
                                                  const CommitCommand& command) {
    return CommitChanges(token, id, command, true);
}

KnowledgeTree Application::GetKnowledgeTree(const std::string& token, const std::string& id,
                                            const std::optional<std::string>& ref) {
    ValidateId(id);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->knowledge_index.Tree(*repository, ref);
}

KnowledgePage Application::GetKnowledgePage(const std::string& token, const std::string& id,
                                            const std::optional<std::string>& ref,
                                            const std::optional<std::string>& oid,
                                            const std::string& path) {
    ValidateId(id);
    if (ref && oid) Invalid("ref 与 oid 不能同时使用");
    if (path.empty() || path.size() > 4096) Invalid("path is required");
    const auto normalized = oid ? std::optional<std::string>(ValidateOid(*oid)) : std::nullopt;
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->knowledge_index.Page(*repository, ref, normalized, path);
}

KnowledgeSearch Application::SearchKnowledge(const std::string& token, const std::string& id,
                                             const std::string& query, int limit) {
    ValidateId(id);
    if (limit < 1 || limit > 50) Invalid("limit must be between 1 and 50");
    const auto normalized = TrimText(query);
    if (normalized.empty() || normalized.size() > 200) Invalid("q must be 1 to 200 bytes");
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->knowledge_index.Search(*repository, normalized, limit);
}

GlobalKnowledgeSearch Application::SearchAllKnowledge(const std::string& token,
                                                       const std::string& query, int limit) {
    if (limit < 1 || limit > 50) Invalid("limit must be between 1 and 50");
    const auto normalized = TrimText(query);
    if (normalized.empty() || normalized.size() > 200) Invalid("q must be 1 to 200 bytes");
    // Keep authentication, ACL filtering and indexed generations under the same connection lock.
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        std::vector<Repository> readable;
        for (const auto& repository : impl_->repositories.ListSearchCandidates()) {
            if (impl_->CanReadRepository(actor, repository)) readable.push_back(repository);
        }
        return impl_->knowledge_index.SearchAcrossRepositories(readable, normalized, limit);
    });
}

KnowledgeStatus Application::ReindexKnowledge(const std::string& token, const std::string& id) {
    ValidateId(id);
    const auto actor = impl_->Authenticate(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireAccess(actor, repository->project_id, "repository.refs.manage");
    if (repository->state == "reconciling") {
        throw ApiError(409, "REPOSITORY_RECONCILING", "Reconcile the repository before reindexing");
    }
    impl_->knowledge_index.Refresh(*repository);
    return impl_->knowledge_index.Status(*repository);
}

KnowledgeStatus Application::GetKnowledgeStatus(const std::string& token, const std::string& id) {
    ValidateId(id);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->knowledge_index.Status(*repository);
}

} // namespace hub
