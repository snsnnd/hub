#include "project/store.hpp"
#include "platform/database.hpp"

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
            "SELECT id,slug,name,description,state,version,created_at FROM project_projects WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadProject(query);
    });
}

std::vector<Project> Store::ListAfter(const std::optional<Cursor>& cursor) {
    return database_.WithConnection([&](sqlite3* db) {
        std::vector<Project> result;
        const auto sql = cursor
            ? "SELECT id,slug,name,description,state,version,created_at FROM project_projects "
              "WHERE (created_at,id)>(?,?) ORDER BY created_at,id"
            : "SELECT id,slug,name,description,state,version,created_at FROM project_projects ORDER BY created_at,id";
        platform::Statement query(db, sql);
        if (cursor) {
            query.Bind(1, cursor->created_at);
            query.Bind(2, cursor->id);
        }
        while (query.Step()) result.push_back(ReadProject(query));
        return result;
    });
}

bool Store::Update(const Project& project, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE project_projects SET name=?,description=?,version=? WHERE id=? AND version=?");
        query.Bind(1, project.name);
        query.Bind(2, project.description);
        query.Bind(3, project.version);
        query.Bind(4, project.id);
        query.Bind(5, expected_version);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

}
