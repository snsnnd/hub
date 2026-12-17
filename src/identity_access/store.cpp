#include "identity_access/store.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"

#include <algorithm>
#include <cctype>
#include <set>

namespace hub::identity {
namespace {

User ReadUser(platform::Statement& query) {
    return User{query.Text(0), query.Text(1), query.Int64(2) != 0, query.Int64(3),
                query.Int64(4) != 0, query.Int64(5) != 0, query.Int64(6)};
}

std::string LikePattern(const std::string& q) {
    std::string lower;
    lower.reserve(q.size());
    for (unsigned char c : q) lower.push_back(static_cast<char>(std::tolower(c)));
    return "%" + lower + "%";
}

Team ReadTeam(platform::Statement& query) {
    return Team{query.Text(0), query.Text(1), query.Text(2), query.Int64(3), query.Int64(4)};
}

Grant ReadGrant(platform::Statement& query) {
    return Grant{query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
                 query.Text(5), query.Int64(6), query.Int64(7)};
}

}

Store::Store(platform::Database& database) : database_(database) {}

bool Store::HasAdmin() {
    return database_.WithConnection([](sqlite3* db) {
        platform::Statement query(db, "SELECT 1 FROM iam_users WHERE is_admin=1 AND active=1 AND deleted=0 LIMIT 1");
        return query.Step();
    });
}

bool Store::HasUsers() {
    return database_.WithConnection([](sqlite3* db) {
        platform::Statement query(db, "SELECT 1 FROM iam_users LIMIT 1");
        return query.Step();
    });
}

std::optional<Credentials> Store::FindCredentials(const std::string& username) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Credentials> {
        platform::Statement query(db,
            "SELECT id,username,is_admin,created_at,active,deleted,version,password_hash FROM iam_users WHERE username=?");
        query.Bind(1, username);
        if (!query.Step()) return std::nullopt;
        auto user = ReadUser(query);
        return Credentials{user, query.Text(7), user.active && !user.deleted};
    });
}

std::optional<Credentials> Store::CredentialsById(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Credentials> {
        platform::Statement query(db,
            "SELECT id,username,is_admin,created_at,active,deleted,version,password_hash FROM iam_users WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        auto user = ReadUser(query);
        return Credentials{user, query.Text(7), user.active && !user.deleted};
    });
}

std::optional<User> Store::FindUser(const std::string& id) {
    const auto credentials = CredentialsById(id);
    return credentials ? std::optional<User>(credentials->user) : std::nullopt;
}

std::vector<User> Store::ListUsers(const std::string& after, int count,
                                   const std::string& q, bool include_deleted) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT id,username,is_admin,created_at,active,deleted,version FROM iam_users "
            "WHERE id>? AND (?=1 OR deleted=0) AND (?='' OR lower(username) LIKE ?) "
            "ORDER BY id LIMIT ?");
        query.Bind(1, after);
        query.Bind(2, static_cast<std::int64_t>(include_deleted ? 1 : 0));
        query.Bind(3, q);
        query.Bind(4, LikePattern(q));
        query.Bind(5, static_cast<std::int64_t>(count));
        std::vector<User> users;
        while (query.Step()) users.push_back(ReadUser(query));
        return users;
    });
}

void Store::InsertUser(const User& user, const std::string& password_hash) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "INSERT INTO iam_users(id,username,password_hash,is_admin,active,created_at) VALUES(?,?,?,?,1,?)");
        query.Bind(1, user.id);
        query.Bind(2, user.username);
        query.Bind(3, password_hash);
        query.Bind(4, static_cast<std::int64_t>(user.is_admin));
        query.Bind(5, user.created_at);
        query.Step();
    });
}

void Store::UpdateUser(const User& user) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE iam_users SET username=?,is_admin=?,active=?,deleted=?,version=? WHERE id=?");
        query.Bind(1, user.username);
        query.Bind(2, static_cast<std::int64_t>(user.is_admin));
        query.Bind(3, static_cast<std::int64_t>(user.active));
        query.Bind(4, static_cast<std::int64_t>(user.deleted));
        query.Bind(5, user.version);
        query.Bind(6, user.id);
        query.Step();
    });
}

void Store::SetPassword(const std::string& id, const std::string& hash) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "UPDATE iam_users SET password_hash=? WHERE id=?");
        query.Bind(1, hash);
        query.Bind(2, id);
        query.Step();
    });
}

