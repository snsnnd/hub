#include "core_test_support.hpp"


namespace hub::tests {

void TestCrypto() {
    const auto hash = hub::platform::HashPassword("a-valid-test-password");
    Check(hash != "a-valid-test-password", "Password was not hashed");
    Check(hub::platform::VerifyPassword("a-valid-test-password", hash), "Password verification failed");
    Check(!hub::platform::VerifyPassword("wrong-password", hash), "Wrong password was accepted");
    Check(!hub::platform::VerifyPassword("a-valid-test-password", "broken"), "Malformed hash was accepted");
    Check(hub::platform::HashPassword("a-valid-test-password") != hash, "Password salt was reused");
    Check(hub::platform::TokenDigest("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 mismatch");
    Check(hub::platform::NewToken().size() == 64, "Invalid token length");
    Check(hub::platform::NewId().size() == 36, "Invalid UUID length");
    Check(hub::platform::FormatTime(0) == "1970-01-01T00:00:00.000Z", "Time encoding mismatch");
}

void TestDatabase() {
    TempDirectory temp;
    hub::platform::Database database(temp.path / "unit.db");
    Check(database.Ping(), "Database ping failed");
    Check(database.Fts5Available(), "FTS5 trigram is unavailable");
    try {
        database.Transaction([&] {
            database.AppendEvent({hub::platform::NewId(), "Test", "aggregate", 1, "actor", 0, "{}"});
            throw std::runtime_error("rollback");
        });
    } catch (const std::runtime_error&) {}
    database.WithConnection([](sqlite3* db) {
        hub::platform::Statement query(db, "SELECT COUNT(*) FROM outbox_events WHERE type LIKE 'Project%'");
        Check(query.Step() && query.Int64(0) == 0, "Transaction failed to roll back");
    });
}

}  // namespace hub::tests
