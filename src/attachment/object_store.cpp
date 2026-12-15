#include "attachment/object_store.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <system_error>
#include <utility>

namespace hub::attachment {
namespace {

[[noreturn]] void StorageFailure(const std::string& message) {
    throw ApiError(503, "STORAGE_UNAVAILABLE", message);
}

std::int64_t ModifiedMs(const std::filesystem::path& path) {
    std::error_code error;
    const auto stamp = std::filesystem::last_write_time(path, error);
    if (error) return 0;
    const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        stamp - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
    return std::chrono::duration_cast<std::chrono::milliseconds>(system.time_since_epoch()).count();
}

}

ObjectStore::ObjectStore(std::filesystem::path root) : root_(std::move(root)) {
    std::error_code error;
    std::filesystem::create_directories(root_ / ".tmp", error);
    if (error) StorageFailure("无法创建对象目录");
}

std::string ObjectStore::NewKey() {
    auto id = platform::NewId();
    id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
    std::transform(id.begin(), id.end(), id.begin(),
                   [](unsigned char byte) { return static_cast<char>(std::tolower(byte)); });
    return id;
}

bool ObjectStore::ValidKey(std::string_view key) {
    if (key.size() != 32) return false;
    return std::all_of(key.begin(), key.end(), [](char byte) {
        return (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'f');
    });
}

std::string ObjectStore::Sha256Hex(std::string_view content) {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1 ||
        EVP_DigestUpdate(context.get(), content.data(), content.size()) != 1) {
        throw ApiError(500, "INTERNAL_ERROR", "无法计算附件摘要");
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length{};
    if (EVP_DigestFinal_ex(context.get(), digest, &length) != 1) {
        throw ApiError(500, "INTERNAL_ERROR", "无法计算附件摘要");
    }
    static const char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(static_cast<std::size_t>(length) * 2);
    for (unsigned int index = 0; index < length; ++index) {
        result.push_back(hex[digest[index] >> 4]);
        result.push_back(hex[digest[index] & 0x0f]);
    }
    return result;
}

std::filesystem::path ObjectStore::PathFor(const std::string& key) const {
    if (!ValidKey(key)) {
        throw ApiError(500, "INTERNAL_ERROR", "对象 key 非法");
    }
    return root_ / key.substr(0, 2) / key.substr(2, 2) / key;
}

std::filesystem::path ObjectStore::Stage(std::string_view content) {
    const auto staged = root_ / ".tmp" / (platform::NewId() + ".part");
    std::ofstream output(staged, std::ios::binary | std::ios::trunc);
    if (!output) StorageFailure("无法写入附件临时文件");
    output.write(content.data(), static_cast<std::streamsize>(content.size()));
    output.flush();
    output.close();
    if (!output) {
        std::error_code error;
        std::filesystem::remove(staged, error);
        StorageFailure("无法写入附件临时文件");
    }
    return staged;
}

void ObjectStore::Publish(const std::filesystem::path& staged, const std::string& key) {
    const auto target = PathFor(key);
    std::error_code error;
    std::filesystem::create_directories(target.parent_path(), error);
    if (!error) {
        std::filesystem::rename(staged, target, error);
    }
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(staged, ignored);
        StorageFailure("无法发布附件对象");
    }
}

void ObjectStore::Remove(const std::string& key) {
    if (!ValidKey(key)) return;
    std::error_code error;
    std::filesystem::remove(PathFor(key), error);
}

bool ObjectStore::Exists(const std::string& key) const {
    if (!ValidKey(key)) return false;
    std::error_code error;
    return std::filesystem::is_regular_file(PathFor(key), error);
}

int ObjectStore::CleanupTemporary(std::int64_t cutoff_ms) {
    const auto directory = root_ / ".tmp";
    std::error_code error;
    if (!std::filesystem::is_directory(directory, error)) return 0;
    int removed = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        if (error) break;
        if (!entry.is_regular_file(error)) continue;
        if (ModifiedMs(entry.path()) >= cutoff_ms) continue;
        std::error_code ignored;
        if (std::filesystem::remove(entry.path(), ignored)) ++removed;
    }
    return removed;
}

}
