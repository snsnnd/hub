#pragma once

#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"
#include "platform/process.hpp"

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

namespace hub::tests {

void Check(bool condition, const std::string& message);
void ExpectError(int status, const std::string& code, const std::function<void()>& action,
                 const std::source_location& location = std::source_location::current());

struct TempDirectory {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("hub-tests-" + hub::platform::NewId());
    TempDirectory() { std::filesystem::create_directories(path); }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};

class SqlConnection {
public:
    explicit SqlConnection(const std::filesystem::path& path) {
        const auto utf8 = path.u8string();
        if (sqlite3_open(reinterpret_cast<const char*>(utf8.c_str()), &database_) != SQLITE_OK) {
            if (database_) sqlite3_close(database_);
            throw std::runtime_error("Test database could not open");
        }
    }
    ~SqlConnection() { sqlite3_close(database_); }
    void Execute(const char* sql) {
        if (sqlite3_exec(database_, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("Test SQL failed: ") + sqlite3_errmsg(database_) + " [" + sql + "]");
        }
    }
    std::int64_t Count(const char* sql) {
        hub::platform::Statement query(database_, sql);
        Check(query.Step(), "Test scalar query returned no row");
        return query.Int64(0);
    }
    sqlite3* Get() { return database_; }
private:
    sqlite3* database_{};
};

std::string SeedRevision(const std::filesystem::path& bare);

void WriteRef(const std::filesystem::path& bare, const std::string& name, const std::string& oid);

std::string WriteBlob(const std::filesystem::path& bare, const std::string& content);

std::string WriteTree(const std::filesystem::path& bare,
                      const std::map<std::string, std::string>& entries);

std::string WriteCommit(const std::filesystem::path& bare, const std::string& tree,
                        const std::string& parent, const std::string& message,
                        const std::string& date);

void InsertPreparedOperation(SqlConnection& database, const std::string& id,
                             const std::string& repository_id, const std::string& actor_id,
                             const std::string& name, const std::string& from, const std::string& to,
                             std::int64_t created_at);

void TestCrypto();
void TestDatabase();
void TestObservability();
void TestApplication();
void TestAccountManagement();
void TestTeamsAndRoles();
void TestGitHttpStreaming();
void TestRepositoryLifecycle();
void TestRepositoryRefWrites();
void TestRepositoryLifecycleManagement();
void TestGitOperationRecovery();
void TestInterruptedPushRecovery();
void TestRepositoryReadOnlyHistory();
void TestKnowledge();
void TestKnowledgeReindex();
void TestGlobalKnowledgeSearch();
void TestAttachments();
void TestV1Migration();
void TestAgentTokens();
void TestServiceAccountLifecycle();
void TestRunnerManagement();
void TestJobs();
void TestDeployments();
void TestSsh();

}  // namespace hub::tests
