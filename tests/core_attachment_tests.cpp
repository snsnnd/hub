#include "core_test_support.hpp"
#include "attachment/store.hpp"
#include "attachment/object_store.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <future>
#include <iterator>

namespace hub::tests {

namespace {

void TestAgentAttachments() {
    TempDirectory temp;
    std::string agent_attachment_id, account_id, human_id, repository_id;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin = app.Login("admin", "test-admin-password").access_token;
        human_id = app.Authenticate(admin).id;
        const auto project = app.CreateProject(admin, "attachments", "Attachments", "");
        const auto repo = app.CreateRepository(admin, project.id, "files", "Files", "", "main");
        repository_id = repo.id;
        const auto sibling = app.CreateRepository(admin, project.id, "sibling", "Sibling", "", "main");
        const auto other_project = app.CreateProject(admin, "other", "Other", "");
        const auto other = app.CreateRepository(admin, other_project.id, "files", "Files", "", "main");
        const auto account = app.CreateServiceAccount(admin, "attachment-agent", "");
        account_id = account.id;
        auto grant = app.CreateGrant(admin, project.id, "service_account", account.id, "developer");
        const auto issue = [&](std::vector<std::string> scopes, std::vector<std::string> projects,
                               std::vector<std::string> repositories) {
            return app.CreateAgentToken(admin, account.id, "attachments", scopes, projects, repositories,
                                        platform::NowMs() + 60000);
        };
        const auto reader = issue({"attachment.read"}, {}, {repo.id});
        const auto writer = issue({"attachment.write"}, {project.id}, {repo.id});
        const auto both = issue({"attachment.read", "attachment.write"}, {}, {repo.id});
        const auto project_reader = issue({"attachment.read"}, {project.id}, {});
        const auto legacy = issue({"repository.read", "repository.write"}, {}, {repo.id});
        ExpectError(400, "INVALID_ARGUMENT", [&] { issue({"attachment.write"}, {project.id}, {}); });
        const auto upload = [&](const std::string& token, const std::string& repository) {
            return app.CreateAttachment(token, repository, "", "agent.txt", "text/plain", "private body");
        };
        const auto human_attachment = upload(admin, repo.id);
        Check(human_attachment.creator_kind == "user" && human_attachment.creator_id == human_id,
              "Human attachment creator changed");
        const auto agent_attachment = upload(writer.access_token, repo.id);
        agent_attachment_id = agent_attachment.id;
        Check(agent_attachment.creator_kind == "service_account" && agent_attachment.creator_id == account.id,
              "Agent attachment impersonated a human creator");
        const auto sibling_attachment = upload(admin, sibling.id);
        const auto other_attachment = upload(admin, other.id);
        const auto denied = [&](const std::string& token, int status, const std::string& code,
                                const std::string& repository, const std::string& attachment) {
            ExpectError(status, code, [&] { app.GetAttachment(token, attachment); });
            ExpectError(status, code, [&] { app.OpenAttachmentContent(token, attachment); });
            ExpectError(status, code, [&] { app.ListAttachments(token, repository, 1, std::nullopt); });
            ExpectError(status, code, [&] { upload(token, repository); });
        };
        denied(legacy.access_token, 404, "NOT_FOUND", repo.id, agent_attachment.id);
        denied(both.access_token, 404, "NOT_FOUND", sibling.id, sibling_attachment.id);
        denied(both.access_token, 404, "NOT_FOUND", other.id, other_attachment.id);
        ExpectError(404, "NOT_FOUND", [&] { upload(reader.access_token, repo.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(writer.access_token, agent_attachment.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.ListAttachments(writer.access_token, repo.id, 50, {}); });
        Check(app.GetAttachment(reader.access_token, agent_attachment.id).creator_id == account.id,
              "Attachment-only reader required an unrelated repository scope");
        Check(std::filesystem::is_regular_file(app.OpenAttachmentContent(reader.access_token, agent_attachment.id).path),
              "Agent could not download an attachment");
        Check(app.ListAttachments(project_reader.access_token, sibling.id, 50, {}).items.size() == 1,
              "Project attachment.read did not include a sibling repository");
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(reader.access_token, sibling_attachment.id); });
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(project_reader.access_token, other_attachment.id); });
        ExpectError(403, "PERMISSION_DENIED", [&] {
            app.DeleteAttachment(both.access_token, agent_attachment.id, 1);
        });

