#include "attachment/store.hpp"

#include "platform/database.hpp"
#include "contracts/error.hpp"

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

std::optional<Attachment> Store::FindDeleted(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<Attachment> {
        const std::string sql = std::string("SELECT ") + kColumns +
            " FROM file_attachments WHERE id=? AND state='deleted'";
        platform::Statement query(database, sql);
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadAttachment(query);
    });
}

std::vector<Attachment> Store::List(const std::string& repository_id, const std::string& after, int count,
                                    bool deleted) {
    return database_.WithConnection([&](sqlite3* database) {
        const std::string sql = std::string("SELECT ") + kColumns +
            " FROM file_attachments WHERE repository_id=? AND state=? AND id>? ORDER BY id LIMIT ?";
        platform::Statement query(database, sql);
        query.Bind(1, repository_id);
        query.Bind(2, deleted ? "deleted" : "ready");
        query.Bind(3, after);
        query.Bind(4, static_cast<std::int64_t>(count));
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

bool Store::Restore(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE file_attachments SET state='ready',deleted_at=0,version=version+1 "
            "WHERE id=? AND state='deleted' AND version=?");
        update.Bind(1, id);
        update.Bind(2, expected_version);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

bool Store::Purge(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement remove(database, "DELETE FROM file_attachments WHERE id=? AND state='deleted'");
        remove.Bind(1, id);
        remove.Step();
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

void Store::InsertUpload(const UploadSession& upload) {
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* database) {
            // Reserve declared bytes, not only the bytes already on disk, so
            // parallel sessions cannot all pass a free-space check at offset 0.
            platform::Statement quota(database,
                "SELECT COUNT(*),COALESCE(SUM(total_size),0),"
                "COALESCE(SUM(CASE WHEN creator_kind=? AND creator_id=? THEN 1 ELSE 0 END),0),"
                "COALESCE(SUM(CASE WHEN creator_kind=? AND creator_id=? THEN total_size ELSE 0 END),0),"
                "COALESCE(SUM(CASE WHEN repository_id=? THEN total_size ELSE 0 END),0) "
                "FROM attachment_upload_sessions");
            quota.Bind(1, upload.creator_kind);
            quota.Bind(2, upload.creator_id);
            quota.Bind(3, upload.creator_kind);
            quota.Bind(4, upload.creator_id);
            quota.Bind(5, upload.repository_id);
            quota.Step();
            constexpr std::int64_t gib = 1024LL * 1024 * 1024;
            if (quota.Int64(0) >= 128 || quota.Int64(1) + upload.total_size > 8 * gib ||
                quota.Int64(2) >= 8 || quota.Int64(3) + upload.total_size > 2 * gib ||
                quota.Int64(4) + upload.total_size > 4 * gib) {
                throw ApiError(429, "UPLOAD_CAPACITY_LIMIT", "Too many pending uploads or reserved upload bytes");
            }
            platform::Statement insert(database,
                "INSERT INTO attachment_upload_sessions(id,repository_id,display_name,content_type,total_size,"
                "uploaded_size,creator_kind,creator_id,created_at,updated_at,expires_at) "
                "VALUES(?,?,?,?,?,?,?,?,?,?,?)");
            insert.Bind(1, upload.id);
            insert.Bind(2, upload.repository_id);
            insert.Bind(3, upload.display_name);
            insert.Bind(4, upload.content_type);
            insert.Bind(5, upload.total_size);
            insert.Bind(6, upload.uploaded_size);
            insert.Bind(7, upload.creator_kind);
            insert.Bind(8, upload.creator_id);
            insert.Bind(9, upload.created_at);
            insert.Bind(10, upload.updated_at);
            insert.Bind(11, upload.expires_at);
            insert.Step();
        });
    });
}

std::optional<UploadSession> Store::FindUpload(const std::string& id) {
    return database_.WithConnection([&](sqlite3* database) -> std::optional<UploadSession> {
        platform::Statement query(database,
            "SELECT id,repository_id,display_name,content_type,total_size,uploaded_size,creator_kind,"
            "creator_id,created_at,updated_at,expires_at FROM attachment_upload_sessions WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        UploadSession upload;
        upload.id = query.Text(0);
        upload.repository_id = query.Text(1);
        upload.display_name = query.Text(2);
        upload.content_type = query.Text(3);
        upload.total_size = query.Int64(4);
        upload.uploaded_size = query.Int64(5);
        upload.creator_kind = query.Text(6);
        upload.creator_id = query.Text(7);
        upload.created_at = query.Int64(8);
        upload.updated_at = query.Int64(9);
        upload.expires_at = query.Int64(10);
        return upload;
    });
}

bool Store::AdvanceUpload(const std::string& id, std::int64_t expected_offset,
                          std::int64_t uploaded_size, std::int64_t updated_at,
                          std::int64_t expires_at) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement update(database,
            "UPDATE attachment_upload_sessions SET uploaded_size=?,updated_at=?,expires_at=? "
            "WHERE id=? AND uploaded_size=?");
        update.Bind(1, uploaded_size);
        update.Bind(2, updated_at);
        update.Bind(3, expires_at);
        update.Bind(4, id);
        update.Bind(5, expected_offset);
        update.Step();
        return sqlite3_changes(database) == 1;
    });
}

void Store::RemoveUpload(const std::string& id) {
    database_.WithConnection([&](sqlite3* database) {
        platform::Statement remove(database, "DELETE FROM attachment_upload_sessions WHERE id=?");
        remove.Bind(1, id);
        remove.Step();
    });
}

std::vector<UploadSession> Store::ListUploads(std::int64_t expires_at_most) {
    return database_.WithConnection([&](sqlite3* database) {
        platform::Statement query(database,
            "SELECT id,repository_id,display_name,content_type,total_size,uploaded_size,creator_kind,"
            "creator_id,created_at,updated_at,expires_at FROM attachment_upload_sessions "
            "WHERE expires_at<=? ORDER BY expires_at");
        query.Bind(1, expires_at_most);
        std::vector<UploadSession> result;
        while (query.Step()) {
            UploadSession upload;
            upload.id = query.Text(0);
            upload.repository_id = query.Text(1);
            upload.display_name = query.Text(2);
            upload.content_type = query.Text(3);
            upload.total_size = query.Int64(4);
            upload.uploaded_size = query.Int64(5);
            upload.creator_kind = query.Text(6);
            upload.creator_id = query.Text(7);
            upload.created_at = query.Int64(8);
            upload.updated_at = query.Int64(9);
            upload.expires_at = query.Int64(10);
            result.push_back(std::move(upload));
        }
        return result;
    });
}

}
