#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <charconv>

namespace hub::repository {

using git_detail::GitUnavailable;
using git_detail::TrimLine;
using git_detail::IsOid;
using git_detail::LowerOid;
using git_detail::Utf8Safe;

namespace {

std::int64_t ParseCount(std::string_view value) {
    std::int64_t number{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
    if (error != std::errc{} || end != value.data() + value.size() || number < 0) {
        throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git output");
    }
    return number;
}

void ValidatePath(const std::string& path) {
    if (path.empty()) return;
    if (path.size() > 4096 || path.front() == '/') {
        throw ApiError(400, "INVALID_ARGUMENT", "path must be a repository-relative path");
    }
    std::size_t start{};
    for (;;) {
        auto end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        const std::string_view segment(path.data() + start, end - start);
        if (segment.empty() || segment == "." || segment == "..") {
            throw ApiError(400, "INVALID_ARGUMENT", "path must be a repository-relative path");
        }
        for (const unsigned char byte : segment) {
            if (byte < 0x20 || byte == 0x7f || byte == '\\') {
                throw ApiError(400, "INVALID_ARGUMENT", "path contains unsupported characters");
            }
        }
        if (end == path.size()) return;
        start = end + 1;
    }
}

std::string StatusName(char letter) {
    switch (letter) {
        case 'A': return "added";
        case 'M': return "modified";
        case 'D': return "deleted";
        case 'R': return "renamed";
        case 'C': return "copied";
        case 'T': return "type_changed";
        default: return "unknown";
    }
}

std::vector<std::string> SplitNul(std::string_view value) {
    std::vector<std::string> tokens;
    std::size_t start{};
    while (start < value.size()) {
        const auto end = value.find('\0', start);
        if (end == std::string_view::npos) break;
        tokens.emplace_back(value.substr(start, end - start));
        start = end + 1;
    }
    return tokens;
}

std::vector<GitFileChange> ParseChanges(const std::string& name_status, const std::string& numstat) {
    const auto statuses = SplitNul(name_status);
    const auto counts = SplitNul(numstat);
    std::vector<GitFileChange> changes;
    std::size_t status_index{};
    std::size_t count_index{};
    while (status_index < statuses.size()) {
        const std::string& status = statuses[status_index++];
        if (status.empty()) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
        const char letter = status.front();
        const bool paired = letter == 'R' || letter == 'C';
        GitFileChange change;
        change.status = StatusName(letter);
        if (status_index + (paired ? 2 : 1) > statuses.size()) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
        }
        if (paired) change.old_path = Utf8Safe(statuses[status_index++]);
        change.path = Utf8Safe(statuses[status_index++]);
        if (count_index >= counts.size()) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
        }
        const std::string& entry = counts[count_index++];
        const auto first = entry.find('\t');
        const auto second = first == std::string::npos ? std::string::npos : entry.find('\t', first + 1);
        if (first == std::string::npos || second == std::string::npos) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
        }
        const auto additions = std::string_view(entry).substr(0, first);
        const auto deletions = std::string_view(entry).substr(first + 1, second - first - 1);
        const auto inline_path = std::string_view(entry).substr(second + 1);
        if (paired) {
            if (!inline_path.empty() || count_index + 2 > counts.size()) {
                throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
            }
            count_index += 2;
        } else if (inline_path.empty()) {
            if (count_index >= counts.size()) {
                throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git diff output");
            }
            ++count_index;
        }
        if (additions == "-" || deletions == "-") {
            change.binary = true;
        } else {
            change.insertions = ParseCount(additions);
            change.deletions = ParseCount(deletions);
        }
        changes.push_back(std::move(change));
    }
    return changes;
}

CommitStats Summarize(const std::vector<GitFileChange>& files) {
    CommitStats stats;
    stats.files_changed = static_cast<std::int64_t>(files.size());
    for (const auto& file : files) {
        stats.insertions += file.insertions;
        stats.deletions += file.deletions;
    }
    return stats;
}

} // namespace