        // Stable UUID keysets, including equal timestamps and deleted/nonexistent/foreign cursors.
        std::vector<std::string> ids{human_attachment.id, agent_attachment.id};
        for (int index = 0; index < 4; ++index) ids.push_back(upload(admin, repo.id).id);
        std::sort(ids.begin(), ids.end());
        SqlConnection inspect(temp.path / "db" / "hub.db");
        inspect.Execute("UPDATE file_attachments SET created_at=123;");
        std::vector<std::string> seen;
        std::optional<std::string> cursor;
        do {
            const auto page = app.ListAttachments(reader.access_token, repo.id, 2, cursor);
            for (const auto& item : page.items) {
                Check(item.repository_id == repo.id && item.state == "ready", "Attachment list leaked a row");
                seen.push_back(item.id);
            }
            cursor = page.next_cursor;
        } while (cursor);
        Check(seen == ids, "Attachment keyset skipped or duplicated equal-timestamp rows");
        const auto first = app.ListAttachments(reader.access_token, repo.id, 1, {});
        app.DeleteAttachment(admin, first.items.front().id, 1);
        const auto remaining = app.ListAttachments(reader.access_token, repo.id, 200, {});
        Check(remaining.items.size() == ids.size() - 1 &&
                  std::all_of(remaining.items.begin(), remaining.items.end(), [&](const auto& item) {
                      return item.state == "ready" && item.id != first.items.front().id;
                  }), "Attachment list included a soft-deleted row");
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(reader.access_token, first.items.front().id); });
        const auto next = app.ListAttachments(reader.access_token, repo.id, 1, first.next_cursor);
        Check(next.items.front().id == ids[1], "Deleting a cursor row broke pagination");
        const auto foreign_page = app.ListAttachments(reader.access_token, repo.id, 200, sibling_attachment.id);
        for (const auto& item : foreign_page.items)
            Check(item.repository_id == repo.id && item.id > sibling_attachment.id,
                  "Foreign cursor leaked another repository or changed keyset ordering");
        Check(app.ListAttachments(reader.access_token, repo.id, 200,
                                  "ffffffff-ffff-ffff-ffff-ffffffffffff").items.empty(),
              "Nonexistent cursor must be a lower bound, not an existence probe");
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.ListAttachments(admin, repo.id, 0, {}); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.ListAttachments(admin, repo.id, 201, {}); });
        ExpectError(400, "INVALID_ARGUMENT", [&] { app.ListAttachments(admin, repo.id, 1, "invalid"); });
        // Use a live row for the remaining checks, regardless of which UUID was deleted above.
        const auto live = upload(both.access_token, repo.id);
        agent_attachment_id = live.id;
        for (const auto& role : {"viewer", "reporter"}) {
            app.DeleteGrant(admin, grant.id, grant.version);
            grant = app.CreateGrant(admin, project.id, "service_account", account.id, role);
            Check(app.GetAttachment(reader.access_token, live.id).id == live.id, "Read-only grant lost attachment.read");
            ExpectError(404, "NOT_FOUND", [&] { upload(writer.access_token, repo.id); });
            ExpectError(400, "INVALID_ARGUMENT", [&] { issue({"attachment.write"}, {}, {repo.id}); });
        }
        app.DeleteGrant(admin, grant.id, grant.version);
        denied(both.access_token, 404, "NOT_FOUND", repo.id, live.id);
        grant = app.CreateGrant(admin, project.id, "service_account", account.id, "maintainer");
        Check(upload(writer.access_token, repo.id).creator_id == account.id, "Restoring a grant did not restore writes");
        app.RevokeAgentToken(admin, account.id, both.token.id);
        denied(both.access_token, 401, "UNAUTHENTICATED", repo.id, live.id);
        const auto expiring = issue({"attachment.read", "attachment.write"}, {}, {repo.id});
        const std::string expire = "UPDATE iam_agent_tokens SET expires_at=1 WHERE id='" + expiring.token.id + "'";
        inspect.Execute(expire.c_str());
        denied(expiring.access_token, 401, "UNAUTHENTICATED", repo.id, live.id);
        const std::string disable = "UPDATE iam_service_accounts SET active=0 WHERE id='" + account.id + "'";
        inspect.Execute(disable.c_str());
        denied(writer.access_token, 401, "UNAUTHENTICATED", repo.id, live.id);
        const std::string enable = "UPDATE iam_service_accounts SET active=1 WHERE id='" + account.id + "'";
        inspect.Execute(enable.c_str());
        const auto valid = issue({"attachment.read", "attachment.write"}, {}, {repo.id});
        app.ArchiveRepository(admin, repo.id, 1);
        Check(app.GetAttachment(reader.access_token, live.id).id == live.id, "Archived attachment reads changed");
        ExpectError(409, "REPOSITORY_NOT_WRITABLE", [&] { upload(writer.access_token, repo.id); });
        app.RestoreRepository(admin, repo.id, 2);
        const std::string reconciling = "UPDATE repository_repositories SET state='reconciling' WHERE id='" + repo.id + "'";
        inspect.Execute(reconciling.c_str());
        ExpectError(409, "REPOSITORY_NOT_WRITABLE", [&] { upload(writer.access_token, repo.id); });
        const std::string provisioning = "UPDATE repository_repositories SET state='provisioning' WHERE id='" + repo.id + "'";
        inspect.Execute(provisioning.c_str());
        denied(valid.access_token, 404, "NOT_FOUND", repo.id, live.id);
        const std::string ready = "UPDATE repository_repositories SET state='ready' WHERE id='" + repo.id + "'";
        inspect.Execute(ready.c_str());
        const std::string oversized(100 * 1024 * 1024 + 1, 'x');
        ExpectError(413, "PAYLOAD_TOO_LARGE", [&] {
            app.CreateAttachment(valid.access_token, repo.id, "", "large", "text/plain", oversized);
        });
        const std::string audit = "SELECT COUNT(*) FROM audit_events WHERE action='AttachmentCreated' AND actor_id='service_account:" + account.id + "'";
        Check(inspect.Count(audit.c_str()) >= 1, "Attachment audit lost the service-account actor");
        Check(inspect.Count("SELECT COUNT(*) FROM pragma_foreign_key_check") == 0,
              "Agent attachment broke actor foreign keys");
    }
    {
        hub::Application reopened(temp.path);
        const auto admin = reopened.Login("admin", "test-admin-password").access_token;
        const auto attachment = reopened.GetAttachment(admin, agent_attachment_id);
        Check(attachment.creator_kind == "service_account" && attachment.creator_id == account_id,
              "Structured attachment creator did not survive restart");
        reopened.DeleteRepository(admin, repository_id, 3);
        ExpectError(404, "NOT_FOUND", [&] { reopened.ListAttachments(admin, repository_id, 50, {}); });
        ExpectError(404, "NOT_FOUND", [&] { reopened.OpenAttachmentContent(admin, agent_attachment_id); });
    }
}

