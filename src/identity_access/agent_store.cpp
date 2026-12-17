#include "identity_access/store.hpp"
#include "platform/database.hpp"

#include <set>

namespace hub::identity {
namespace {
ServiceAccount ReadAccount(platform::Statement& q) {
    return {q.Text(0), q.Text(1), q.Text(2), q.Int64(3) != 0, q.Int64(4), q.Int64(5)};
}
AgentToken ReadToken(sqlite3* db, platform::Statement& q) {
    AgentToken t;
    t.id = q.Text(0); t.service_account_id = q.Text(1); t.name = q.Text(2);
    t.expires_at = q.Int64(3); t.revoked_at = q.Int64(4); t.created_at = q.Int64(5);
    const auto read = [&](const char* sql, std::vector<std::string>& values) {
        platform::Statement query(db, sql);
        query.Bind(1, t.id);
        while (query.Step()) values.push_back(query.Text(0));
    };
    read("SELECT scope FROM iam_agent_token_scopes WHERE token_id=? ORDER BY scope", t.scopes);
    read("SELECT project_id FROM iam_agent_token_projects WHERE token_id=? ORDER BY project_id", t.project_ids);
    read("SELECT repository_id FROM iam_agent_token_repositories WHERE token_id=? ORDER BY repository_id", t.repository_ids);
    return t;
}
}

void Store::InsertServiceAccount(const ServiceAccount& a) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "INSERT INTO iam_service_accounts(id,name,description,active,created_at) VALUES(?,?,?,?,?)");
        q.Bind(1,a.id); q.Bind(2,a.name); q.Bind(3,a.description); q.Bind(4,std::int64_t(a.active)); q.Bind(5,a.created_at); q.Step();
    });
}
std::optional<ServiceAccount> Store::FindServiceAccount(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<ServiceAccount> {
        platform::Statement q(db, "SELECT id,name,description,active,created_at,version FROM iam_service_accounts WHERE id=?");
        q.Bind(1,id);
        if (q.Step()) return ReadAccount(q);
        return std::nullopt;
    });
}
std::vector<ServiceAccount> Store::ListServiceAccounts(const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "SELECT id,name,description,active,created_at,version FROM iam_service_accounts WHERE id>? ORDER BY id LIMIT ?");
        q.Bind(1,after); q.Bind(2,std::int64_t(count));
        std::vector<ServiceAccount> result;
        while (q.Step()) result.push_back(ReadAccount(q));
        return result;
    });
}
void Store::UpdateServiceAccount(const ServiceAccount& a) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "UPDATE iam_service_accounts SET name=?,description=?,active=?,version=? WHERE id=?");
        q.Bind(1,a.name); q.Bind(2,a.description); q.Bind(3,std::int64_t(a.active));
        q.Bind(4,a.version); q.Bind(5,a.id); q.Step();
    });
}
bool Store::PurgeServiceAccount(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM iam_service_accounts WHERE id=? AND active=0");
        query.Bind(1, id);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::RevokeAllAgentTokens(const std::string& account_id, std::int64_t now) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "UPDATE iam_agent_tokens SET revoked_at=? WHERE service_account_id=? AND revoked_at=0");
        q.Bind(1,now); q.Bind(2,account_id); q.Step();
    });
}
void Store::InsertAgentToken(const AgentToken& t, const std::string& digest) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "INSERT INTO iam_agent_tokens(id,service_account_id,name,token_hash,expires_at,created_at) VALUES(?,?,?,?,?,?)");
        q.Bind(1,t.id); q.Bind(2,t.service_account_id); q.Bind(3,t.name); q.Bind(4,digest); q.Bind(5,t.expires_at); q.Bind(6,t.created_at); q.Step();
        const auto insert = [&](const char* sql, const std::vector<std::string>& values) {
            for (const auto& value : values) {
                platform::Statement item(db,sql); item.Bind(1,t.id); item.Bind(2,value); item.Step();
            }
        };
        insert("INSERT INTO iam_agent_token_scopes VALUES(?,?)",t.scopes);
        insert("INSERT INTO iam_agent_token_projects VALUES(?,?)",t.project_ids);
        insert("INSERT INTO iam_agent_token_repositories VALUES(?,?)",t.repository_ids);
    });
}
std::optional<AgentToken> Store::FindAgentToken(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<AgentToken> {
        platform::Statement q(db, "SELECT id,service_account_id,name,expires_at,revoked_at,created_at FROM iam_agent_tokens WHERE id=?");
        q.Bind(1,id);
        if (q.Step()) return ReadToken(db,q);
        return std::nullopt;
    });
}
std::optional<AgentToken> Store::AuthenticateAgentToken(const std::string& digest, std::int64_t now) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<AgentToken> {
        platform::Statement q(db, "SELECT t.id,t.service_account_id,t.name,t.expires_at,t.revoked_at,t.created_at FROM iam_agent_tokens t JOIN iam_service_accounts a ON a.id=t.service_account_id WHERE t.token_hash=? AND (t.expires_at=0 OR t.expires_at>?) AND t.revoked_at=0 AND a.active=1");
        q.Bind(1,digest); q.Bind(2,now);
        if (q.Step()) return ReadToken(db,q);
        return std::nullopt;
    });
}
std::vector<AgentToken> Store::ListAgentTokens(const std::string& account_id, const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "SELECT id,service_account_id,name,expires_at,revoked_at,created_at FROM iam_agent_tokens WHERE service_account_id=? AND id>? ORDER BY id LIMIT ?");
        q.Bind(1,account_id); q.Bind(2,after); q.Bind(3,std::int64_t(count));
        std::vector<AgentToken> result;
        while (q.Step()) result.push_back(ReadToken(db,q));
        return result;
    });
}
void Store::RevokeAgentToken(const std::string& id, std::int64_t now) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "UPDATE iam_agent_tokens SET revoked_at=? WHERE id=? AND revoked_at=0");
        q.Bind(1,now); q.Bind(2,id); q.Step();
    });
}
std::vector<std::string> Store::ServiceAccountCapabilities(const std::string& id, const std::string& project_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement q(db, "SELECT g.role FROM iam_grants g JOIN iam_service_accounts a ON a.id=g.subject_id WHERE g.subject_type='service_account' AND g.subject_id=? AND a.active=1 AND g.resource_type='project' AND g.resource_id=?");
        q.Bind(1,id); q.Bind(2,project_id);
        std::set<std::string> roles;
        while (q.Step()) roles.insert(q.Text(0));
        if (roles.empty()) return std::vector<std::string>{};
        std::set<std::string> actions{"project.read", "repository.read", "job.read", "artifact.read", "attachment.read"};
        if (roles.count("developer") != 0 || roles.count("maintainer") != 0) {
            actions.insert({"repository.write", "job.run", "job.cancel", "attachment.write"});
        }
        if (roles.count("maintainer") != 0) {
            actions.insert("repository.refs.manage");
        }
        return std::vector<std::string>(actions.begin(), actions.end());
    });
}
} // namespace hub::identity
