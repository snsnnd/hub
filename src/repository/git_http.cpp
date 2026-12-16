#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/observability.hpp"

#include <algorithm>
#include <cctype>

namespace hub::repository {

using git_detail::PathString;
using git_detail::GitUnavailable;

namespace {

constexpr std::size_t kGitOutputLimit = 256ULL * 1024 * 1024;

bool HeaderName(std::string_view value) {
    if (value.empty()) return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char byte) {
        return std::isalnum(byte) != 0 || byte == '-';
    });
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return value;
}

} // namespace

GitHttpResponse git_detail::ParseGitHttpResponse(std::shared_ptr<std::FILE> output, std::size_t size) {
    constexpr std::size_t max_header = 64 * 1024;
    if (!output || std::fflush(output.get()) != 0 || std::fseek(output.get(), 0, SEEK_SET) != 0) {
        GitUnavailable();
    }
    std::string prefix(std::min(size, max_header + 4), '\0');
    if (std::fread(prefix.data(), 1, prefix.size(), output.get()) != prefix.size()) GitUnavailable();
    auto separator = prefix.find("\r\n\r\n");
    std::size_t width = 4;
    const auto lf_separator = prefix.find("\n\n");
    if (lf_separator != std::string::npos &&
        (separator == std::string::npos || lf_separator < separator)) {
        separator = lf_separator;
        width = 2;
    }
    if (separator == std::string::npos || separator > max_header) GitUnavailable();
    GitHttpResponse response;
    std::string_view headers(prefix.data(), separator);
    for (std::size_t start = 0; start <= headers.size();) {
        const auto end = headers.find('\n', start);
        std::string line(headers.substr(start, end == std::string_view::npos ? headers.size() - start : end - start));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto colon = line.find(':');
        if (colon == std::string::npos || !HeaderName(std::string_view(line).substr(0, colon))) GitUnavailable();
        auto name = line.substr(0, colon);
        std::size_t value_start = colon + 1;
        while (value_start < line.size() && (line[value_start] == ' ' || line[value_start] == '\t')) ++value_start;
        auto value = line.substr(value_start);
        if (value.find('\r') != std::string::npos || value.find('\n') != std::string::npos) GitUnavailable();
        const auto lowered = Lower(name);
        if (lowered == "status") {
            if (value.size() < 3 || !std::isdigit(static_cast<unsigned char>(value[0])) ||
                !std::isdigit(static_cast<unsigned char>(value[1])) ||
                !std::isdigit(static_cast<unsigned char>(value[2]))) GitUnavailable();
            response.status = (value[0] - '0') * 100 + (value[1] - '0') * 10 + value[2] - '0';
        } else if (lowered != "content-length" && lowered != "transfer-encoding" && lowered != "connection") {
            response.headers.emplace_back(std::move(name), std::move(value));
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    const auto body_offset = separator + width;
    if (std::fseek(output.get(), static_cast<long>(body_offset), SEEK_SET) != 0) GitUnavailable();
    response.body_size = size - body_offset;
    response.read_body = [output = std::move(output)](char* buffer, std::size_t length) mutable -> std::size_t {
        if (!buffer) {
            output.reset();
            return 0;
        }
        if (!output) return 0;
        return std::fread(buffer, 1, std::min<std::size_t>(length, 64 * 1024), output.get());
    };
    return response;
}

GitHttpResponse GitService::Serve(const Repository& repository, const std::string& actor_id,
                                  const std::string& token_digest, bool write,
                                  const GitHttpRequest& request) {
    platform::RequestScope request_scope({
        request.request_id.empty() ? platform::CurrentRequestContext().request_id : request.request_id,
        actor_id});
    std::shared_ptr<std::mutex> mutex;
    std::unique_lock<std::mutex> mutation;
    if (write) {
        mutex = MutationMutex(repository.id);
        mutation = std::unique_lock<std::mutex>(*mutex);
        const auto current = store_.Find(repository.id);
        if (!current || current->state != "ready") {
            throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
        }
    }
    if (write && !std::filesystem::is_regular_file(request.hook_executable)) GitUnavailable();
    const auto operation_id = write ? platform::NewId() : std::string{};
    std::map<std::string, std::string> environment{
        {"GIT_PROJECT_ROOT", PathString(root_)},
        {"GIT_HTTP_EXPORT_ALL", "1"},
        {"PATH_INFO", request.path_info},
        {"REQUEST_METHOD", request.method},
        {"QUERY_STRING", request.query},
        {"CONTENT_TYPE", request.content_type},
        {"CONTENT_LENGTH", std::to_string(request.body.size())},
        {"REMOTE_USER", actor_id},
        {"REMOTE_ADDR", request.remote_address},
        {"HUB_HOOK_EXECUTABLE", PathString(request.hook_executable)},
        {"HUB_DB_PATH", PathString(database_path_)},
        {"HUB_TOKEN_DIGEST", token_digest},
        {"HUB_PRINCIPAL_KIND", actor_id.rfind("service_account:", 0) == 0 ? "agent" : "human"},
        {"HUB_ACTOR_ID", actor_id},
        {"HUB_PROJECT_ID", repository.project_id},
        {"HUB_REPOSITORY_ID", repository.id},
        {"HUB_DEFAULT_BRANCH", repository.default_branch},
        {"HUB_OPERATION_ID", operation_id},
        {"HUB_REQUEST_ID", platform::CurrentRequestContext().request_id}
    };
    if (request.git_protocol == "version=2") environment["HTTP_GIT_PROTOCOL"] = request.git_protocol;
    try {
        // Spool before publishing headers: timeout/limit failures and push reconciliation must
        // still be able to fail the HTTP request. No pack-sized stdout string is retained.
        auto* file = std::tmpfile();
        if (!file) GitUnavailable();
        auto output = std::shared_ptr<std::FILE>(file, std::fclose);
        std::size_t output_size{};
        platform::ProcessOptions options{{"git", "http-backend"}, std::move(environment),
                                         request.body, kGitOutputLimit,
                                         write ? std::chrono::minutes(5) : std::chrono::minutes(2)};
        options.output_consumer = [&](std::string_view chunk) {
            if (std::fwrite(chunk.data(), 1, chunk.size(), output.get()) != chunk.size()) GitUnavailable();
            output_size += chunk.size();
        };
        platform::RunProcess(options);
        bool refs_changed{};
        if (write) {
            Reconcile(operation_id);
            const auto operation = store_.FindOperation(operation_id);
            if (operation && operation->state == "confirmed") {
                for (const auto& ref : operation->refs) {
                    if (ref.old_oid != ref.new_oid) {
                        refs_changed = true;
                        break;
                    }
                }
            }
        }
        auto response = git_detail::ParseGitHttpResponse(std::move(output), output_size);
        response.refs_changed = refs_changed;
        return response;
    } catch (...) {
        if (write) {
            try { Reconcile(operation_id); } catch (...) {}
        }
        throw;
    }
}

} // namespace hub::repository
