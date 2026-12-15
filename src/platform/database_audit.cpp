#include "platform/database.hpp"
#include "platform/crypto.hpp"
#include "contracts/error.hpp"

#include <array>
#include <charconv>
#include <limits>

namespace hub::platform {
namespace {
[[noreturn]] void InvalidAuditQuery() {
    throw ApiError(400, "INVALID_ARGUMENT", "Invalid audit filters, limit or cursor");
}
std::int64_t CursorNumber(std::string_view text) {
    std::int64_t number{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (error != std::errc{} || end != text.data() + text.size() || number < 1 ||
        text != std::to_string(number)) InvalidAuditQuery();
    return number;
}
} // namespace

void Database::AppendAudit(const hub::AuditEvent& event) {
    WithConnection([&](sqlite3* database) {
        Statement insert(database, "INSERT INTO audit_events"
            "(id,request_id,actor_id,action,outcome,target,occurred_at) VALUES(?,?,?,?,?,?,?)");
        insert.Bind(1, event.id);
        insert.Bind(2, event.request_id);
        insert.Bind(3, event.actor_id);
        insert.Bind(4, event.action);
        insert.Bind(5, event.outcome);
        insert.Bind(6, event.target);
        insert.Bind(7, event.occurred_at);
        insert.Step();
    });
}

hub::Page<hub::AuditEvent> Database::ListAudit(const hub::AuditQuery& query) {
    if (query.limit < 1 || query.limit > 200) InvalidAuditQuery();
    const std::array filters{query.actor, query.action, query.outcome, query.target};
    std::string identity;
    for (const auto& filter : filters) {
        if (filter && filter->size() > 128) InvalidAuditQuery();
        identity += filter ? std::to_string(filter->size()) + ':' + *filter : "-";
        identity += ';';
    }
    if (query.outcome && *query.outcome != "success" && *query.outcome != "denied" &&
        *query.outcome != "failure") InvalidAuditQuery();
    const auto fingerprint = TokenDigest(identity);
    return WithConnection([&](sqlite3* database) {
        std::int64_t upper{}, after{};
        Statement maximum(database, "SELECT COALESCE(MAX(sequence),0) FROM audit_events");
        if (maximum.Step()) upper = maximum.Int64(0);
        if (query.cursor) {
            const auto& cursor = *query.cursor;
            if (cursor.size() > 128 || cursor.rfind("a1:", 0) != 0) InvalidAuditQuery();
            const auto split = cursor.find(':', 3);
            const auto last = split == std::string::npos ? split : cursor.find(':', split + 1);
            if (split == std::string::npos || last == std::string::npos ||
                cursor.substr(last + 1) != fingerprint) InvalidAuditQuery();
            const auto snapshot = CursorNumber(std::string_view(cursor).substr(3, split - 3));
            after = CursorNumber(std::string_view(cursor).substr(split + 1, last - split - 1));
            if (after > snapshot || snapshot > upper) InvalidAuditQuery();
            upper = snapshot;
        }
        std::string sql = "SELECT sequence,id,request_id,actor_id,action,outcome,target,occurred_at "
                          "FROM audit_events WHERE sequence>? AND sequence<=?";
        constexpr std::array<std::string_view, 4> columns{"actor_id", "action", "outcome", "target"};
        for (std::size_t index = 0; index < filters.size(); ++index) {
            if (filters[index]) sql += " AND " + std::string(columns[index]) + "=?";
        }
        sql += " ORDER BY sequence ASC LIMIT ?";
        Statement select(database, sql);
        select.Bind(1, after); select.Bind(2, upper);
        int parameter = 3;
        for (const auto& filter : filters) if (filter) select.Bind(parameter++, *filter);
        select.Bind(parameter, static_cast<std::int64_t>(query.limit) + 1);
        hub::Page<hub::AuditEvent> result;
        while (select.Step()) {
            result.items.push_back({select.Int64(0), select.Text(1), select.Text(2), select.Text(3),
                                    select.Text(4), select.Text(5), select.Text(6), select.Int64(7)});
        }
        if (result.items.size() > static_cast<std::size_t>(query.limit)) {
            result.items.resize(static_cast<std::size_t>(query.limit));
            result.next_cursor = "a1:" + std::to_string(upper) + ':' +
                std::to_string(result.items.back().sequence) + ':' + fingerprint;
        }
        return result;
    });
}
} // namespace hub::platform