void TestAttachmentMigration() {
    TempDirectory temp;
    Attachment ready, deleted;
    CreatedAgentToken token;
    std::string account_id;
    {
        Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin = app.Login("admin", "test-admin-password").access_token;
        const auto project = app.CreateProject(admin, "legacy", "Legacy", "");
        const auto repo = app.CreateRepository(admin, project.id, "files", "Files", "", "main");
        ready = app.CreateAttachment(admin, repo.id, "", "legacy.txt", "text/plain", "legacy bytes");
        deleted = app.CreateAttachment(admin, repo.id, "", "deleted.txt", "text/plain", "retained bytes");
        app.DeleteAttachment(admin, deleted.id, 1);
        account_id = app.CreateServiceAccount(admin, "legacy-agent", "").id;
        app.CreateGrant(admin, project.id, "service_account", account_id, "viewer");
        token = app.CreateAgentToken(admin, account_id, "legacy", {"repository.read", "job.read"},
                                    {project.id}, {}, platform::NowMs() + 60000);
    }
    const auto path = temp.path / "db" / "hub.db";
    {
        // A genuine schema-12 attachment table and scope constraint, not just a version edit.
        SqlConnection legacy(path);
        legacy.Execute(
            "CREATE TABLE file_attachments_v12 ("
            "id TEXT PRIMARY KEY NOT NULL, repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,"
            "kind TEXT NOT NULL CHECK(kind IN ('attachment')), display_name TEXT NOT NULL, object_key TEXT NOT NULL UNIQUE,"
            "content_type TEXT NOT NULL, size INTEGER NOT NULL CHECK(size>=0), sha256 TEXT NOT NULL,"
            "state TEXT NOT NULL CHECK(state IN ('ready','deleted')), creator_id TEXT NOT NULL REFERENCES iam_users(id),"
            "created_at INTEGER NOT NULL, deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),"
            "version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1));"
            "INSERT INTO file_attachments_v12 SELECT id,repository_id,kind,display_name,object_key,content_type,"
            "size,sha256,state,creator_id,created_at,deleted_at,version FROM file_attachments;"
            "DROP TABLE file_attachments; ALTER TABLE file_attachments_v12 RENAME TO file_attachments;"
            "CREATE INDEX file_attachments_repository ON file_attachments(repository_id,created_at,id);"
            "CREATE INDEX file_attachments_deleted ON file_attachments(deleted_at);"
            "ALTER TABLE iam_agent_token_scopes RENAME TO iam_agent_token_scopes_new;"
            "CREATE TABLE iam_agent_token_scopes (token_id TEXT NOT NULL REFERENCES iam_agent_tokens(id) ON DELETE CASCADE,"
            "scope TEXT NOT NULL CHECK(scope IN ('project.read','repository.read','repository.write','repository.refs.manage',"
            "'job.read','job.run','job.cancel','artifact.read')), PRIMARY KEY(token_id,scope));"
            "INSERT INTO iam_agent_token_scopes SELECT * FROM iam_agent_token_scopes_new;"
            "DROP TABLE iam_agent_token_scopes_new;"
            "ALTER TABLE iam_service_accounts DROP COLUMN version;"
            "DROP INDEX job_attempt_runner_active;"
            "DROP TABLE attachment_upload_sessions;"
            "DROP TABLE platform_ssh_certificates; DROP TABLE platform_environment_ssh_configs;"
            "DROP TABLE platform_deployment_events; DROP TABLE platform_deployments;"
            "DROP TABLE platform_release_artifacts; DROP TABLE platform_environments;"
            "DROP TABLE platform_releases;"
            "DELETE FROM schema_migrations WHERE version>=13;");
    }
    for (int reopen = 0; reopen < 2; ++reopen) {
        platform::Database upgraded(path);
        attachment::Store store(upgraded);
        const auto found = store.Find(ready.id);
        Check(found && found->creator_kind == "user" && found->creator_id == ready.creator_id &&
                  found->object_key == ready.object_key && found->sha256 == ready.sha256 &&
                  found->size == ready.size && found->created_at == ready.created_at && found->version == 1,
              "v12-to-v13 migration changed a historical attachment");
        const auto retained = store.ExpiredDeleted(platform::NowMs() + 1);
        Check(retained.size() == 1 && retained.front().id == deleted.id &&
                  retained.front().creator_kind == "user" && retained.front().object_key == deleted.object_key &&
                  retained.front().version == 2 && retained.front().deleted_at > 0,
              "v13 migration lost a deleted attachment awaiting purge");
        upgraded.WithConnection([&](sqlite3* db) {
            const std::string suffix = " WHERE id='" + ready.id + "'";
            const auto reject = [&](const std::string& assignment, int code) {
                const std::string sql = "UPDATE file_attachments SET " + assignment + suffix;
                Check(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == code,
                      "Attachment creator constraint was not enforced");
            };
            reject("creator_service_account_id='" + account_id + "'", SQLITE_CONSTRAINT_CHECK);
            reject("creator_id=NULL", SQLITE_CONSTRAINT_CHECK);
            reject("creator_id=NULL,creator_service_account_id='missing'", SQLITE_CONSTRAINT_FOREIGNKEY);
            reject("creator_id='missing'", SQLITE_CONSTRAINT_FOREIGNKEY);
        });
        SqlConnection inspect(path);
        Check(inspect.Count("SELECT MAX(version) FROM schema_migrations") == 18 &&
                  inspect.Count("SELECT COUNT(*) FROM schema_migrations") == 18 &&
                  inspect.Count("SELECT COUNT(*) FROM iam_agent_token_scopes") == 2 &&
                  inspect.Count("SELECT COUNT(*) FROM pragma_foreign_key_check") == 0,
              "v13 migration lost scopes, changed history, or broke FK integrity/idempotency");
    }
}

