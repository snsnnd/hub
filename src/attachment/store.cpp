#include "attachment/store.hpp"

#include "platform/database.hpp"

namespace hub::attachment {

namespace {

Attachment ReadAttachment(platform::Statement& query) {
    Attachment attachment;
    attachment.id = query.Text(0);
    attachment.repository_id = query.Text(1);
    attachment.kind = query.Text(2);
    attachment.display_name = query.Text(3);
    attachment.object_key = query.Text(4);
    attachment.content_type = query.Text(5);
    attachment.size = query.Int64(6);
    attachment.sha256 = query.Text(7);
    attachment.state = query.Text(8);
    attachment.creator_id = query.Text(9);
    attachment.created_at = query.Int64(10);
    attachment.deleted_at = query.Int64(11);
    attachment.version = query.Int64(12);
    attachment.creator_kind = query.Text(13);
    return attachment;
}

constexpr const char* kColumns =
    "id,repository_id,kind,display_name,object_key,content_type,size,sha256,state,"
    "COALESCE(creator_id,creator_service_account_id),created_at,deleted_at,version,"
    "CASE WHEN creator_id IS NOT NULL THEN 'user' ELSE 'service_account' END";

}

Store::Store(platform::Database& database) : database_(database) {}

void Store::Insert(const Attachment& attachment) {
    database_.WithConnection([&](sqlite3* database) {
        const bool human = attachment.creator_kind == "user";
        const std::string sql =
            std::string("INSERT INTO file_attachments(id,repository_id,kind,display_name,object_key,content_type,") +
            "size,sha256,state,creator_id,created_at,deleted_at,version,creator_service_account_id) " +
            (human ? "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,NULL)"
                   : "VALUES(?,?,?,?,?,?,?,?,?,NULL,?,?,?,?)");
        platform::Statement insert(database, sql);
        insert.Bind(1, attachment.id);
        insert.Bind(2, attachment.repository_id);
        insert.Bind(3, attachment.kind);
        insert.Bind(4, attachment.display_name);
        insert.Bind(5, attachment.object_key);
        insert.Bind(6, attachment.content_type);
        insert.Bind(7, attachment.size);
        insert.Bind(8, attachment.sha256);
        insert.Bind(9, attachment.state);
        int index = 10;
        if (human) insert.Bind(index++, attachment.creator_id);
        insert.Bind(index++, attachment.created_at);
        insert.Bind(index++, attachment.deleted_at);
        insert.Bind(index++, attachment.version);
        if (!human) insert.Bind(index, attachment.creator_id);
        insert.Step();
    });
}

std::optional<Attachment> Store::Find(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<Attachment> {
        const std::string sql = std::string("SELECT ") + kColumns +
            " FROM file_attachments WHERE id=? AND state='ready'";
        platform::Statement query(database, sql);
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadAttachment(query);
    });
}

std::vector<Attachment> Store::List(const std::string& repository_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* database) {
        const std::string sql = std::string("SELECT ") + kColumns +
            " FROM file_attachments WHERE repository_id=? AND state='ready' AND id>? ORDER BY id LIMIT ?";
        platform::Statement query(database, sql);
        query.Bind(1, repository_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Attachment> result;
        while (query.Step()) result.push_back(ReadAttachment(query));
        return result;
    });
}

bool Store::MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE file_attachments SET state='deleted',deleted_at=?,version=version+1 "
            "WHERE id=? AND state='ready' AND version=?");
        update.Bind(1, deleted_at);
        update.Bind(2, id);
        update.Bind(3, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

std::vector<std::string> Store::KeysForRepository(const std::string& repository_id) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT object_key FROM file_attachments WHERE repository_id=?");
        query.Bind(1, repository_id);
        std::vector<std::string> keys;
        while (query.Step()) keys.push_back(query.Text(0));
        return keys;
    });
}

std::vector<Attachment> Store::ExpiredDeleted(std::int64_t cutoff) {
    return database_.WithConnection([&](sqlite3* database) {
        const std::string sql = std::string("SELECT ") + kColumns +
            " FROM file_attachments WHERE state='deleted' AND deleted_at>0 AND deleted_at<=? "
            "ORDER BY deleted_at";
        platform::Statement query(database, sql);
        query.Bind(1, cutoff);
        std::vector<Attachment> attachments;
        while (query.Step()) attachments.push_back(ReadAttachment(query));
        return attachments;
    });
}

void Store::Remove(const std::string& id) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement remove(database, "DELETE FROM file_attachments WHERE id=?");
        remove.Bind(1, id);
        remove.Step();
    });
}

}
