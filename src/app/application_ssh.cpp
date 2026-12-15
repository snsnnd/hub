#include "app/application_internal.hpp"

#include "ssh/public_key.hpp"

#include <algorithm>
#include <string_view>

namespace hub {

using namespace app_detail;

namespace {

constexpr std::int64_t kDefaultSshCertificateTtl = 600;
constexpr std::int64_t kMaxSshCertificateTtl = 1800;

std::string ActorKind(const Principal& actor) {
    return actor.human ? "user" : "service_account";
}

std::string ActorId(const Principal& actor) {
    return actor.human ? actor.human->id : actor.agent->service_account_id;
}

void ValidateSshHost(std::string_view host) {
    if (host.empty() || host.size() > 255 || host.find('\0') != std::string_view::npos ||
        host.find('\n') != std::string_view::npos || host.find('\r') != std::string_view::npos) {
        Invalid("SSH host must be 1 to 255 bytes on a single line");
    }
}

void ValidateSshUsername(std::string_view username) {
    if (username.empty() || username.size() > 64 ||
        username.find('\0') != std::string_view::npos ||
        username.find('\n') != std::string_view::npos ||
        username.find('\r') != std::string_view::npos ||
        username.find(',') != std::string_view::npos) {
        Invalid("SSH username must be 1 to 64 bytes and cannot contain commas");
    }
}

void ValidateSshPort(std::int64_t port) {
    if (port < 1 || port > 65535) Invalid("SSH port must be from 1 to 65535");
}

std::int64_t ValidateTtl(const std::optional<std::int64_t>& ttl_seconds) {
    const auto ttl = ttl_seconds.value_or(kDefaultSshCertificateTtl);
    if (ttl < 1 || ttl > kMaxSshCertificateTtl) {
        Invalid("ttl_seconds must be from 1 to 1800");
    }
    return ttl;
}

} // namespace

EnvironmentSshConfig Application::GetEnvironmentSshConfig(const std::string& token,
                                                          const std::string& environment_id) {
    ValidateId(environment_id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        const auto config = impl_->ssh.FindConfig(environment_id);
        if (!config) {
            throw ApiError(404, "SSH_CONFIG_NOT_FOUND", "SSH is not configured for this environment");
        }
        return *config;
    });
}

EnvironmentSshConfig Application::CreateEnvironmentSshConfig(
    const std::string& token, const std::string& environment_id, const std::string& host,
    std::int64_t port, const std::string& username, bool enabled) {
    ValidateId(environment_id);
    ValidateSshHost(host);
    ValidateSshPort(port);
    ValidateSshUsername(username);
    EnvironmentSshConfig config;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireHumanProjectManage(actor, environment->project_id);
        if (impl_->ssh.FindConfig(environment_id)) {
            throw ApiError(409, "ALREADY_EXISTS", "SSH is already configured for this environment");
        }
        const auto now = platform::NowMs();
        config.environment_id = environment_id;
        config.enabled = enabled;
        config.host = host;
        config.port = port;
        config.username = username;
        config.version = 1;
        config.updated_by_kind = ActorKind(actor);
        config.updated_by_id = ActorId(actor);
        config.created_at = now;
        config.updated_at = now;
        impl_->ssh.InsertConfig(config);
        impl_->database.AppendEvent({platform::NewId(), "SshConfigCreated", environment_id, 1,
                                     actor.ActorId(), now, "{}"});
    });
    return config;
}

EnvironmentSshConfig Application::UpdateEnvironmentSshConfig(
    const std::string& token, const std::string& environment_id,
    std::int64_t expected_version, const std::optional<std::string>& host,
    const std::optional<std::int64_t>& port, const std::optional<std::string>& username,
    const std::optional<bool>& enabled) {
    ValidateId(environment_id);
    ValidateVersion(expected_version);
    if (!host && !port && !username && !enabled) {
        Invalid("Provide at least one SSH configuration field");
    }
    if (host) ValidateSshHost(*host);
    if (port) ValidateSshPort(*port);
    if (username) ValidateSshUsername(*username);
    EnvironmentSshConfig updated;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireHumanProjectManage(actor, environment->project_id);
        const auto current = impl_->ssh.FindConfig(environment_id);
        if (!current) {
            throw ApiError(404, "SSH_CONFIG_NOT_FOUND", "SSH is not configured for this environment");
        }
        MatchVersion(current->version, expected_version);
        updated = *current;
        if (host) updated.host = *host;
        if (port) updated.port = *port;
        if (username) updated.username = *username;
        if (enabled) updated.enabled = *enabled;
        ++updated.version;
        const auto now = platform::NowMs();
        updated.updated_by_kind = ActorKind(actor);
        updated.updated_by_id = ActorId(actor);
        updated.updated_at = now;
        if (!impl_->ssh.UpdateConfig(updated, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "SshConfigUpdated", environment_id,
                                     updated.version, actor.ActorId(), now, "{}"});
    });
    return updated;
}

