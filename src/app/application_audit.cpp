#include "app/application_internal.hpp"
#include "platform/observability.hpp"

namespace hub {
Page<AuditEvent> Application::ListAudit(const std::string& token, const AuditQuery& query) {
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return impl_->database.ListAudit(query);
    });
}

void Application::RecordRequestFailure(const std::string& transport, int status) noexcept {
    try {
        const auto& context = platform::CurrentRequestContext();
        const auto target = transport == "api" || transport == "git" || transport == "health" ||
            transport == "metrics" ? transport : "other";
        impl_->database.AppendAudit({0, platform::NewId(), context.request_id, context.actor_id,
            "HttpRequestRejected", status == 401 || status == 403 ? "denied" : "failure",
            target, platform::NowMs()});
    } catch (...) {
        platform::LogEvent("error", "audit.write_failed");
    }
}
} // namespace hub