void Store::AddSession(const std::string& digest, const std::string& user_id, std::int64_t expires_at) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "INSERT INTO iam_sessions(token_hash,user_id,expires_at) VALUES(?,?,?)");
        query.Bind(1, digest);
        query.Bind(2, user_id);
        query.Bind(3, expires_at);
        query.Step();
    });
}

std::optional<User> Store::SessionUser(const std::string& digest, std::int64_t now) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<User> {
        platform::Statement query(db,
            "SELECT u.id,u.username,u.is_admin,u.created_at,u.active,u.deleted,u.version FROM iam_sessions s "
            "JOIN iam_users u ON u.id=s.user_id WHERE s.token_hash=? AND s.expires_at>? AND u.active=1 AND u.deleted=0");
        query.Bind(1, digest);
        query.Bind(2, now);
        if (!query.Step()) return std::nullopt;
        return ReadUser(query);
    });
}

void Store::DeleteSession(const std::string& digest) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM iam_sessions WHERE token_hash=?");
        query.Bind(1, digest);
        query.Step();
    });
}

void Store::DeleteSessions(const std::string& user_id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM iam_sessions WHERE user_id=?");
        query.Bind(1, user_id);
        query.Step();
    });
}

void Store::DeleteUserRelations(const std::string& user_id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement grants(db, "DELETE FROM iam_grants WHERE subject_type='user' AND subject_id=?");
        grants.Bind(1, user_id);
        grants.Step();
        platform::Statement teams(db,
            "UPDATE iam_teams SET version=version+1 WHERE id IN "
            "(SELECT team_id FROM iam_team_memberships WHERE user_id=?)");
        teams.Bind(1, user_id);
        teams.Step();
        platform::Statement members(db, "DELETE FROM iam_team_memberships WHERE user_id=?");
        members.Bind(1, user_id);
        members.Step();
    });
}

bool Store::RestoreUser(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "UPDATE iam_users SET deleted=0,active=0,version=version+1 WHERE id=? AND deleted=1 AND version=?");
        query.Bind(1, id);
        query.Bind(2, expected_version);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::PurgeUser(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM iam_users WHERE id=? AND deleted=1");
        query.Bind(1, id);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::InsertTeam(const Team& team) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "INSERT INTO iam_teams(id,name,description,version,created_at) VALUES(?,?,?,?,?)");
        query.Bind(1, team.id);
        query.Bind(2, team.name);
        query.Bind(3, team.description);
        query.Bind(4, team.version);
        query.Bind(5, team.created_at);
        query.Step();
    });
}

std::optional<Team> Store::FindTeam(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Team> {
        platform::Statement query(db, "SELECT id,name,description,version,created_at FROM iam_teams WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadTeam(query);
    });
}

std::vector<Team> Store::ListTeams(const std::string& after, int count,
                                   const std::string& q) {
    return database_.WithConnection([&](sqlite3* db) {
        const auto pat = LikePattern(q);
        platform::Statement query(db,
            "SELECT id,name,description,version,created_at FROM iam_teams "
            "WHERE id>? AND (?='' OR lower(name) LIKE ? OR lower(description) LIKE ?) "
            "ORDER BY id LIMIT ?");
        query.Bind(1, after);
        query.Bind(2, q);
        query.Bind(3, pat);
        query.Bind(4, pat);
        query.Bind(5, static_cast<std::int64_t>(count));
        std::vector<Team> teams;
        while (query.Step()) teams.push_back(ReadTeam(query));
        return teams;
    });
}

void Store::UpdateTeam(const Team& team) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "UPDATE iam_teams SET name=?,description=?,version=? WHERE id=?");
        query.Bind(1, team.name);
        query.Bind(2, team.description);
        query.Bind(3, team.version);
        query.Bind(4, team.id);
        query.Step();
    });
}

void Store::DeleteTeam(const std::string& id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement grants(db, "DELETE FROM iam_grants WHERE subject_type='team' AND subject_id=?");
        grants.Bind(1, id);
        grants.Step();
        platform::Statement query(db, "DELETE FROM iam_teams WHERE id=?");
        query.Bind(1, id);
        query.Step();
    });
}

std::vector<User> Store::ListMembers(const std::string& team_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT u.id,u.username,u.is_admin,u.created_at,u.active,u.deleted,u.version FROM iam_team_memberships m "
            "JOIN iam_users u ON u.id=m.user_id WHERE m.team_id=? AND u.id>? ORDER BY u.id LIMIT ?");
        query.Bind(1, team_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<User> users;
        while (query.Step()) users.push_back(ReadUser(query));
        return users;
    });
}