CommitPage GitService::ListCommits(const Repository& repository, const std::optional<std::string>& ref,
                                   int limit, std::int64_t offset) {
    if (!Available()) GitUnavailable();
    const auto head = Resolve(repository, ref, "commit");
    CommitPage page;
    if (head.empty()) {
        if (ref && !ref->empty()) {
            throw ApiError(409, "REF_NOT_FOUND", "Ref does not exist in the repository");
        }
        return page;
    }
    const auto result = RunGit(Bare(repository),
                               {"log", "--no-show-signature", "--skip=" + std::to_string(offset),
                                "-n", std::to_string(static_cast<std::int64_t>(limit) + 1),
                                "--format=%H%x00%P%x00%an%x00%ae%x00%at%x00%cn%x00%ce%x00%ct%x00%s",
                                head},
                               2 * 1024 * 1024);
    if (result.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to read commit history");
    std::size_t start{};
    while (start < result.output.size()) {
        auto end = result.output.find('\n', start);
        if (end == std::string::npos) end = result.output.size();
        const std::string_view line(result.output.data() + start, end - start);
        start = end + 1;
        if (line.empty()) continue;
        std::vector<std::string_view> fields;
        std::size_t field_start{};
        for (;;) {
            const auto separator = line.find('\0', field_start);
            if (separator == std::string_view::npos) {
                fields.push_back(line.substr(field_start));
                break;
            }
            fields.push_back(line.substr(field_start, separator - field_start));
            field_start = separator + 1;
        }
        if (fields.size() != 9 || !IsOid(fields[0])) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git log output");
        }
        GitCommit commit;
        commit.oid = LowerOid(std::string(fields[0]));
        std::size_t parent_start{};
        while (parent_start < fields[1].size()) {
            auto parent_end = fields[1].find(' ', parent_start);
            if (parent_end == std::string_view::npos) parent_end = fields[1].size();
            commit.parents.emplace_back(fields[1].substr(parent_start, parent_end - parent_start));
            parent_start = parent_end + 1;
        }
        commit.author_name = Utf8Safe(std::string(fields[2]));
        commit.author_email = Utf8Safe(std::string(fields[3]));
        commit.authored_at = ParseCount(fields[4]) * 1000;
        commit.committer_name = Utf8Safe(std::string(fields[5]));
        commit.committer_email = Utf8Safe(std::string(fields[6]));
        commit.committed_at = ParseCount(fields[7]) * 1000;
        commit.subject = Utf8Safe(std::string(fields[8]));
        page.items.push_back(std::move(commit));
    }
    if (page.items.size() > static_cast<std::size_t>(limit)) {
        page.items.resize(static_cast<std::size_t>(limit));
        page.next_offset = offset + limit;
    }
    return page;
}

