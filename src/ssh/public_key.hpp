#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hub::ssh {

// A parsed Ed25519 OpenSSH public key. `blob` is the canonical SSH wire
// encoding (string "ssh-ed25519" + string key); `fingerprint` is the usual
// "SHA256:<base64 without padding>" form over that blob.
struct PublicKey {
    std::vector<std::uint8_t> key;
    std::string blob;
    std::string fingerprint;
};

PublicKey MakeEd25519PublicKey(const std::vector<std::uint8_t>& key);

std::string FingerprintOfBlob(std::string_view blob);

// Parses a single "ssh-ed25519 BASE64 [comment]" line. Only Ed25519 is
// accepted. Throws ApiError(400, SSH_PUBLIC_KEY_INVALID) for anything else,
// including embedded newlines/NUL bytes and inputs larger than 8192 bytes.
PublicKey ParseOpenSshPublicKey(std::string_view text);

std::string OpenSshPublicKeyText(const PublicKey& key);

} // namespace hub::ssh