void Store::SetMember(const std::string& team_id, const std::string& user_id, bool present) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, present ?
            "INSERT INTO iam_team_memberships(team_id,user_id) VALUES(?,?) ON CONFLICT DO NOTHING" :
            "DELETE FROM iam_team_memberships WHERE team_id=? AND user_id=?");
        query.Bind(1, team_id);
        query.Bind(2, user_id);
        query.Step();
    });
}

void Store::InsertGrant(const Grant& grant) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "INSERT INTO iam_grants(id,subject_type,subject_id,resource_type,resource_id,role,version,created_at) "
            "VALUES(?,?,?,?,?,?,?,?)");
        query.Bind(1, grant.id);
        query.Bind(2, grant.subject_type);
        query.Bind(3, grant.subject_id);
        query.Bind(4, grant.resource_type);
        query.Bind(5, grant.resource_id);
        query.Bind(6, grant.role);
        query.Bind(7, grant.version);
        query.Bind(8, grant.created_at);
        query.Step();
    });
}

std::optional<Grant> Store::FindGrant(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Grant> {
        platform::Statement query(db,
            "SELECT id,subject_type,subject_id,resource_type,resource_id,role,version,created_at FROM iam_grants WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadGrant(query);
    });
}

std::vector<Grant> Store::ListGrants(const std::string& project_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT id,subject_type,subject_id,resource_type,resource_id,role,version,created_at FROM iam_grants "
            "WHERE resource_type='project' AND resource_id=? AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, project_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Grant> grants;
        while (query.Step()) grants.push_back(ReadGrant(query));
        return grants;
    });
}

void Store::DeleteGrant(const std::string& id) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM iam_grants WHERE id=?");
        query.Bind(1, id);
        query.Step();
    });
}

void Store::GrantOwner(const std::string& user_id, const std::string& project_id) {
    InsertGrant({platform::NewId(), "user", user_id, "project", project_id, "owner", 1, platform::NowMs()});
}

std::vector<std::string> Store::Capabilities(const std::string& user_id, const std::string& project_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT g.role FROM iam_grants g WHERE g.resource_type='project' AND g.resource_id=? AND "
            "((g.subject_type='user' AND g.subject_id=?) OR (g.subject_type='team' AND EXISTS "
            "(SELECT 1 FROM iam_team_memberships m WHERE m.team_id=g.subject_id AND m.user_id=?)))");
        query.Bind(1, project_id);
        query.Bind(2, user_id);
        query.Bind(3, user_id);
        std::set<std::string> actions;
        while (query.Step()) {
            const auto role = query.Text(0);
            if (role == "owner") {
                actions.insert({"project.read", "project.manage", "project.members.manage",
                                "repository.read", "repository.write",
                                "repository.create", "repository.refs.manage"});
            } else if (role == "maintainer") {
                actions.insert({"project.read", "repository.read", "repository.write",
                                "repository.refs.manage"});
            } else if (role == "developer") {
                actions.insert({"project.read", "repository.read", "repository.write"});
            } else if (role == "reporter" || role == "viewer") {
                actions.insert({"project.read", "repository.read"});
            }
        }
        return std::vector<std::string>(actions.begin(), actions.end());
    });
}

bool Store::HasActiveOwner(const std::string& project_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT 1 FROM iam_grants g WHERE g.resource_type='project' AND g.resource_id=? AND g.role='owner' "
            "AND EXISTS (SELECT 1 FROM iam_users u WHERE u.active=1 AND u.deleted=0 AND "
            "((g.subject_type='user' AND g.subject_id=u.id) OR (g.subject_type='team' AND EXISTS "
            "(SELECT 1 FROM iam_team_memberships m WHERE m.team_id=g.subject_id AND m.user_id=u.id)))) LIMIT 1");
        query.Bind(1, project_id);
        return query.Step();
    });
}

std::vector<std::string> Store::OwnerResources(const std::string& subject_type, const std::string& subject_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT DISTINCT resource_id FROM iam_grants g WHERE resource_type='project' AND role='owner' AND "
            "((subject_type=? AND subject_id=?) OR (?='user' AND subject_type='team' AND EXISTS "
            "(SELECT 1 FROM iam_team_memberships m WHERE m.team_id=g.subject_id AND m.user_id=?)))");
        query.Bind(1, subject_type);
        query.Bind(2, subject_id);
        query.Bind(3, subject_type);
        query.Bind(4, subject_id);
        std::vector<std::string> resources;
        while (query.Step()) resources.push_back(query.Text(0));
        return resources;
    });
}

}
