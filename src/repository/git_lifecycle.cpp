#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <fstream>

namespace hub::repository {

using git_detail::PathString;
using git_detail::GitUnavailable;
using git_detail::TrimLine;

namespace {

void RequireSuccess(const platform::ProcessResult& result) {
    if (result.exit_code != 0) GitUnavailable();
}

} // namespace

PreparedRepository::PreparedRepository(std::filesystem::path staging, std::filesystem::path final)
    : staging_(std::move(staging)), final_(std::move(final)) {}

PreparedRepository::~PreparedRepository() { Cleanup(); }

PreparedRepository::PreparedRepository(PreparedRepository&& other) noexcept
    : staging_(std::move(other.staging_)), final_(std::move(other.final_)),
      published_(other.published_), committed_(other.committed_) {
    other.committed_ = true;
}

PreparedRepository& PreparedRepository::operator=(PreparedRepository&& other) noexcept {
    if (this != &other) {
        Cleanup();
        staging_ = std::move(other.staging_);
        final_ = std::move(other.final_);
        published_ = other.published_;
        committed_ = other.committed_;
        other.committed_ = true;
    }
    return *this;
}

void PreparedRepository::Publish() {
    if (published_ || committed_) throw ApiError(500, "GIT_STORAGE_ERROR", "Repository creation state is invalid");
    std::filesystem::rename(staging_, final_);
    published_ = true;
}

void PreparedRepository::Commit() { committed_ = true; }

void PreparedRepository::Cleanup() noexcept {
    if (committed_) return;
    std::error_code error;
    if (published_) std::filesystem::remove_all(final_, error);
    else std::filesystem::remove_all(staging_, error);
    committed_ = true;
}

PreparedRepository GitService::Prepare(const std::string& id, const std::string& default_branch) {
    if (!Available()) GitUnavailable();
    const auto checked = platform::RunProcess({{"git", "check-ref-format", "--branch", default_branch},
                                               {}, {}, 64 * 1024, std::chrono::seconds(10)});
    if (checked.exit_code != 0 || TrimLine(checked.output) != default_branch) {
        throw ApiError(400, "INVALID_ARGUMENT", "Invalid default branch");
    }
    const auto final = root_ / (id + ".git");
    if (std::filesystem::exists(final)) throw ApiError(503, "GIT_STORAGE_ERROR", "Repository path already exists");
    const auto staging = root_ / ("." + id + ".creating-" + platform::NewId());
    try {
        RequireSuccess(platform::RunProcess({{"git", "init", "--bare", "--initial-branch=" + default_branch,
                                              PathString(staging)}, {}, {}, 1024 * 1024,
                                             std::chrono::seconds(30)}));
        RequireSuccess(platform::RunProcess({{"git", "--git-dir", PathString(staging), "config",
                                              "http.receivepack", "true"}, {}, {}, 64 * 1024,
                                             std::chrono::seconds(10)}));
        RequireSuccess(platform::RunProcess({{"git", "--git-dir", PathString(staging), "config",
                                              "receive.advertiseAtomic", "true"}, {}, {}, 64 * 1024,
                                             std::chrono::seconds(10)}));
        const auto hook = [&](const char* name) {
            const auto path = staging / "hooks" / name;
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            if (!output) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to create repository hook");
            output << "#!/bin/sh\n"
                      "test -n \"${HUB_HOOK_EXECUTABLE:-}\" || exit 1\n"
                      "exec \"$HUB_HOOK_EXECUTABLE\" " << name << "\n";
            output.close();
            if (!output) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to write repository hook");
            std::error_code permission_error;
            std::filesystem::permissions(path,
                std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec |
                std::filesystem::perms::others_exec, std::filesystem::perm_options::add,
                permission_error);
        };
        hook("pre-receive");
        hook("post-receive");
        return PreparedRepository(staging, final);
    } catch (...) {
        std::error_code error;
        std::filesystem::remove_all(staging, error);
        throw;
    }
}

void GitService::CleanupStaging(const std::string& id) {
    const auto prefix = "." + id + ".creating-";
    std::error_code error;
    for (std::filesystem::directory_iterator iterator(root_, error), end; !error && iterator != end;
         iterator.increment(error)) {
        const auto name = iterator->path().filename().string();
        if (name.rfind(prefix, 0) == 0) {
            std::error_code removed;
            std::filesystem::remove_all(iterator->path(), removed);
        }
    }
}

void GitService::MoveToTrash(const std::string& id) {
    const auto trash = data_dir_ / "trash";
    std::error_code error;
    std::filesystem::create_directories(trash, error);
    if (error) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to create the trash directory");
    const auto source = root_ / (id + ".git");
    if (!std::filesystem::exists(source)) return;
    const auto target = trash / (id + ".git");
    if (std::filesystem::exists(target)) {
        throw ApiError(503, "GIT_STORAGE_ERROR", "Repository trash path already exists");
    }
    std::filesystem::rename(source, target, error);
    if (error) throw ApiError(503, "GIT_STORAGE_ERROR", "Unable to move the repository into trash");
}

void GitService::RestoreFromTrash(const std::string& id) {
    const auto source = data_dir_ / "trash" / (id + ".git");
    if (!std::filesystem::exists(source)) return;
    std::error_code error;
    std::filesystem::rename(source, root_ / (id + ".git"), error);
}

void GitService::PurgeTrash(const std::string& id) {
    std::error_code error;
    std::filesystem::remove_all(data_dir_ / "trash" / (id + ".git"), error);
}

} // namespace hub::repository