void TestChunkedUploadDurabilityAndCapacity() {
    TempDirectory temp;
    std::string repository_id, upload_id;
    {
        Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin = app.Login("admin", "test-admin-password").access_token;
        const auto project = app.CreateProject(admin, "chunks", "Chunks", "");
        repository_id = app.CreateRepository(admin, project.id, "files", "Files", "", "main").id;
        const auto upload = app.InitAttachmentUpload(admin, repository_id, "resume.txt", "text/plain", 6);
        upload_id = upload.upload_id;
        app.AppendAttachmentUploadChunk(admin, repository_id, upload_id, 0, "abc");
    }
    {
        // Simulate a crash after file I/O but before committing the new offset.
        std::ofstream tail(temp.path / "objects" / ".tmp" / ("upload-" + upload_id + ".part"),
                           std::ios::binary | std::ios::app);
        tail << "unacknowledged";
    }
    {
        Application reopened(temp.path);
        const auto admin = reopened.Login("admin", "test-admin-password").access_token;
        Check(reopened.GetAttachmentUploadOffset(admin, repository_id, upload_id) == 3,
              "Upload offset did not survive restart");
        const auto append = [&] {
            try {
                reopened.AppendAttachmentUploadChunk(admin, repository_id, upload_id, 3, "def");
                return true;
            } catch (const ApiError& error) {
                Check(error.status() == 409 && error.code() == "UPLOAD_OFFSET_MISMATCH",
                      "Concurrent chunk append failed with an unexpected error");
                return false;
            }
        };
        auto first = std::async(std::launch::async, append);
        auto second = std::async(std::launch::async, append);
        Check(static_cast<int>(first.get()) + static_cast<int>(second.get()) == 1,
              "Concurrent chunks did not serialize at the persisted offset");
        const auto completed = reopened.CompleteAttachmentUpload(
            admin, repository_id, upload_id, "resume.txt", "text/plain", 6);
        Check(completed.sha256 == attachment::ObjectStore::Sha256Hex("abcdef"),
              "Resumed attachment has the wrong digest");
        std::vector<std::string> sessions;
        for (int index = 0; index < 8; ++index) {
            sessions.push_back(reopened.InitAttachmentUpload(
                admin, repository_id, "pending.txt", "text/plain", 1).upload_id);
        }
        ExpectError(429, "UPLOAD_CAPACITY_LIMIT", [&] {
            reopened.InitAttachmentUpload(admin, repository_id, "too-many.txt", "text/plain", 1);
        });
        SqlConnection inspect(temp.path / "db" / "hub.db");
        inspect.Execute("UPDATE attachment_upload_sessions SET created_at=0,updated_at=0,expires_at=0;");
        reopened.InitAttachmentUpload(admin, repository_id, "fresh.txt", "text/plain", 1);
        Check(inspect.Count("SELECT COUNT(*) FROM attachment_upload_sessions") == 1,
              "Runtime expiry did not reclaim abandoned sessions before reserving capacity");
        for (const auto& id : sessions) {
            Check(!std::filesystem::exists(temp.path / "objects" / ".tmp" / ("upload-" + id + ".part")),
                  "Runtime expiry left an abandoned temporary file");
        }
    }
    {
        SqlConnection legacy(temp.path / "db" / "hub.db");
        legacy.Execute("DROP TABLE project_cascade_repositories; DROP TABLE attachment_upload_sessions; DELETE FROM schema_migrations WHERE version>=17;");
    }
    {
        platform::Database migrated(temp.path / "db" / "hub.db");
        attachment::Store uploads(migrated);
        Check(uploads.ListUploads(platform::NowMs()).empty(),
              "Schema 16 to 17 migration did not create an empty upload-session table");
        SqlConnection inspect(temp.path / "db" / "hub.db");
        Check(inspect.Count("SELECT MAX(version) FROM schema_migrations") == 18,
              "Schema 16 database was not upgraded to schema 17");
    }
}

} // namespace

