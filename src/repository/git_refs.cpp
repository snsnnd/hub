#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

namespace hub::repository {

using git_detail::PathString;
using git_detail::GitUnavailable;
using git_detail::TrimLine;
using git_detail::IsOid;
using git_detail::LowerOid;
using git_detail::Utf8Safe;

void GitService::SetDefaultBranch(const std::string& id, const std::string& branch) {
    if (!Available()) GitUnavailable();
    const auto checked = platform::RunProcess({{"git", "check-ref-format", "--branch", branch},
                                               {}, {}, 64 * 1024, std::chrono::seconds(10)});
    if (checked.exit_code != 0 || TrimLine(checked.output) != branch) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid default branch");
    }
    const auto bare = root_ / (id + ".git");
    const auto existing = platform::RunProcess({{"git", "--git-dir", PathString(bare), "show-ref",
                                                 "--verify", "--quiet", "refs/heads/" + branch},
                                                {}, {}, 64 * 1024, std::chrono::seconds(10)});
    if (existing.exit_code != 0) {
        throw ApiError(409, "REF_NOT_FOUND", "Default branch must already exist in the repository");
    }
    const auto updated = platform::RunProcess({{"git", "--git-dir", PathString(bare), "symbolic-ref",
                                                "HEAD", "refs/heads/" + branch},
                                               {}, {}, 64 * 1024, std::chrono::seconds(10)});
    if (updated.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to update repository HEAD");
}

std::optional<std::string> GitService::RefValue(const Repository& repository, const std::string& name) {
    const auto path = root_ / (repository.id + ".git");
    const auto result = platform::RunProcess({{"git", "--git-dir", PathString(path),
                                               "rev-parse", "--verify", name},
                                              {}, {}, 64 * 1024, std::chrono::seconds(10)});
    if (result.exit_code != 0) return std::nullopt;
    const auto value = TrimLine(result.output);
    if (value.size() != 40 && value.size() != 64) return std::nullopt;
    return value;
}

std::string GitService::Resolve(const Repository& repository, const std::optional<std::string>& ref,
                                const char* peel) const {
    const auto bare = Bare(repository);
    std::string name;
    if (!ref || ref->empty()) {
        name = "refs/heads/" + repository.default_branch;
    } else {
        name = *ref;
        if (IsOid(name)) {
            name = LowerOid(std::move(name));
        } else {
            if (name.size() > 1024 ||
                (name.rfind("refs/heads/", 0) != 0 && name.rfind("refs/tags/", 0) != 0)) {
                throw ApiError(400, "INVALID_ARGUMENT",
                               "ref must be refs/heads/*, refs/tags/* or a 40-hex object id");
            }
            const auto checked = RunGit(bare, {"check-ref-format", name}, 64 * 1024);
            if (checked.exit_code != 0) {
                throw ApiError(400, "INVALID_ARGUMENT", "Invalid ref");
            }
        }
    }
    const auto resolved = RunGit(bare, {"rev-parse", "--verify", "--quiet",
                                        name + "^{" + peel + "}"}, 64 * 1024);
    if (resolved.exit_code != 0) return {};
    const auto oid = TrimLine(resolved.output);
    return IsOid(oid) ? LowerOid(oid) : std::string{};
}

std::vector<GitRef> GitService::ListRefs(const Repository& repository) {
    if (!Available()) GitUnavailable();
    const auto result = RunGit(Bare(repository),
                               {"for-each-ref", "--format=%(objectname) %(refname)",
                                "refs/heads", "refs/tags"},
                               4 * 1024 * 1024);
    if (result.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to list repository refs");
    std::vector<GitRef> refs;
    std::size_t start{};
    while (start <= result.output.size()) {
        auto end = result.output.find('\n', start);
        if (end == std::string::npos) end = result.output.size();
        const std::string_view line(result.output.data() + start, end - start);
        if (!line.empty()) {
            const auto separator = line.find(' ');
            if (separator == std::string_view::npos) {
                throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git ref output");
            }
            const std::string oid(line.substr(0, separator));
            const std::string name(line.substr(separator + 1));
            if (!IsOid(oid) || name.empty()) {
                throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git ref output");
            }
            const auto type = name.rfind("refs/tags/", 0) == 0 ? "tag" : "branch";
            refs.push_back({Utf8Safe(name), type, LowerOid(oid)});
        }
        if (end == result.output.size()) break;
        start = end + 1;
    }
    return refs;
}

std::optional<std::string> GitService::ResolveCommit(const Repository& repository,
                                                     const std::optional<std::string>& ref) {
    if (!Available()) GitUnavailable();
    const auto value = Resolve(repository, ref, "commit");
    if (value.empty()) {
        if (ref && !ref->empty()) {
            throw ApiError(409, "REF_NOT_FOUND", "Ref does not exist in the repository");
        }
        return std::nullopt;
    }
    return value;
}

std::optional<std::string> GitService::DefaultBranchOid(const Repository& repository) {
    return ResolveCommit(repository, std::nullopt);
}

GitRef GitService::CreateRef(const Repository& repository, const GitActor& actor,
                             const std::string& name, const std::string& oid) {
    if (!Available()) GitUnavailable();
    const bool branch = name.rfind("refs/heads/", 0) == 0;
    const bool tag = name.rfind("refs/tags/", 0) == 0;
    if ((!branch && !tag) || name.size() <= (branch ? 11U : 10U)) {
        throw ApiError(400, "INVALID_ARGUMENT", "Only refs/heads/* and refs/tags/* can be created");
    }
    const auto checked = RunGit(Bare(repository), {"check-ref-format", name}, 64 * 1024);
    if (checked.exit_code != 0) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid ref name");
    }
    if (!IsOid(oid)) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid object id");
    }
    const auto target = RunGit(Bare(repository),
                               {"rev-parse", "--verify", "--quiet",
                                LowerOid(oid) + (branch ? "^{commit}" : "^{object}")},
                               64 * 1024);
    if (target.exit_code != 0) {
        throw ApiError(409, "REF_NOT_FOUND", "Target object does not exist");
    }

