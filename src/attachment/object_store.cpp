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

std::string ObjectStore::Sha256File(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) StorageFailure("无法读取暂存附件文件");
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1) {
        throw ApiError(500, "INTERNAL_ERROR", "无法初始化附件摘要上下文");
    }
    char buffer[64 * 1024];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count > 0 && EVP_DigestUpdate(context.get(), buffer, static_cast<std::size_t>(count)) != 1) {
            throw ApiError(500, "INTERNAL_ERROR", "无法计算附件摘要");
        }
    }
    if (!input.eof()) StorageFailure("无法读取完整的附件暂存文件");
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length{};
    if (EVP_DigestFinal_ex(context.get(), digest, &length) != 1) {
        throw ApiError(500, "INTERNAL_ERROR", "无法完成附件摘要计算");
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

std::filesystem::path ObjectStore::UploadTempPath(const std::string& upload_id) const {
    return root_ / ".tmp" / ("upload-" + upload_id + ".part");
}

void ObjectStore::CreateUploadTemp(const std::string& upload_id) {
    const auto path = UploadTempPath(upload_id);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) StorageFailure("无法创建分片暂存文件");
}

std::int64_t ObjectStore::StagedUploadSize(const std::string& upload_id) const {
    const auto path = UploadTempPath(upload_id);
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) return -1;
    const auto size = std::filesystem::file_size(path, error);
    return error ? -1 : static_cast<std::int64_t>(size);
}

std::int64_t ObjectStore::AppendUploadChunk(const std::string& upload_id, std::int64_t offset,
                                            std::string_view chunk) {
    const auto path = UploadTempPath(upload_id);
    const auto current = StagedUploadSize(upload_id);
    if (current < 0) StorageFailure("分片暂存文件不存在");
    if (offset < 0 || offset != current) {
        throw ApiError(409, "UPLOAD_OFFSET_MISMATCH",
                       "分片偏移量不匹配，当前已接收 " + std::to_string(current) + " 字节");
    }
    std::ofstream output(path, std::ios::binary | std::ios::app);
    if (!output) StorageFailure("无法打开分片暂存文件");
    output.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    output.flush();
    if (!output) StorageFailure("写入分片暂存文件失败");
    return current + static_cast<std::int64_t>(chunk.size());
}

void ObjectStore::TruncateUpload(const std::string& upload_id, std::int64_t size) {
    std::error_code error;
    std::filesystem::resize_file(UploadTempPath(upload_id), static_cast<std::uintmax_t>(size), error);
    if (error) StorageFailure("无法回滚分片暂存文件");
}

void ObjectStore::RemoveUploadTemp(const std::string& upload_id) {
    std::error_code error;
    std::filesystem::remove(UploadTempPath(upload_id), error);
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
    if (!error) std::filesystem::rename(staged, target, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(staged, ignored);
        StorageFailure("无法发布附件对象");
    }
}

void ObjectStore::PublishCopy(const std::filesystem::path& staged, const std::string& key) {
    const auto target = PathFor(key);
    std::error_code error;
    std::filesystem::create_directories(target.parent_path(), error);
    if (!error) {
        std::filesystem::copy_file(staged, target, std::filesystem::copy_options::none, error);
    }
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(target, ignored);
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
