#include "app/application_internal.hpp"

#include <set>

namespace hub {

using namespace app_detail;

namespace {

void ValidateRepositoryPath(std::string_view path) {
    if (path.empty() || path.size() > 4096 || path.front() == '/') {
        throw ApiError(400, "INVALID_ARGUMENT", "path must be a repository-relative path");
    }
    static const std::set<std::string> reserved{
        "con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7",
        "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    std::size_t start{};
    for (;;) {
        auto end = path.find('/', start);
        if (end == std::string_view::npos) end = path.size();
        const auto segment = path.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == "..") {
            throw ApiError(400, "INVALID_ARGUMENT", "path must be a repository-relative path");
        }
        std::string lowered;
        lowered.reserve(segment.size());
        for (const unsigned char byte : segment) {
            if (byte < 0x20 || byte == 0x7f || byte == '\\') {
                throw ApiError(400, "INVALID_ARGUMENT", "path contains unsupported characters");
            }
            lowered.push_back(static_cast<char>(std::tolower(byte)));
        }
        if (lowered == ".git") throw ApiError(400, "INVALID_PATH", "path must not contain .git");
        if (reserved.count(lowered) != 0) {
            throw ApiError(400, "INVALID_PATH", "path is not portable");
        }
        if (segment.back() == '.' || segment.back() == ' ') {
            throw ApiError(400, "INVALID_PATH", "path is not portable");
        }
        if (end == path.size()) return;
        start = end + 1;
    }
}

void ValidateBranchRef(const std::string& branch) {
    constexpr std::string_view prefix = "refs/heads/";
    if (branch.rfind(prefix, 0) != 0 || branch.size() <= prefix.size() || branch.size() > 1024) {
        Invalid("branch must be a refs/heads/* name");
    }
    const std::string_view name = std::string_view(branch).substr(prefix.size());
    if (name.front() == '-' || name.back() == '.' || name.back() == '/' ||
        name.find("..") != std::string_view::npos || name.find("@{") != std::string_view::npos ||
        name.find("//") != std::string_view::npos) {
        Invalid("Invalid branch name");
    }
    for (const unsigned char byte : name) {
        if (byte < 0x20 || byte == 0x7f || byte == ' ' || byte == '~' || byte == '^' || byte == ':' ||
            byte == '?' || byte == '*' || byte == '[' || byte == '\\') {
            Invalid("Invalid branch name");
        }
    }
}

void ValidateCommitCommand(const CommitCommand& command) {
    ValidateBranchRef(command.branch);
    if (command.message.empty() || command.message.size() > 4096) {
        Invalid("message must be 1 to 4096 bytes");
    }
    if (command.changes.empty() || command.changes.size() > 100) {
        Invalid("changes must contain 1 to 100 items");
    }
    std::size_t expected{};
    for (const auto& change : command.changes) {
        if (change.op == "rename") {
            ValidateRepositoryPath(change.from);
            ValidateRepositoryPath(change.path);
            expected += 2;
        } else if (change.op == "upsert" || change.op == "delete") {
            ValidateRepositoryPath(change.path);
            expected += 1;
        } else {
            Invalid("op must be upsert, delete or rename");
        }
        if (change.op == "upsert" && change.content.size() > 2 * 1024 * 1024) {
            throw ApiError(413, "PAYLOAD_TOO_LARGE", "单个文件超过 2 MiB");
        }
    }
    std::set<std::string> paths;
    for (const auto& change : command.changes) {
        if (change.op == "rename") {
            paths.insert(change.from);
            paths.insert(change.path);
        } else {
            paths.insert(change.path);
        }
    }
    if (paths.size() != expected) Invalid("changes 中存在重复路径");
    for (const auto& path : paths) {
        for (std::size_t offset = path.find('/'); offset != std::string::npos;
             offset = path.find('/', offset + 1)) {
            if (paths.count(path.substr(0, offset)) != 0) {
                Invalid("changes 中的路径存在文件/目录重叠");
            }
        }
    }
}

void ValidateAgentBranch(const Principal& actor, const std::string& branch) {
    if (actor.agent && branch.rfind("refs/heads/agent/", 0) != 0) {
        throw ApiError(403, "AGENT_BRANCH_PROTECTED", "Agents may write only refs/heads/agent/* branches");
    }
}

repository::GitActor GitActorFor(const Principal& actor) {
    if (actor.human) return {actor.human->id, actor.human->username};
    return {actor.ActorId(), "agent-" + actor.agent->service_account_id};
}
} // namespace

repository::GitHttpResponse Application::ServeGit(const std::string& token, const std::string& id,
                                                   bool write,
                                                   const repository::GitHttpRequest& request) {
    ValidateId(id);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (write) {
        if (!impl_->CanRepositoryAction(actor, *repository, "repository.write")) {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
    } else {
        impl_->RequireRepositoryAccess(actor, *repository);
    }
    auto git_request = request;
    git_request.hook_executable = impl_->hook_executable;
    const auto result = impl_->git.Serve(*repository, actor.ActorId(), platform::TokenDigest(token),
                                         write, git_request);
    if (write && result.refs_changed) {
        try {
            impl_->knowledge_index.Refresh(*repository);
        } catch (...) {
        }
    }
    return result;
}

std::vector<GitRef> Application::ListRepositoryRefs(const std::string& token, const std::string& id) {
    ValidateId(id);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.ListRefs(*repository);
}

GitRef Application::CreateRepositoryRef(const std::string& token, const std::string& id,
                                        const std::string& name, const std::string& oid) {
    ValidateId(id);
    const auto normalized_oid = ValidateOid(oid);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (!impl_->CanRepositoryAction(actor, *repository, "repository.refs.manage") ||
        (actor.agent && !impl_->CanRepositoryAction(actor, *repository, "repository.write"))) {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (actor.agent && name.rfind("refs/heads/agent/", 0) != 0) {
        throw ApiError(403, "AGENT_REF_PROTECTED", "Agents may manage only refs/heads/agent/* branches");
    }
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    return impl_->git.CreateRef(*repository, GitActorFor(actor), name, normalized_oid);
}

void Application::DeleteRepositoryRef(const std::string& token, const std::string& id,
                                      const std::string& name, const std::string& expected_oid) {
    ValidateId(id);
    const auto normalized_oid = ValidateOid(expected_oid);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (!impl_->CanRepositoryAction(actor, *repository, "repository.refs.manage") ||
        (actor.agent && !impl_->CanRepositoryAction(actor, *repository, "repository.write"))) {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (actor.agent && name.rfind("refs/heads/agent/", 0) != 0) {
        throw ApiError(403, "AGENT_REF_PROTECTED", "Agents may manage only refs/heads/agent/* branches");
    }
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    impl_->git.DeleteRef(*repository, GitActorFor(actor), name, normalized_oid);
}

CommitPage Application::ListRepositoryCommits(const std::string& token, const std::string& id,
                                              const std::optional<std::string>& ref, int limit,
                                              std::int64_t offset) {
    ValidateId(id);
    if (limit < 1 || limit > 100) Invalid("Limit must be between 1 and 100");
    if (offset < 0 || offset > 1000000) Invalid("Offset must be between 0 and 1000000");
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.ListCommits(*repository, ref, limit, offset);
}

CommitDetail Application::GetRepositoryCommit(const std::string& token, const std::string& id,
                                              const std::string& oid) {
    ValidateId(id);
    const auto normalized = ValidateOid(oid);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.GetCommit(*repository, normalized);
}

TreeListing Application::GetRepositoryTree(const std::string& token, const std::string& id,
                                           const std::optional<std::string>& ref,
                                           const std::string& path) {
    ValidateId(id);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.GetTree(*repository, ref, path);
}

BlobContent Application::GetRepositoryBlob(const std::string& token, const std::string& id,
                                           const std::string& oid) {
    ValidateId(id);
    const auto normalized = ValidateOid(oid);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.GetBlob(*repository, normalized);
}

DiffResult Application::GetRepositoryDiff(const std::string& token, const std::string& id,
                                          const std::string& base, const std::string& head) {
    ValidateId(id);
    if (base.empty() || base.size() > 1024 || head.empty() || head.size() > 1024) {
        Invalid("base and head must be non-empty refs");
    }
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireRepositoryAccess(actor, *repository);
    return impl_->git.GetDiff(*repository, base, head);
}

CommitReceipt Application::CommitRepositoryChanges(const std::string& token, const std::string& id,
                                                   const CommitCommand& command) {
    return CommitChanges(token, id, command, false);
}

CommitReceipt Application::CommitChanges(const std::string& token, const std::string& id,
                                         const CommitCommand& command, bool knowledge_only) {
    ValidateId(id);
    CommitCommand normalized = command;
    if (command.expected_head_oid) {
        normalized.expected_head_oid = ValidateOid(*command.expected_head_oid);
    }
    ValidateCommitCommand(normalized);
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (!impl_->CanRepositoryAction(actor, *repository, "repository.write")) {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    if (actor.agent) {
        if (!normalized.expected_head_oid) {
            throw ApiError(400, "INVALID_ARGUMENT", "Agents must provide expected_head_oid");
        }
        ValidateAgentBranch(actor, normalized.branch);
    }
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    if (knowledge_only) {
        for (const auto& change : normalized.changes) {
            const bool source_allowed =
                change.op != "rename" || impl_->knowledge_index.Includes(change.from);
            if (!source_allowed || !impl_->knowledge_index.Includes(change.path)) {
                throw ApiError(400, "INVALID_PATH", "变更路径必须位于知识目录内且扩展名受支持");
            }
        }
    }
    const auto receipt = impl_->git.CommitChanges(*repository, GitActorFor(actor), normalized);
    if (normalized.branch == "refs/heads/" + repository->default_branch) {
        try {
            impl_->knowledge_index.Refresh(*repository);
        } catch (...) {
        }
    }
    return receipt;
}

} // namespace hub
