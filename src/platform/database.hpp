#pragma once

#include "contracts/models.hpp"

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace hub::platform {

class Statement {
public:
    Statement(sqlite3* database, std::string_view sql);
    ~Statement();
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void Bind(int index, std::string_view value);
    void Bind(int index, std::int64_t value);
    bool Step();
    std::string Text(int column) const;
    std::int64_t Int64(int column) const;
    double Real(int column) const;

private:
    sqlite3* database_;
    sqlite3_stmt* statement_{};
    bool done_{};
};

class Database {
public:
    explicit Database(const std::filesystem::path& database_file);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    template<class F>
    decltype(auto) WithConnection(F&& function) {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return std::forward<F>(function)(database_);
    }

    void Transaction(const std::function<void()>& work);
    bool Ping();
    bool Fts5Available();
    void AppendEvent(const hub::DomainEvent& event);
    void AppendAudit(const hub::AuditEvent& event);
    hub::Page<hub::AuditEvent> ListAudit(const hub::AuditQuery& query);

private:
    void Execute(std::string_view sql);
    void Migrate();

    sqlite3* database_{};
    std::recursive_mutex mutex_;
    bool fts5_checked_{};
    bool fts5_available_{};
};

}
