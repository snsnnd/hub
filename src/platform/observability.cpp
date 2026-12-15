#include "platform/observability.hpp"
#include "platform/crypto.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <locale>
#include <mutex>
#include <sstream>
#include <utility>

namespace hub::platform {
namespace {
thread_local RequestContext context;
std::mutex log_mutex;
bool file_sink{};
std::filesystem::path log_file;
constexpr std::array<std::string_view, 5> transports{"api", "git", "health", "metrics", "other"};
constexpr std::array<double, 6> buckets{0.005, 0.025, 0.1, 0.5, 2.0, 10.0};
struct HttpMetrics {
    std::array<unsigned long long, 6> statuses{};
    std::array<unsigned long long, 6> histogram{};
    unsigned long long count{};
    double seconds{};
};
struct Metrics {
    std::mutex mutex;
    std::array<HttpMetrics, 5> http{};
    unsigned long long inflight{}, rejected_api{}, rejected_git{}, process_failures{};
} metrics;

std::string Quote(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string output = "\"";
    for (const unsigned char byte : value) {
        if (byte == '"' || byte == '\\') { output += '\\'; output += static_cast<char>(byte); }
        else if (byte < 0x20 || byte >= 0x7f) {
            output += "\\u00"; output += hex[byte >> 4]; output += hex[byte & 15];
        } else output += static_cast<char>(byte);
    }
    return output + '"';
}
std::size_t CategoryIndex(std::string_view value) {
    const auto found = std::find(transports.begin(), transports.end(), value);
    return found == transports.end() ? transports.size() - 1 : static_cast<std::size_t>(found - transports.begin());
}
} // namespace

RequestContext& CurrentRequestContext() { return context; }
RequestScope::RequestScope(RequestContext value) : previous_(std::move(context)) { context = std::move(value); }
RequestScope::~RequestScope() { context = std::move(previous_); }

std::string FormatLogEvent(std::string_view level, std::string_view event,
                          const std::map<std::string, std::string>& fields) {
    constexpr std::array<std::string_view, 13> allowed{
        "transport", "status", "duration_ms", "error_code", "queue", "exit_code",
        "timed_out", "output_limited", "operation", "repository_id", "outcome", "timeout", "hook_mode"};
    std::string line = "{\"timestamp\":" + Quote(FormatTime(NowMs())) +
        ",\"level\":" + Quote(level) + ",\"event\":" + Quote(event) +
        ",\"request_id\":" + Quote(context.request_id) + ",\"actor_id\":" + Quote(context.actor_id);
    for (const auto& [key, value] : fields) {
        if (std::find(allowed.begin(), allowed.end(), key) != allowed.end()) {
            line += ',' + Quote(key) + ':' + Quote(value.substr(0, 128));
        }
    }
    return line + "}\n";
}

void UseLogFile(const std::filesystem::path& path) noexcept {
    try {
        std::lock_guard lock(log_mutex);
        file_sink = true;
        log_file = path;
    } catch (...) { file_sink = true; }
}

void LogEvent(std::string_view level, std::string_view event,
              const std::map<std::string, std::string>& fields) noexcept {
    try {
        const auto line = FormatLogEvent(level, event, fields);
        std::lock_guard lock(log_mutex);
        if (file_sink) {
            if (log_file.empty()) return;
            std::filesystem::create_directories(log_file.parent_path());
            std::ofstream output(log_file, std::ios::app | std::ios::binary);
            output << line;
        } else {
            std::cerr << line;
            std::cerr.flush();
        }
    } catch (...) { /* Observability must not replace the operation's result. */ }
}

std::string TransportCategory(std::string_view path) {
    if (path.rfind("/git/", 0) == 0) return "git";
    if (path.rfind("/api/", 0) == 0) return "api";
    if (path == "/health/live" || path == "/health/ready") return "health";
    if (path == "/metrics") return "metrics";
    return "other";
}
void RecordHttpStarted() noexcept {
    std::lock_guard lock(metrics.mutex); ++metrics.inflight;
}
void RecordHttpCompleted(std::string_view transport, int status, double seconds) noexcept {
    std::lock_guard lock(metrics.mutex);
    if (metrics.inflight) --metrics.inflight;
    auto& metric = metrics.http[CategoryIndex(transport)];
    const int status_class = status >= 100 && status < 600 ? status / 100 : 0;
    ++metric.statuses[static_cast<std::size_t>(status_class)];
    seconds = std::max(0.0, seconds);
    ++metric.count; metric.seconds += seconds;
    for (std::size_t i = 0; i < buckets.size(); ++i) if (seconds <= buckets[i]) ++metric.histogram[i];
}
void RecordQueueRejected(bool git) noexcept {
    std::lock_guard lock(metrics.mutex); ++(git ? metrics.rejected_git : metrics.rejected_api);
}
void RecordProcessFailure() noexcept {
    std::lock_guard lock(metrics.mutex); ++metrics.process_failures;
}
std::string PrometheusMetrics() {
    std::lock_guard lock(metrics.mutex);
    std::ostringstream out; out.imbue(std::locale::classic());
    out << "# HELP hub_http_requests_total Completed HTTP requests.\n# TYPE hub_http_requests_total counter\n";
    for (std::size_t i = 0; i < transports.size(); ++i) {
        for (std::size_t status = 0; status < 6; ++status) {
            out << "hub_http_requests_total{transport=\"" << transports[i] << "\",status_class=\""
                << (status == 0 ? "other" : std::to_string(status) + "xx") << "\"} " << metrics.http[i].statuses[status] << '\n';
        }
    }
    out << "# HELP hub_http_request_duration_seconds Request latency including queue wait.\n"
           "# TYPE hub_http_request_duration_seconds histogram\n";
    for (std::size_t i = 0; i < transports.size(); ++i) {
        const auto& metric = metrics.http[i];
        for (std::size_t b = 0; b < buckets.size(); ++b) {
            out << "hub_http_request_duration_seconds_bucket{transport=\"" << transports[i]
                << "\",le=\"" << buckets[b] << "\"} " << metric.histogram[b] << '\n';
        }
        out << "hub_http_request_duration_seconds_bucket{transport=\"" << transports[i] << "\",le=\"+Inf\"} " << metric.count << '\n';
        out << "hub_http_request_duration_seconds_sum{transport=\"" << transports[i] << "\"} " << metric.seconds << '\n';
        out << "hub_http_request_duration_seconds_count{transport=\"" << transports[i] << "\"} " << metric.count << '\n';
    }
    out << "# HELP hub_http_inflight_requests Requests accepted but not completed.\n# TYPE hub_http_inflight_requests gauge\n"
        << "hub_http_inflight_requests " << metrics.inflight << '\n'
        << "# HELP hub_queue_rejections_total Requests rejected by bounded work queues.\n# TYPE hub_queue_rejections_total counter\n"
        << "hub_queue_rejections_total{queue=\"api\"} " << metrics.rejected_api << '\n'
        << "hub_queue_rejections_total{queue=\"git\"} " << metrics.rejected_git << '\n'
        << "# HELP hub_process_failures_total Failed child process runs.\n# TYPE hub_process_failures_total counter\n"
        << "hub_process_failures_total " << metrics.process_failures << '\n';
    return out.str();
}
} // namespace hub::platform
