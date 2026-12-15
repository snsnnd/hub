#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::attachment {

class Store {
public:
    explicit Store(platform::Database& database);

    void Insert(const Attachment& attachment);
    // 只返回 state='ready' 的行；已软删除的行对外等同不存在。
    std::optional<Attachment> Find(const std::string& id);
    std::vector<Attachment> List(const std::string& repository_id, const std::string& after, int count);
    bool MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version);
    std::vector<std::string> KeysForRepository(const std::string& repository_id);
    std::vector<Attachment> ExpiredDeleted(std::int64_t cutoff);
    void Remove(const std::string& id);

private:
    platform::Database& database_;
};

}
