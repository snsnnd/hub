#include "ssh/store.hpp"

#include <sqlite3.h>

namespace hub::ssh {
namespace {

constexpr const char* kConfigColumns =
    "environment_id,enabled,host,port,username,version,updated_by_kind,updated_by_id,"
    "created_at,updated_at";
constexpr const char* kCertificateColumns =
    "serial,id,environment_id,key_id,principal,public_key_fingerprint,valid_after,"
    "valid_before,issued_by_kind,issued_by_id,created_at";

EnvironmentSshConfig ReadConfig(platform::Statement& query) {
    EnvironmentSshConfig config;
    config.environment_id = query.Text(0);
    config.enabled = query.Int64(1) != 0;
    config.host = query.Text(2);
    config.port = query.Int64(3);
    config.username = query.Text(4);
    config.version = query.Int64(5);
    config.updated_by_kind = query.Text(6);
    config.updated_by_id = query.Text(7);
    config.created_at = query.Int64(8);
    config.updated_at = query.Int64(9);
    return config;
}

SshCertificate ReadCertificate(platform::Statement& query) {
    SshCertificate certificate;
    certificate.serial = query.Int64(0);
    certificate.id = query.Text(1);
    certificate.environment_id = query.Text(2);
    certificate.key_id = query.Text(3);
    certificate.principal = query.Text(4);
    certificate.public_key_fingerprint = query.Text(5);
    certificate.valid_after = query.Int64(6);
    certificate.valid_before = query.Int64(7);
    certificate.issued_by_kind = query.Text(8);
    certificate.issued_by_id = query.Text(9);
    certificate.created_at = query.Int64(10);
    return certificate;
}

} // namespace

void Store::InsertConfig(const EnvironmentSshConfig& config) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement insert(db,
            "INSERT INTO platform_environment_ssh_configs("
            "environment_id,enabled,host,port,username,version,updated_by_kind,updated_by_id,"
            "created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,?)");
        insert.Bind(1, config.environment_id);
        insert.Bind(2, static_cast<std::int64_t>(config.enabled ? 1 : 0));
        insert.Bind(3, config.host);
        insert.Bind(4, config.port);
        insert.Bind(5, config.username);
        insert.Bind(6, config.version);
        insert.Bind(7, config.updated_by_kind);
        insert.Bind(8, config.updated_by_id);
        insert.Bind(9, config.created_at);
        insert.Bind(10, config.updated_at);
        insert.Step();
    });
}

std::optional<EnvironmentSshConfig> Store::FindConfig(const std::string& environment_id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<EnvironmentSshConfig> {
        platform::Statement query(db, std::string("SELECT ") + kConfigColumns +
            " FROM platform_environment_ssh_configs WHERE environment_id=?");
        query.Bind(1, environment_id);
        if (!query.Step()) return std::nullopt;
        return ReadConfig(query);
    });
}

bool Store::UpdateConfig(const EnvironmentSshConfig& config, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement update(db,
            "UPDATE platform_environment_ssh_configs SET enabled=?,host=?,port=?,username=?,"
            "version=?,updated_by_kind=?,updated_by_id=?,updated_at=? "
            "WHERE environment_id=? AND version=?");
        update.Bind(1, static_cast<std::int64_t>(config.enabled ? 1 : 0));
        update.Bind(2, config.host);
        update.Bind(3, config.port);
        update.Bind(4, config.username);
        update.Bind(5, config.version);
        update.Bind(6, config.updated_by_kind);
        update.Bind(7, config.updated_by_id);
        update.Bind(8, config.updated_at);
        update.Bind(9, config.environment_id);
        update.Bind(10, expected_version);
        update.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::DeleteConfig(const std::string& environment_id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement remove(db,
            "DELETE FROM platform_environment_ssh_configs WHERE environment_id=? AND version=?");
        remove.Bind(1, environment_id);
        remove.Bind(2, expected_version);
        remove.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::InsertCertificate(const SshCertificate& certificate) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement insert(db,
            "INSERT INTO platform_ssh_certificates("
            "serial,id,environment_id,key_id,principal,public_key_fingerprint,valid_after,"
            "valid_before,issued_by_kind,issued_by_id,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)");
        insert.Bind(1, certificate.serial);
        insert.Bind(2, certificate.id);
        insert.Bind(3, certificate.environment_id);
        insert.Bind(4, certificate.key_id);
        insert.Bind(5, certificate.principal);
        insert.Bind(6, certificate.public_key_fingerprint);
        insert.Bind(7, certificate.valid_after);
        insert.Bind(8, certificate.valid_before);
        insert.Bind(9, certificate.issued_by_kind);
        insert.Bind(10, certificate.issued_by_id);
        insert.Bind(11, certificate.created_at);
        insert.Step();
    });
}

std::vector<SshCertificate> Store::ListCertificates(const std::string& environment_id,
                                                    const std::string& after_id, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kCertificateColumns +
            " FROM platform_ssh_certificates WHERE environment_id=? AND id>? "
            "ORDER BY id LIMIT ?");
        query.Bind(1, environment_id);
        query.Bind(2, after_id);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<SshCertificate> certificates;
        while (query.Step()) certificates.push_back(ReadCertificate(query));
        return certificates;
    });
}

std::int64_t Store::NextSerial() {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT COALESCE(MAX(serial),0)+1 FROM platform_ssh_certificates");
        if (!query.Step()) return std::int64_t{1};
        return query.Int64(0);
    });
}

} // namespace hub::ssh
