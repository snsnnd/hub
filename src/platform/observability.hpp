#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace hub::platform {

struct RequestContext {
    std::string request_id;
    std::string actor_id;
};

// A worker must own a scope; nested scopes restore the previous context.
RequestContext& CurrentRequestContext();
class RequestScope {
public:
    explicit RequestScope(RequestContext context);
    ~RequestScope();
    RequestScope(const RequestScope&) = delete;
    RequestScope& operator=(const RequestScope&) = delete;
private:
    RequestContext previous_;
};

// Only allowlisted metadata keys are serialized. Never pass messages, bodies,
// credentials, process arguments/output or arbitrary request paths as values.
std::string FormatLogEvent(std::string_view level, std::string_view event,
                          const std::map<std::string, std::string>& fields = {});
// Hook processes redirect JSON logs to a file, never their Git protocol stderr.
// Empty/unwritable paths suppress JSON output instead of falling back to stderr.
void UseLogFile(const std::filesystem::path& path) noexcept;
void LogEvent(std::string_view level, std::string_view event,
              const std::map<std::string, std::string>& fields = {}) noexcept;

// Labels are bounded internally, including when these helpers get unknown input.
std::string TransportCategory(std::string_view path);
void RecordHttpStarted() noexcept;
void RecordHttpCompleted(std::string_view transport, int status, double seconds) noexcept;
void RecordQueueRejected(bool git) noexcept;
void RecordProcessFailure() noexcept;
std::string PrometheusMetrics();

} // namespace hub::platform
