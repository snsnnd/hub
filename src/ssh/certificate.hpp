#pragma once

#include "ssh/public_key.hpp"

#include <openssl/evp.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hub::ssh {

struct CertificateRequest {
    PublicKey subject;
    std::uint64_t serial{};
    std::string key_id;
    std::string principal;
    // Whole Unix seconds, matching the OpenSSH wire format.
    std::int64_t valid_after{};
    std::int64_t valid_before{};
};

// Result of parsing an ssh-ed25519 OpenSSH user certificate. The signature is
// verified against the CA key embedded in the certificate; any malformed or
// unsigned input throws std::runtime_error.
struct ParsedCertificate {
    PublicKey subject;
    PublicKey ca;
    std::uint64_t serial{};
    std::uint32_t type{};
    std::string key_id;
    std::vector<std::string> principals;
    std::int64_t valid_after{};
    std::int64_t valid_before{};
    std::vector<std::string> extensions;
    bool signature_valid{};
};

class CertificateAuthority {
public:
    // Writes a new unencrypted PKCS#8 PEM Ed25519 private key. The file is
    // restricted to owner read/write (0600). Existing files require force.
    static void GenerateKeyFile(const std::filesystem::path& path, bool force = false);

    static CertificateAuthority Load(const std::filesystem::path& path);

    std::string PublicKeyText() const;
    std::string Fingerprint() const;
    std::string PublicKeyBlob() const;
    std::int64_t CreatedAt() const { return created_at_; }

    // Returns the complete OpenSSH user certificate line:
    // "ssh-ed25519-cert-v01@openssh.com <base64>".
    std::string SignUserCertificate(const CertificateRequest& request) const;

private:
    struct PkeyDeleter {
        void operator()(EVP_PKEY* key) const { EVP_PKEY_free(key); }
    };

    CertificateAuthority(std::shared_ptr<EVP_PKEY> key, std::int64_t created_at)
        : key_(std::move(key)), created_at_(created_at) {}

    PublicKey PublicKeyValue() const;

    std::shared_ptr<EVP_PKEY> key_;
    std::int64_t created_at_{};
};

ParsedCertificate ParseAndVerifyCertificate(std::string_view certificate_text);

} // namespace hub::ssh
