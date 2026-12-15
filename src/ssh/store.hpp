#pragma once

#include "contracts/models.hpp"
#include "platform/database.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::ssh {

// Persistence for per-environment SSH configuration and certificate metadata.
// Certificate blobs are never stored; only metadata and fingerprints remain.
class Store {
public:
    explicit Store(platform::Database& database) : database_(database) {}

    void InsertConfig(const EnvironmentSshConfig& config);
    std::optional<EnvironmentSshConfig> FindConfig(const std::string& environment_id);
    bool UpdateConfig(const EnvironmentSshConfig& config, std::int64_t expected_version);
    bool DeleteConfig(const std::string& environment_id, std::int64_t expected_version);

    void InsertCertificate(const SshCertificate& certificate);
    std::vector<SshCertificate> ListCertificates(const std::string& environment_id,
                                                 const std::string& after_id, int count);

    // Must be called inside the caller's transaction: the serial is derived
    // from the current maximum and inserted before that transaction commits.
    std::int64_t NextSerial();

private:
    platform::Database& database_;
};

} // namespace hub::ssh
