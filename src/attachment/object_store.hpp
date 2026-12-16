#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace hub::attachment {

// 本地对象目录实现：data/objects/<k0k1>/<k2k3>/<key>。
// 不暴露供应商 SDK 类型；未来替换外部存储时只替换本类。
class ObjectStore {
public:
    explicit ObjectStore(std::filesystem::path root);

    const std::filesystem::path& Root() const { return root_; }

    static std::string NewKey();
    static bool ValidKey(std::string_view key);
    static std::string Sha256Hex(std::string_view content);
    // 流式按 64 KiB 分块计算文件 SHA-256，避免整文件读入内存。
    static std::string Sha256File(const std::filesystem::path& path);

    std::filesystem::path PathFor(const std::string& key) const;
    // 写入临时文件并返回路径；失败时抛 503。
    std::filesystem::path Stage(std::string_view content);
    // 同卷原子 rename；失败时清理临时文件并抛 503。
    void Publish(const std::filesystem::path& staged, const std::string& key);
    // 复制到正式对象但保留分片暂存文件，便于数据库事务失败后重试。
    void PublishCopy(const std::filesystem::path& staged, const std::string& key);
    // 分片断点续传暂存接口（写入 .tmp/upload-<id>.part）。
    std::filesystem::path UploadTempPath(const std::string& upload_id) const;
    void CreateUploadTemp(const std::string& upload_id);
    std::int64_t StagedUploadSize(const std::string& upload_id) const;
    std::int64_t AppendUploadChunk(const std::string& upload_id, std::int64_t offset, std::string_view chunk);
    void TruncateUpload(const std::string& upload_id, std::int64_t size);
    void RemoveUploadTemp(const std::string& upload_id);
    void Remove(const std::string& key);
    bool Exists(const std::string& key) const;
    // 删除 .tmp 下修改时间早于 cutoff_ms 的临时文件，返回删除数量。
    int CleanupTemporary(std::int64_t cutoff_ms);

private:
    std::filesystem::path root_;
};

}