void TestAttachments() {
    TempDirectory temp;
    std::filesystem::path purged_object;
    {
        hub::Application app(temp.path);
        app.InitializeAdmin("admin", "test-admin-password");
        const auto admin_token = app.Login("admin", "test-admin-password").access_token;
        const auto alice = app.CreateUser(admin_token, "alice", "test-alice-password");
        const auto bob = app.CreateUser(admin_token, "bob", "test-bob-password");
        const auto alice_token = app.Login("alice", "test-alice-password").access_token;
        const auto bob_token = app.Login("bob", "test-bob-password").access_token;
        const auto project = app.CreateProject(alice_token, "attachments", "Attachments", "");
        const auto repository = app.CreateRepository(alice_token, project.id, "files", "Files", "", "main");

        const std::string content = "hello attachment\n";
        const auto attachment = app.CreateAttachment(alice_token, repository.id, "", "设计稿.txt",
                                                     "text/plain", content);
        Check(attachment.state == "ready" && attachment.size == static_cast<std::int64_t>(content.size()),
              "Attachment metadata is invalid");
        Check(attachment.sha256.size() == 64 && attachment.content_type == "text/plain",
              "Attachment digest or content type is invalid");
        const auto object_path = temp.path / "objects" / attachment.object_key.substr(0, 2) /
                                 attachment.object_key.substr(2, 2) / attachment.object_key;
        Check(std::filesystem::is_regular_file(object_path), "Attachment object was not published");
        Check(app.GetAttachment(alice_token, attachment.id).display_name == "设计稿.txt",
              "Attachment display name was not preserved");
        const auto opened = app.OpenAttachmentContent(alice_token, attachment.id);
        std::ifstream input(opened.path, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        Check(bytes == content, "Attachment content did not round-trip");

        const auto bob_project = app.CreateProject(bob_token, "bob-files", "Bob Files", "");
        const auto bob_repository = app.CreateRepository(bob_token, bob_project.id, "files", "Files", "", "main");
        const auto upload_session = app.InitAttachmentUpload(
            alice_token, repository.id, "chunked.txt", "text/plain", 11);
        Check(upload_session.uploaded_bytes == 0 && upload_session.total_size == 11 &&
                  upload_session.chunk_size == 4 * 1024 * 1024,
              "Chunked upload session metadata is invalid");
        Check(app.AppendAttachmentUploadChunk(alice_token, repository.id,
                                              upload_session.upload_id, 0, "hello ") == 6,
              "Chunked upload did not advance");
        Check(app.GetAttachmentUploadOffset(alice_token, repository.id,
                                            upload_session.upload_id) == 6,
              "Chunked upload offset was not persisted");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetAttachmentUploadOffset(bob_token, bob_repository.id, upload_session.upload_id);
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetAttachmentUploadOffset(admin_token, repository.id, upload_session.upload_id);
        });
        ExpectError(409, "UPLOAD_OFFSET_MISMATCH", [&] {
            app.AppendAttachmentUploadChunk(alice_token, repository.id,
                                            upload_session.upload_id, 0, "different");
        });
        Check(app.AppendAttachmentUploadChunk(alice_token, repository.id,
                                              upload_session.upload_id, 6, "world") == 11,
              "Chunked upload did not reach the declared size");
        ExpectError(409, "UPLOAD_METADATA_MISMATCH", [&] {
            app.CompleteAttachmentUpload(alice_token, repository.id, upload_session.upload_id,
                                         "other.txt", "text/plain", 11);
        });
        const auto chunked = app.CompleteAttachmentUpload(
            alice_token, repository.id, upload_session.upload_id,
            "chunked.txt", "text/plain", 11);
        std::ifstream chunked_input(app.OpenAttachmentContent(alice_token, chunked.id).path,
                                    std::ios::binary);
        const std::string chunked_bytes((std::istreambuf_iterator<char>(chunked_input)),
                                        std::istreambuf_iterator<char>());
        Check(chunked_bytes == "hello world" && chunked.creator_id == alice.id,
              "Chunked attachment content or creator is invalid");
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetAttachmentUploadOffset(alice_token, repository.id, upload_session.upload_id);
        });

        const auto expired_upload = app.InitAttachmentUpload(
            alice_token, repository.id, "expired.txt", "text/plain", 1);
        SqlConnection upload_inspect(temp.path / "db" / "hub.db");
        upload_inspect.Execute(("UPDATE attachment_upload_sessions SET created_at=0,updated_at=0,expires_at=0 WHERE id='" +
                                expired_upload.upload_id + "'").c_str());
        ExpectError(404, "NOT_FOUND", [&] {
            app.GetAttachmentUploadOffset(alice_token, repository.id, expired_upload.upload_id);
        });
        Check(!std::filesystem::exists(temp.path / "objects" / ".tmp" /
                                       ("upload-" + expired_upload.upload_id + ".part")),
              "Expired upload temporary file was not reclaimed");

        ExpectError(404, "NOT_FOUND", [&] {
            app.GetAttachment(bob_token, attachment.id);
        });
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateAttachment(bob_token, repository.id, "", "x.txt", "text/plain", "x");
        });
        app.CreateGrant(alice_token, project.id, "user", bob.id, "viewer");
        Check(app.GetAttachment(bob_token, attachment.id).id == attachment.id,
              "A Viewer cannot read attachment metadata");
        ExpectError(404, "NOT_FOUND", [&] {
            app.CreateAttachment(bob_token, repository.id, "", "x.txt", "text/plain", "x");
        });

        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateAttachment(alice_token, repository.id, "artifact", "a.txt", "text/plain", "x");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateAttachment(alice_token, repository.id, "", "   ", "text/plain", "x");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateAttachment(alice_token, repository.id, "", std::string(256, 'a'), "text/plain", "x");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateAttachment(alice_token, repository.id, "", "a\nb", "text/plain", "x");
        });
        ExpectError(400, "INVALID_ARGUMENT", [&] {
            app.CreateAttachment(alice_token, repository.id, "", "a.txt", "text/plain\r\nX: y", "x");
        });

        app.ArchiveRepository(alice_token, repository.id, repository.version);
        ExpectError(409, "REPOSITORY_NOT_WRITABLE", [&] {
            app.CreateAttachment(alice_token, repository.id, "", "a.txt", "text/plain", "x");
        });
        app.RestoreRepository(alice_token, repository.id, 2);

        ExpectError(409, "VERSION_CONFLICT", [&] {
            app.DeleteAttachment(alice_token, attachment.id, attachment.version + 1);
        });
        app.DeleteAttachment(alice_token, attachment.id, attachment.version);
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(alice_token, attachment.id); });
        ExpectError(404, "NOT_FOUND", [&] {
            app.OpenAttachmentContent(alice_token, attachment.id);
        });
        Check(std::filesystem::is_regular_file(object_path), "Soft delete must keep the object file");
        ExpectError(404, "NOT_FOUND", [&] {
            app.DeleteAttachment(alice_token, attachment.id, attachment.version + 1);
        });
        Check(app.PurgeDeletedAttachments(hub::platform::NowMs() + 1) == 1,
              "Expired attachment was not purged");
        Check(!std::filesystem::exists(object_path), "Purged attachment left its object behind");

        const auto second = app.CreateAttachment(alice_token, repository.id, "", "b.txt",
                                                 "application/octet-stream", "b");
        purged_object = temp.path / "objects" / second.object_key.substr(0, 2) /
                        second.object_key.substr(2, 2) / second.object_key;
        Check(std::filesystem::is_regular_file(purged_object), "Second attachment object is missing");
        const auto abandoned = app.InitAttachmentUpload(
            alice_token, repository.id, "abandoned.txt", "text/plain", 3);
        app.AppendAttachmentUploadChunk(alice_token, repository.id, abandoned.upload_id, 0, "abc");
        const auto abandoned_path = temp.path / "objects" / ".tmp" /
                                    ("upload-" + abandoned.upload_id + ".part");
        app.DeleteRepository(alice_token, repository.id, 3);
        ExpectError(404, "NOT_FOUND", [&] { app.GetAttachment(alice_token, second.id); });
        Check(app.PurgeDeletedRepositories(hub::platform::NowMs() + 1) == 1,
              "Purge did not remove the deleted repository");
        Check(!std::filesystem::exists(purged_object), "Repository purge left attachment objects behind");
        Check(!std::filesystem::exists(abandoned_path), "Repository purge left upload temporary files behind");
    }
    {
        SqlConnection inspect(temp.path / "db" / "hub.db");
        Check(inspect.Count("SELECT COUNT(*) FROM file_attachments") == 0,
              "Attachment rows survived repository purge");
    }
    {
        const auto temporary = temp.path / "objects" / ".tmp" / "stale.part";
        std::filesystem::create_directories(temporary.parent_path());
        std::ofstream(temporary, std::ios::binary) << "stale";
        std::filesystem::last_write_time(
            temporary, std::filesystem::file_time_type::clock::now() - std::chrono::hours(48));
        hub::Application reopened(temp.path);
        Check(!std::filesystem::exists(temporary), "Stale temporary object was not cleaned up");
    }
    TestAgentAttachments();
    TestChunkedUploadDurabilityAndCapacity();
    TestAttachmentMigration();
}

}  // namespace hub::tests
