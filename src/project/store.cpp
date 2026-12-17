#include "project/store.hpp"
#include "platform/database.hpp"
#include <cctype>

namespace hub::project {
namespace {

Project ReadProject(platform::Statement& query) {
    return Project{query.Text(0), query.Text(1), query.Text(2), query.Text(3),
                   query.Text(4), query.Int64(5), query.Int64(6)};
}

}

Store::Store(platform::Database& database) : database_(database) {}

void Store::Insert(const Project& project) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "INSERT INTO project_projects(id,slug,name,description,state,version,created_at) VALUES(?,?,?,?,?,?,?)");
        query.Bind(1, project.id);
        query.Bind(2, project.slug);
        query.Bind(3, project.name);
        query.Bind(4, project.description);
        query.Bind(5, project.state);
        query.Bind(6, project.version);
        query.Bind(7, project.created_at);
        query.Step();
    });
}

std::optional<Project> Store::Find(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Project> {
        platform::Statement query(db,
            "SELECT id,slug,name,description,state,version,created_at FROM project_projects WHERE id=? AND state!='deleted'");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadProject(query);
    });
}

std::optional<Project> Store::FindDeleted(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Project> {
        platform::Statement query(db,
            "SELECT id,slug,name,description,state,version,created_at FROM project_projects WHERE id=? AND state='deleted'");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadProject(query);
    });
}
std::vector<Project> Store::ListAfter(const std::optional<Cursor>& cursor, const std::string& q, bool deleted) {
    return database_.WithConnection([&](sqlite3* db) {
        std::string lower;
        lower.reserve(q.size());
        for (unsigned char c : q) lower.push_back(static_cast<char>(std::tolower(c)));
        const std::string pat = "%" + lower + "%";
        std::vector<Project> result;
        const auto sql = cursor
            ? "SELECT id,slug,name,description,state,version,created_at FROM project_projects "
              "WHERE state=? AND (created_at,id)>(?,?) AND (?='' OR lower(name) LIKE ? OR lower(slug) LIKE ? OR lower(description) LIKE ?) "
              "ORDER BY created_at,id"
            : "SELECT id,slug,name,description,state,version,created_at FROM project_projects "
              "WHERE state=? AND (?='' OR lower(name) LIKE ? OR lower(slug) LIKE ? OR lower(description) LIKE ?) "
              "ORDER BY created_at,id";
        platform::Statement query(db, sql);
        int idx = 1;
        query.Bind(idx++, deleted ? "deleted" : "active");
        if (cursor) {
            query.Bind(idx++, cursor->created_at);
            query.Bind(idx++, cursor->id);
        }
        query.Bind(idx++, q);
        query.Bind(idx++, pat);
        query.Bind(idx++, pat);
        query.Bind(idx++, pat);
        while (query.Step()) result.push_back(ReadProject(query));
        return result;
    });
}

bool Store::Update(const Project& project, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE project_projects SET name=?,description=?,version=? WHERE id=? AND version=? AND state!='deleted'");
        query.Bind(1, project.name);
        query.Bind(2, project.description);
        query.Bind(3, project.version);
        query.Bind(4, project.id);
        query.Bind(5, expected_version);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::MarkDeleted(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE project_projects SET state='deleted',version=version+1 WHERE id=? AND version=? AND state!='deleted'");
        query.Bind(1, id);
        query.Bind(2, expected_version);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::Restore(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE project_projects SET state='active',version=version+1 WHERE id=? AND version=? AND state='deleted'");
        query.Bind(1, id);
        query.Bind(2, expected_version);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::Purge(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM project_projects WHERE id=? AND state='deleted'");
        query.Bind(1, id);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::MarkCascadeRepository(const std::string& project_id, const std::string& repository_id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "INSERT OR IGNORE INTO project_cascade_repositories(project_id,repository_id) VALUES(?,?)");
        query.Bind(1, project_id);
        query.Bind(2, repository_id);
        query.Step();
    });
}

std::vector<std::string> Store::CascadeRepositories(const std::string& project_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT repository_id FROM project_cascade_repositories WHERE project_id=? ORDER BY repository_id");
        query.Bind(1, project_id);
        std::vector<std::string> ids;
        while (query.Step()) ids.push_back(query.Text(0));
        return ids;
    });
}

void Store::ClearCascadeRepository(const std::string& project_id, const std::string& repository_id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "DELETE FROM project_cascade_repositories WHERE project_id=? AND repository_id=?");
        query.Bind(1, project_id);
        query.Bind(2, repository_id);
        query.Step();
    });
}

}
