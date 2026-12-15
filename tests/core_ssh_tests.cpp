#include "core_test_support.hpp"
#include "ssh/certificate.hpp"
#include "ssh/public_key.hpp"

#include <filesystem>
#include <string>

namespace hub::tests {
namespace {

std::string PublicKeyLine(const ssh::CertificateAuthority& authority) {
    return authority.PublicKeyText();
}

} // namespace

void TestSsh() {
    TempDirectory temp;
    const auto ca_path = temp.path / "ca" / "ssh-ca.pem";
    ssh::CertificateAuthority::GenerateKeyFile(ca_path);
    Check(std::filesystem::is_regular_file(ca_path), "SSH CA key was not written");
#ifndef _WIN32
    const auto permissions = std::filesystem::status(ca_path).permissions();
    // DrvFs (/mnt/*) may report 0777 while ignoring chmod; only assert the
    // restriction when the filesystem enforces Unix modes.
    if (permissions != (std::filesystem::perms::owner_all |
                        std::filesystem::perms::group_all |
                        std::filesystem::perms::others_all)) {
        Check((permissions & (std::filesystem::perms::group_all |
                              std::filesystem::perms::others_all)) ==
                  std::filesystem::perms::none,
              "SSH CA key is not restricted to owner read/write");
    }
#endif
    ExpectError(409, "ALREADY_EXISTS",
                [&] { ssh::CertificateAuthority::GenerateKeyFile(ca_path); });
    ssh::CertificateAuthority::GenerateKeyFile(ca_path, true);

    const auto ca = ssh::CertificateAuthority::Load(ca_path);
    Check(ca.PublicKeyText().starts_with("ssh-ed25519 "), "CA public key text is invalid");
    Check(ca.Fingerprint().starts_with("SHA256:"), "CA fingerprint is invalid");
    const auto ca_public = ssh::ParseOpenSshPublicKey(ca.PublicKeyText());
    Check(ca_public.fingerprint == ca.Fingerprint(), "CA fingerprint does not match its key");
    Check(ca.CreatedAt() > 0, "CA creation time was not derived from the key file");

    const auto subject_path = temp.path / "subject.pem";
    ssh::CertificateAuthority::GenerateKeyFile(subject_path);
    const auto subject_authority = ssh::CertificateAuthority::Load(subject_path);
    const auto subject = ssh::ParseOpenSshPublicKey(subject_authority.PublicKeyText());

    ExpectError(400, "SSH_PUBLIC_KEY_INVALID",
                [&] { ssh::ParseOpenSshPublicKey("ssh-rsa AAAAB3NzaC1yc2E="); });
    ExpectError(400, "SSH_PUBLIC_KEY_INVALID",
                [&] { ssh::ParseOpenSshPublicKey(ca.PublicKeyText() + "\n"); });
    ExpectError(400, "SSH_PUBLIC_KEY_INVALID", [&] {
        auto text = ca.PublicKeyText();
        text.push_back('\0');
        ssh::ParseOpenSshPublicKey(text);
    });
    ExpectError(400, "SSH_PUBLIC_KEY_INVALID", [&] {
        ssh::ParseOpenSshPublicKey(std::string(8193, 'a'));
    });
    ExpectError(400, "SSH_PUBLIC_KEY_INVALID",
                [&] { ssh::ParseOpenSshPublicKey("ssh-ed25519 !!!not-base64!!!"); });

    ssh::CertificateRequest request;
    request.subject = subject;
    request.serial = 7;
    request.key_id = "hub:prod:user:11111111-1111-4111-8111-111111111111:"
                     "22222222-2222-4222-8222-222222222222";
    request.principal = "deploy";
    request.valid_after = 1000;
    request.valid_before = 1600;
    const auto certificate = ca.SignUserCertificate(request);
    Check(certificate.starts_with("ssh-ed25519-cert-v01@openssh.com "),
          "Certificate type is invalid");
    const auto parsed = ssh::ParseAndVerifyCertificate(certificate);
    Check(parsed.serial == 7, "Certificate serial is invalid");
    Check(parsed.type == 1, "Certificate is not a user certificate");
    Check(parsed.key_id == request.key_id, "Certificate key id is invalid");
    Check(parsed.principals.size() == 1 && parsed.principals.front() == "deploy",
          "Certificate principal is invalid");
    Check(parsed.valid_after == 1000 && parsed.valid_before == 1600,
          "Certificate validity window is invalid");
    Check(parsed.extensions.size() == 1 && parsed.extensions.front() == "permit-pty",
          "Certificate must only include permit-pty");
    Check(parsed.subject.key == subject.key, "Certificate subject key does not match");
    Check(parsed.ca.fingerprint == ca.Fingerprint(), "Certificate CA key does not match");
    Check(parsed.signature_valid, "Certificate signature was not verified");

    auto tampered = certificate;
    tampered[tampered.size() - 2] = tampered[tampered.size() - 2] == 'A' ? 'B' : 'A';
    bool tamper_rejected{};
    try {
        ssh::ParseAndVerifyCertificate(tampered);
    } catch (const std::exception&) {
        tamper_rejected = true;
    }
    Check(tamper_rejected, "Tampered certificate signature was accepted");

    const std::string password = "Local-test-password-2026";
    hub::Application app(temp.path, {}, {}, ca_path);
    const auto admin = app.InitializeAdmin("admin", password);
    const auto token = app.Login("admin", password).access_token;
    const auto project = app.CreateProject(token, "ssh-project", "SSH project", "");
    const auto environment =
        app.CreateEnvironment(token, project.id, "prod", "Production", "", "", "{}");

    ExpectError(404, "SSH_CONFIG_NOT_FOUND", [&] {
        app.GetEnvironmentSshConfig(token, environment.id);
    });
    ExpectError(409, "SSH_NOT_CONFIGURED", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id,
                                           subject_authority.PublicKeyText(), std::nullopt);
    });

    auto config = app.CreateEnvironmentSshConfig(token, environment.id, "10.0.0.10", 2222,
                                                 "deploy", true);
    Check(config.version == 1 && config.enabled && config.host == "10.0.0.10" &&
              config.port == 2222 && config.username == "deploy",
          "SSH configuration was not created");
    Check(config.updated_by_kind == "user" && config.updated_by_id == admin.id,
          "SSH configuration actor is invalid");
    ExpectError(409, "ALREADY_EXISTS", [&] {
        app.CreateEnvironmentSshConfig(token, environment.id, "10.0.0.11", 22, "other", true);
    });

    const auto issued = app.IssueEnvironmentSshCertificate(
        token, environment.id, subject_authority.PublicKeyText(), std::nullopt);
    Check(issued.ttl_seconds == 600, "Default certificate TTL must be 600 seconds");
    Check(issued.record.valid_before - issued.record.valid_after == 600,
          "Certificate validity does not match the TTL");
    Check(issued.host == "10.0.0.10" && issued.port == 2222 && issued.username == "deploy",
          "Issued certificate connection details are invalid");
    Check(issued.ca_public_key == ca.PublicKeyText(), "Issued CA public key is invalid");
    Check(issued.record.key_id.starts_with("hub:prod:user:" + admin.id + ":"),
          "Issued certificate key id is invalid");
    Check(issued.record.principal == "deploy", "Issued certificate principal is invalid");
    Check(issued.record.public_key_fingerprint == subject.fingerprint,
          "Issued certificate fingerprint is invalid");
    const auto issued_parsed = ssh::ParseAndVerifyCertificate(issued.certificate);
    Check(issued_parsed.serial ==
              static_cast<std::uint64_t>(issued.record.serial) &&
              issued_parsed.principals.front() == "deploy" &&
              issued_parsed.extensions.front() == "permit-pty",
          "Issued certificate does not match its recorded metadata");

    const auto short_ttl = app.IssueEnvironmentSshCertificate(
        token, environment.id, subject_authority.PublicKeyText(), std::int64_t{1});
    const auto long_ttl = app.IssueEnvironmentSshCertificate(
        token, environment.id, subject_authority.PublicKeyText(), std::int64_t{1800});
    Check(short_ttl.record.valid_before - short_ttl.record.valid_after == 1 &&
              long_ttl.record.valid_before - long_ttl.record.valid_after == 1800,
          "Certificate TTL boundary values were not honored");
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id,
                                           subject_authority.PublicKeyText(), std::int64_t{0});
    });
    ExpectError(400, "INVALID_ARGUMENT", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id,
                                           subject_authority.PublicKeyText(), std::int64_t{1801});
    });
    ExpectError(400, "SSH_PUBLIC_KEY_INVALID", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id, "ssh-rsa AAAA", std::nullopt);
    });

    const auto page = app.ListEnvironmentSshCertificates(token, environment.id, 200, std::nullopt);
    Check(page.items.size() == 3, "Certificate listing did not return issued metadata");
    const auto first_page =
        app.ListEnvironmentSshCertificates(token, environment.id, 1, std::nullopt);
    Check(first_page.items.size() == 1 && first_page.next_cursor.has_value(),
          "Certificate pagination is invalid");
    const auto second_page = app.ListEnvironmentSshCertificates(
        token, environment.id, 1, first_page.next_cursor);
    Check(second_page.items.size() == 1 &&
              second_page.items.front().id != first_page.items.front().id,
          "Certificate cursor did not advance");

    hub::AuditQuery audit_query;
    audit_query.limit = 200;
    audit_query.action = "SshCertificateIssued";
    const auto audit = app.ListAudit(token, audit_query);
    Check(!audit.items.empty(), "SSH certificate issuance was not audited");

    const auto updated = app.UpdateEnvironmentSshConfig(
        token, environment.id, config.version, std::string("10.0.0.20"), std::nullopt,
        std::nullopt, std::nullopt);
    Check(updated.version == 2 && updated.host == "10.0.0.20" &&
              updated.created_at == config.created_at,
          "SSH configuration update is invalid");
    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.UpdateEnvironmentSshConfig(token, environment.id, config.version,
                                       std::string("10.0.0.30"), std::nullopt, std::nullopt,
                                       std::nullopt);
    });
    const auto disabled = app.UpdateEnvironmentSshConfig(
        token, environment.id, updated.version, std::nullopt, std::nullopt, std::nullopt, false);
    Check(!disabled.enabled && disabled.version == 3, "SSH configuration was not disabled");
    ExpectError(409, "SSH_CONFIG_DISABLED", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id,
                                           subject_authority.PublicKeyText(), std::nullopt);
    });
    const auto enabled = app.UpdateEnvironmentSshConfig(
        token, environment.id, disabled.version, std::nullopt, std::nullopt, std::nullopt, true);
    Check(enabled.enabled && enabled.version == 4, "SSH configuration was not re-enabled");

    // Agents may read configuration and issue certificates with project.read,
    // but configuration writes stay human-only project.manage operations.
    const auto account = app.CreateServiceAccount(token, "ssh-agent", "");
    app.CreateGrant(token, project.id, "service_account", account.id, "viewer");
    const auto agent = app.CreateAgentToken(
        token, account.id, "ssh-reader", {"project.read"}, {project.id}, {},
        hub::platform::NowMs() + 24 * 60 * 60 * 1000);
    const auto agent_config = app.GetEnvironmentSshConfig(agent.access_token, environment.id);
    Check(agent_config.host == "10.0.0.20", "Agent cannot read SSH configuration");
    const auto agent_issued = app.IssueEnvironmentSshCertificate(
        agent.access_token, environment.id, subject_authority.PublicKeyText(), std::nullopt);
    Check(agent_issued.record.issued_by_kind == "service_account" &&
              agent_issued.record.key_id.find(":service_account:" + account.id + ":") !=
                  std::string::npos,
          "Agent certificate issuance metadata is invalid");
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.CreateEnvironmentSshConfig(agent.access_token, environment.id, "10.0.0.40", 22,
                                       "agent", true);
    });
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.UpdateEnvironmentSshConfig(agent.access_token, environment.id, enabled.version,
                                       std::string("10.0.0.41"), std::nullopt, std::nullopt,
                                       std::nullopt);
    });
    ExpectError(403, "PERMISSION_DENIED", [&] {
        app.DeleteEnvironmentSshConfig(agent.access_token, environment.id, enabled.version);
    });

    app.CreateUser(token, "bobby", password);
    const auto bobby = app.Login("bobby", password).access_token;
    ExpectError(404, "NOT_FOUND",
                [&] { app.GetEnvironmentSshConfig(bobby, environment.id); });
    ExpectError(404, "NOT_FOUND", [&] {
        app.IssueEnvironmentSshCertificate(bobby, environment.id,
                                           subject_authority.PublicKeyText(), std::nullopt);
    });

    const auto ca_info = app.GetSshCa(token);
    Check(ca_info.public_key == ca.PublicKeyText() &&
              ca_info.fingerprint == ca.Fingerprint() && ca_info.created_at > 0,
          "SSH CA metadata is invalid");
    Check(app.GetSshCa(agent.access_token).fingerprint == ca.Fingerprint(),
          "Agents cannot read SSH CA metadata");

    ExpectError(409, "VERSION_CONFLICT", [&] {
        app.DeleteEnvironmentSshConfig(token, environment.id, enabled.version - 1);
    });
    app.DeleteEnvironmentSshConfig(token, environment.id, enabled.version);
    ExpectError(404, "SSH_CONFIG_NOT_FOUND", [&] {
        app.GetEnvironmentSshConfig(token, environment.id);
    });
    ExpectError(409, "SSH_NOT_CONFIGURED", [&] {
        app.IssueEnvironmentSshCertificate(token, environment.id,
                                           subject_authority.PublicKeyText(), std::nullopt);
    });

    // A server started without --ssh-ca-key stays healthy but refuses CA
    // metadata and certificate issuance with SSH_CA_UNAVAILABLE.
    TempDirectory no_ca_temp;
    hub::Application no_ca(no_ca_temp.path);
    no_ca.InitializeAdmin("admin", password);
    const auto no_ca_token = no_ca.Login("admin", password).access_token;
    ExpectError(503, "SSH_CA_UNAVAILABLE", [&] { no_ca.GetSshCa(no_ca_token); });
    const auto no_ca_project = no_ca.CreateProject(no_ca_token, "no-ca", "No CA", "");
    const auto no_ca_environment = no_ca.CreateEnvironment(
        no_ca_token, no_ca_project.id, "prod", "Production", "", "", "{}");
    no_ca.CreateEnvironmentSshConfig(no_ca_token, no_ca_environment.id, "10.0.0.50", 22,
                                     "deploy", true);
    ExpectError(503, "SSH_CA_UNAVAILABLE", [&] {
        no_ca.IssueEnvironmentSshCertificate(no_ca_token, no_ca_environment.id,
                                             subject_authority.PublicKeyText(), std::nullopt);
    });
}

} // namespace hub::tests