CommitDetail GitService::GetCommit(const Repository& repository, const std::string& oid) {
    if (!Available()) GitUnavailable();
    const auto bare = Bare(repository);
    const auto resolved = RunGit(bare, {"rev-parse", "--verify", "--quiet", oid + "^{commit}"}, 64 * 1024);
    if (resolved.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Commit not found");
    const auto commit_oid = LowerOid(TrimLine(resolved.output));
    if (!IsOid(commit_oid)) throw ApiError(404, "NOT_FOUND", "Commit not found");
    const auto shown = RunGit(bare, {"show", "--no-show-signature", "-s",
                                     "--format=%H%n%P%n%an%n%ae%n%at%n%cn%n%ce%n%ct%n%s%n%B%x00",
                                     commit_oid},
                              2 * 1024 * 1024);
    if (shown.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Commit not found");
    const auto& output = shown.output;
    std::vector<std::string> lines;
    std::size_t start{};
    for (int index = 0; index < 9; ++index) {
        const auto end = output.find('\n', start);
        if (end == std::string::npos) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git show output");
        lines.push_back(output.substr(start, end - start));
        start = end + 1;
    }
    const auto terminator = output.find('\0', start);
    if (terminator == std::string::npos) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git show output");
    CommitDetail detail;
    detail.commit.oid = LowerOid(lines[0]);
    std::size_t parent_start{};
    while (parent_start < lines[1].size()) {
        auto parent_end = lines[1].find(' ', parent_start);
        if (parent_end == std::string::npos) parent_end = lines[1].size();
        detail.commit.parents.emplace_back(lines[1].substr(parent_start, parent_end - parent_start));
        parent_start = parent_end + 1;
    }
    detail.commit.author_name = Utf8Safe(lines[2]);
    detail.commit.author_email = Utf8Safe(lines[3]);
    detail.commit.authored_at = ParseCount(lines[4]) * 1000;
    detail.commit.committer_name = Utf8Safe(lines[5]);
    detail.commit.committer_email = Utf8Safe(lines[6]);
    detail.commit.committed_at = ParseCount(lines[7]) * 1000;
    detail.commit.subject = Utf8Safe(lines[8]);
    detail.message = Utf8Safe(output.substr(start, terminator - start));
    if (!IsOid(detail.commit.oid)) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected git show output");

    const auto status = RunGit(bare, {"diff-tree", "--no-ext-diff", "--no-textconv", "--root",
                                      "--no-commit-id", "-r", "-M", "-z", "--name-status", commit_oid},
                               2 * 1024 * 1024);
    if (status.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to read commit changes");
    const auto numstat = RunGit(bare, {"diff-tree", "--no-ext-diff", "--no-textconv", "--root",
                                       "--no-commit-id", "-r", "-M", "-z", "--numstat", commit_oid},
                                2 * 1024 * 1024);
    if (numstat.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to read commit changes");
    detail.files = ParseChanges(status.output, numstat.output);
    detail.stats = Summarize(detail.files);
    return detail;
}

TreeListing GitService::GetTree(const Repository& repository, const std::optional<std::string>& ref,
                                const std::string& path) {
    if (!Available()) GitUnavailable();
    ValidatePath(path);
    const auto bare = Bare(repository);
    const auto commit = Resolve(repository, ref, "commit");
    if (commit.empty()) {
        if (ref && !ref->empty()) {
            throw ApiError(409, "REF_NOT_FOUND", "Ref does not exist in the repository");
        }
        throw ApiError(404, "NOT_FOUND", "Tree not found");
    }
    std::string tree;
    if (path.empty()) {
        const auto resolved = RunGit(bare, {"rev-parse", "--verify", "--quiet",
                                            commit + "^{tree}"}, 64 * 1024);
        if (resolved.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Tree not found");
        tree = TrimLine(resolved.output);
    } else {
        const auto resolved = RunGit(bare, {"rev-parse", "--verify", "--quiet",
                                            commit + ":" + path}, 64 * 1024);
        if (resolved.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Tree not found");
        tree = TrimLine(resolved.output);
        const auto type = RunGit(bare, {"cat-file", "-t", tree}, 64 * 1024);
        if (type.exit_code != 0 || TrimLine(type.output) != "tree") {
            throw ApiError(404, "NOT_FOUND", "Tree not found");
        }
    }
    if (!IsOid(tree)) throw ApiError(404, "NOT_FOUND", "Tree not found");
    tree = LowerOid(tree);
    TreeListing listing;
    listing.ref = (ref && !ref->empty())
                      ? (IsOid(*ref) ? LowerOid(*ref) : *ref)
                      : "refs/heads/" + repository.default_branch;
    listing.oid = tree;
    listing.path = path;
    const auto result = RunGit(bare, {"ls-tree", "-l", "-z", tree}, 2 * 1024 * 1024);
    if (result.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to list the tree");
    for (const auto& token : SplitNul(result.output)) {
        if (listing.items.size() >= 1000) {
            listing.truncated = true;
            break;
        }
        const auto tab = token.find('\t');
        if (tab == std::string::npos) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected ls-tree output");
        const std::string_view meta(token.data(), tab);
        const auto first = meta.find(' ');
        const auto second = first == std::string_view::npos ? std::string_view::npos
                                                            : meta.find(' ', first + 1);
        if (first == std::string_view::npos || second == std::string_view::npos) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected ls-tree output");
        }
        const std::string mode(meta.substr(0, first));
        const std::string type(meta.substr(first + 1, second - first - 1));
        if (type != "blob" && type != "tree" && type != "commit") {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected ls-tree output");
        }
        const auto rest = meta.substr(second + 1);
        if (rest.size() < 40 || !IsOid(rest.substr(0, 40))) {
            throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected ls-tree output");
        }
        TreeEntry entry;
        entry.mode = mode;
        entry.type = type;
        entry.oid = LowerOid(std::string(rest.substr(0, 40)));
        auto size = rest.substr(40);
        while (!size.empty() && size.front() == ' ') size.remove_prefix(1);
        if (!size.empty() && size != "-") entry.size = ParseCount(size);
        entry.name = Utf8Safe(token.substr(tab + 1));
        if (entry.name.empty()) throw ApiError(503, "GIT_STORAGE_ERROR", "Unexpected ls-tree output");
        entry.path = path.empty() ? entry.name : path + "/" + entry.name;
        listing.items.push_back(std::move(entry));
    }
    return listing;
}

BlobContent GitService::GetBlob(const Repository& repository, const std::string& oid) {
    if (!Available()) GitUnavailable();
    const auto bare = Bare(repository);
    const auto name = LowerOid(oid);
    const auto type = RunGit(bare, {"cat-file", "-t", name}, 64 * 1024);
    if (type.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Object not found");
    if (TrimLine(type.output) != "blob") {
        throw ApiError(400, "INVALID_ARGUMENT", "Object is not a blob");
    }
    const auto sized = RunGit(bare, {"cat-file", "-s", name}, 64 * 1024);
    if (sized.exit_code != 0) throw ApiError(404, "NOT_FOUND", "Object not found");
    const auto size = ParseCount(TrimLine(sized.output));
    constexpr std::int64_t limit = 2 * 1024 * 1024;
    if (size > limit) throw ApiError(413, "PAYLOAD_TOO_LARGE", "Blob exceeds 2 MiB");
    const auto content = RunGit(bare, {"cat-file", "blob", name},
                                static_cast<std::size_t>(size) + 64 * 1024);
    if (content.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to read the blob");
    BlobContent blob;
    blob.oid = name;
    blob.size = size;
    blob.content_base64 = platform::Base64Encode(content.output);
    return blob;
}

DiffResult GitService::GetDiff(const Repository& repository, const std::string& base,
                               const std::string& head) {
    if (!Available()) GitUnavailable();
    const auto base_oid = Resolve(repository, base, "commit");
    if (base_oid.empty()) throw ApiError(409, "REF_NOT_FOUND", "Base ref does not exist in the repository");
    const auto head_oid = Resolve(repository, head, "commit");
    if (head_oid.empty()) throw ApiError(409, "REF_NOT_FOUND", "Head ref does not exist in the repository");
    const auto bare = Bare(repository);
    const auto status = RunGit(bare, {"diff", "--no-ext-diff", "--no-textconv", "-M", "-z",
                                      "--name-status", base_oid, head_oid, "--"},
                               2 * 1024 * 1024);
    if (status.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to compute the diff");
    const auto numstat = RunGit(bare, {"diff", "--no-ext-diff", "--no-textconv", "-M", "-z",
                                       "--numstat", base_oid, head_oid, "--"},
                                2 * 1024 * 1024);
    if (numstat.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to compute the diff");
    const auto patch = RunGit(bare, {"diff", "--no-ext-diff", "--no-textconv", "-M", "--patch",
                                     base_oid, head_oid, "--"},
                              5 * 1024 * 1024, std::chrono::seconds(60));
    if (patch.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to compute the diff");
    DiffResult diff;
    diff.base_ref = IsOid(base) ? LowerOid(base) : base;
    diff.base_oid = base_oid;
    diff.head_ref = IsOid(head) ? LowerOid(head) : head;
    diff.head_oid = head_oid;
    diff.files = ParseChanges(status.output, numstat.output);
    diff.stats = Summarize(diff.files);
    diff.patch = Utf8Safe(patch.output);
    return diff;
}

std::optional<std::string> GitService::ReadFile(const Repository& repository,
                                                const std::string& commit_oid,
                                                const std::string& path,
                                                std::size_t max_size) {
    ValidatePath(path);
    const auto bare = Bare(repository);
    const std::string spec = commit_oid + ":" + path;
    const auto type = RunGit(bare, {"cat-file", "-t", spec}, 4096);
    if (type.exit_code != 0) return std::nullopt;
    if (TrimLine(type.output) != "blob") return std::nullopt;
    const auto content = RunGit(bare, {"cat-file", "blob", spec}, max_size + 1,
                                std::chrono::seconds(30));
    if (content.exit_code != 0) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to read the file");
    if (content.output.size() > max_size) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "Repository file exceeds the size limit");
    }
    return content.output;
}

std::string GitService::Archive(const Repository& repository, const std::string& commit_oid) {
    const auto archive = RunGit(Bare(repository), {"archive", "--format=tar", commit_oid},
                                256 * 1024 * 1024, std::chrono::minutes(5));
    if (archive.exit_code != 0) {
        throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to export the commit snapshot");
    }
    return archive.output;
}

} // namespace hub::repository
