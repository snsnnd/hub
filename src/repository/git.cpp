#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/observability.hpp"

#include <algorithm>
#include <cctype>

namespace hub::repository::git_detail {

std::string PathString(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(utf8.data()), utf8.size());
}

[[noreturn]] void GitUnavailable() {
    try {
        platform::LogEvent("error", "git.failed", {{"error_code", "GIT_UNAVAILABLE"}});
    } catch (...) {
        // Keep the existing backend error even if log field allocation fails.
    }
    throw ApiError(503, "GIT_UNAVAILABLE", "Git backend is unavailable");
}

std::string TrimLine(std::string value) {
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n')) value.pop_back();
    return value;
}

bool IsOid(std::string_view value) {
    return value.size() == 40 && std::all_of(value.begin(), value.end(), [](char byte) {
        return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F');
    });
}

std::string LowerOid(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return value;
}

std::string Utf8Safe(const std::string& value) {
    std::string output;
    output.reserve(value.size());
    std::size_t offset{};
    while (offset < value.size()) {
        const auto first = static_cast<unsigned char>(value[offset]);
        if (first < 0x80) {
            output.push_back(static_cast<char>(first));
            ++offset;
            continue;
        }
        const int remaining = first >= 0xC2 && first <= 0xDF ? 1 :
                              first >= 0xE0 && first <= 0xEF ? 2 :
                              first >= 0xF0 && first <= 0xF4 ? 3 : -1;
        if (remaining < 0 || value.size() - offset - 1 < static_cast<std::size_t>(remaining)) {
            output.push_back('?');
            ++offset;
            continue;
        }
        bool valid = true;
        for (int index = 1; index <= remaining; ++index) {
            if ((static_cast<unsigned char>(value[offset + index]) & 0xC0) != 0x80) {
                valid = false;
                break;
            }
        }
        if (!valid) {
            output.push_back('?');
            ++offset;
            continue;
        }
        output.append(value, offset, static_cast<std::size_t>(remaining) + 1);
        offset += static_cast<std::size_t>(remaining) + 1;
    }
    return output;
}

} // namespace hub::repository::git_detail

namespace hub::repository {

using git_detail::PathString;

GitService::GitService(const std::filesystem::path& data_dir, platform::Database& database, Store& store)
    : root_(data_dir / "repositories"), data_dir_(data_dir), database_path_(data_dir / "db" / "hub.db"),
      database_(database), store_(store) {
    std::filesystem::create_directories(root_);
}

bool GitService::Available() {
    std::call_once(availability_once_, [&] {
        try {
            const auto version = platform::RunProcess({{"git", "--version"}, {}, {}, 64 * 1024,
                                                       std::chrono::seconds(10)});
            available_ = version.exit_code == 0 && version.output.rfind("git version ", 0) == 0;
        } catch (const ApiError&) {
            available_ = false;
        }
    });
    return available_;
}

std::shared_ptr<std::mutex> GitService::MutationMutex(const std::string& id) {
    std::lock_guard lock(mutex_map_mutex_);
    if (const auto existing = mutexes_[id].lock()) return existing;
    auto created = std::make_shared<std::mutex>();
    mutexes_[id] = created;
    return created;
}

std::shared_ptr<std::mutex> GitService::LockRepository(const std::string& id) {
    return MutationMutex(id);
}
std::filesystem::path GitService::Bare(const Repository& repository) const {
    return root_ / (repository.id + ".git");
}

platform::ProcessResult GitService::RunGit(const std::filesystem::path& bare,
                                           std::vector<std::string> arguments, std::size_t limit,
                                           std::chrono::milliseconds timeout,
                                           const std::map<std::string, std::string>& environment,
                                           std::string_view input) const {
    std::vector<std::string> command{"git", "--git-dir", PathString(bare)};
    command.insert(command.end(), arguments.begin(), arguments.end());
    return platform::RunProcess({std::move(command), environment, input, limit, timeout});
}

} // namespace hub::repository