void Application::DeleteEnvironmentSshConfig(const std::string& token,
                                             const std::string& environment_id,
                                             std::int64_t expected_version) {
    ValidateId(environment_id);
    ValidateVersion(expected_version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireHumanProjectManage(actor, environment->project_id);
        const auto current = impl_->ssh.FindConfig(environment_id);
        if (!current) {
            throw ApiError(404, "SSH_CONFIG_NOT_FOUND", "SSH is not configured for this environment");
        }
        MatchVersion(current->version, expected_version);
        if (!impl_->ssh.DeleteConfig(environment_id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "SshConfigDeleted", environment_id,
                                     expected_version + 1, actor.ActorId(), platform::NowMs(),
                                     "{}"});
    });
}

IssuedSshCertificate Application::IssueEnvironmentSshCertificate(
    const std::string& token, const std::string& environment_id,
    const std::string& public_key, const std::optional<std::int64_t>& ttl_seconds) {
    ValidateId(environment_id);
    const auto ttl = ValidateTtl(ttl_seconds);
    const auto subject = ssh::ParseOpenSshPublicKey(public_key);
    IssuedSshCertificate issued;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        const auto config = impl_->ssh.FindConfig(environment_id);
        if (!config) {
            throw ApiError(409, "SSH_NOT_CONFIGURED", "SSH is not configured for this environment");
        }
        if (!config->enabled) {
            throw ApiError(409, "SSH_CONFIG_DISABLED", "SSH is disabled for this environment");
        }
        if (!impl_->ssh_ca) {
            throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA is not configured");
        }

        const auto now_ms = platform::NowMs();
        const auto valid_after = now_ms / 1000;
        const auto valid_before = valid_after + ttl;
        const auto certificate_id = platform::NewId();
        const auto actor_kind = ActorKind(actor);
        const auto actor_id = ActorId(actor);

        SshCertificate record;
        record.serial = impl_->ssh.NextSerial();
        record.id = certificate_id;
        record.environment_id = environment_id;
        record.key_id = "hub:" + environment->slug + ":" + actor_kind + ":" + actor_id + ":" +
                        certificate_id;
        record.principal = config->username;
        record.public_key_fingerprint = subject.fingerprint;
        record.valid_after = valid_after;
        record.valid_before = valid_before;
        record.issued_by_kind = actor_kind;
        record.issued_by_id = actor_id;
        record.created_at = now_ms;

        ssh::CertificateRequest request;
        request.subject = subject;
        request.serial = static_cast<std::uint64_t>(record.serial);
        request.key_id = record.key_id;
        request.principal = record.principal;
        request.valid_after = record.valid_after;
        request.valid_before = record.valid_before;

        issued.record = record;
        issued.certificate = impl_->ssh_ca->SignUserCertificate(request);
        issued.ca_public_key = impl_->ssh_ca->PublicKeyText();
        issued.host = config->host;
        issued.port = config->port;
        issued.username = config->username;
        issued.ttl_seconds = ttl;

        impl_->ssh.InsertCertificate(record);
        impl_->database.AppendEvent({platform::NewId(), "SshCertificateIssued", certificate_id,
                                     1, actor.ActorId(), now_ms, "{}"});
    });
    return issued;
}

Page<SshCertificate> Application::ListEnvironmentSshCertificates(
    const std::string& token, const std::string& environment_id, int limit,
    const std::optional<std::string>& cursor) {
    ValidateId(environment_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        return MakePage(impl_->ssh.ListCertificates(environment_id, after, limit + 1), limit);
    });
}

SshCaInfo Application::GetSshCa(const std::string& token) {
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->AuthenticatePrincipal(token);
        if (!impl_->ssh_ca) {
            throw ApiError(503, "SSH_CA_UNAVAILABLE", "SSH CA is not configured");
        }
        SshCaInfo info;
        info.public_key = impl_->ssh_ca->PublicKeyText();
        info.fingerprint = impl_->ssh_ca->Fingerprint();
        info.created_at = impl_->ssh_ca->CreatedAt();
        return info;
    });
}

} // namespace hub