    auto mutex = MutationMutex(repository.id);
    std::lock_guard lock(*mutex);
    const auto current = store_.Find(repository.id);
    if (!current || current->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    if (const auto existing = RefValue(*current, name)) {
        (void)existing;
        throw ApiError(409, "ALREADY_EXISTS", "Ref already exists");
    }

    const auto operation_id = platform::NewId();
    const auto new_oid = LowerOid(oid);
    store_.InsertOperation(GitOperation{operation_id, repository.id, "prepared", actor.id,
                                        platform::NowMs(),
                                        {{name, std::string(40, '0'), new_oid}}});
    auto updated = RunGit(Bare(*current), {"update-ref", name, new_oid, std::string(40, '0')},
                          64 * 1024);
    if (updated.exit_code != 0) {
        Reconcile(operation_id);
        throw ApiError(409, "REF_CONFLICT", "Ref changed while it was being created");
    }
    Reconcile(operation_id);
    const auto operation = store_.FindOperation(operation_id);
    if (!operation || operation->state != "confirmed") {
        throw ApiError(503, "GIT_STORAGE_ERROR", "Ref creation could not be confirmed");
    }
    return GitRef{name, branch ? "branch" : "tag", new_oid};
}

void GitService::DeleteRef(const Repository& repository, const GitActor& actor,
                           const std::string& name, const std::string& expected_oid) {
    if (!Available()) GitUnavailable();
    const bool branch = name.rfind("refs/heads/", 0) == 0;
    const bool tag = name.rfind("refs/tags/", 0) == 0;
    if ((!branch && !tag) || name.size() <= (branch ? 11U : 10U)) {
        throw ApiError(400, "INVALID_ARGUMENT", "Only refs/heads/* and refs/tags/* can be deleted");
    }
    const auto checked = RunGit(Bare(repository), {"check-ref-format", name}, 64 * 1024);
    if (checked.exit_code != 0) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid ref name");
    }
    if (!IsOid(expected_oid)) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid expected object id");
    }
    auto mutex = MutationMutex(repository.id);
    std::lock_guard lock(*mutex);
    const auto current = store_.Find(repository.id);
    if (!current || current->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    if (name == "refs/heads/" + current->default_branch) {
        throw ApiError(409, "DEFAULT_BRANCH_PROTECTED", "The default branch cannot be deleted");
    }
    const auto actual = RefValue(*current, name);
    if (!actual) {
        throw ApiError(409, "REF_NOT_FOUND", "Ref does not exist in the repository");
    }
    const auto expected = LowerOid(expected_oid);
    if (*actual != expected) {
        throw ApiError(409, "REF_CONFLICT", "Ref changed; read the latest ref before deleting it");
    }

    const auto operation_id = platform::NewId();
    store_.InsertOperation(GitOperation{operation_id, repository.id, "prepared", actor.id,
                                        platform::NowMs(),
                                        {{name, expected, std::string(40, '0')}}});
    auto updated = RunGit(Bare(*current), {"update-ref", name, std::string(40, '0'), expected},
                          64 * 1024);
    if (updated.exit_code != 0) {
        Reconcile(operation_id);
        throw ApiError(409, "REF_CONFLICT", "Ref changed while it was being deleted");
    }
    Reconcile(operation_id);
    const auto operation = store_.FindOperation(operation_id);
    if (!operation || operation->state != "confirmed") {
        throw ApiError(503, "GIT_STORAGE_ERROR", "Ref deletion could not be confirmed");
    }
}

} // namespace hub::repository
