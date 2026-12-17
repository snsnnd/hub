#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::attachment {

struct UploadSession {
    std::string id;
    std::string repository_id;
    std::string display_name;
    std::string content_type;
    std::int64_t total_size{};
    std::int64_t uploaded_size{};
    std::string creator_kind;
    std::string creator_id;
    std::int64_t created_at{};
    std::int64_t updated_at{};
    std::int64_t expires_at{};
};

class Store {
public:
    explicit Store(platform::Database& database);

    void Insert(const Attachment& attachment);
    // 只返回 state='ready' 的行；已软删除的行对外等同不存在。
    std::optional<Attachment> Find(const std::string& id);
    std::optional<Attachment> FindDeleted(const std::string& id);
    std::vector<Attachment> List(const std::string& repository_id, const std::string& after, int count,
                                 bool deleted = false);
    bool MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version);
    bool Restore(const std::string& id, std::int64_t expected_version);
    bool Purge(const std::string& id);
    std::vector<std::string> KeysForRepository(const std::string& repository_id);
    std::vector<Attachment> ExpiredDeleted(std::int64_t cutoff);
    void Remove(const std::string& id);

    void InsertUpload(const UploadSession& upload);
    std::optional<UploadSession> FindUpload(const std::string& id);
    bool AdvanceUpload(const std::string& id, std::int64_t expected_offset,
                       std::int64_t uploaded_size, std::int64_t updated_at,
                       std::int64_t expires_at);
    void RemoveUpload(const std::string& id);
    std::vector<UploadSession> ListUploads(
        std::int64_t expires_at_most = std::numeric_limits<std::int64_t>::max());

private:
    platform::Database& database_;
};

}
