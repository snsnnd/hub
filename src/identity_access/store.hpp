#pragma once

#include "contracts/models.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::platform { class Database; }

namespace hub::identity {

struct Credentials {
    User user;
    std::string password_hash;
    bool active{};
};

class Store {
public:
    explicit Store(platform::Database& database);
    void InsertServiceAccount(const ServiceAccount& account);
    std::optional<ServiceAccount> FindServiceAccount(const std::string& id);
    std::vector<ServiceAccount> ListServiceAccounts(const std::string& after, int count);
    void UpdateServiceAccount(const ServiceAccount& account);
    bool PurgeServiceAccount(const std::string& id);
    void RevokeAllAgentTokens(const std::string& account_id, std::int64_t now);
    void InsertAgentToken(const AgentToken& token, const std::string& digest);
    std::optional<AgentToken> FindAgentToken(const std::string& id);
    std::optional<AgentToken> AuthenticateAgentToken(const std::string& digest, std::int64_t now);
    std::vector<AgentToken> ListAgentTokens(const std::string& account_id, const std::string& after, int count);
    void RevokeAgentToken(const std::string& id, std::int64_t now);
    std::vector<std::string> ServiceAccountCapabilities(const std::string& id, const std::string& project_id);
    bool HasAdmin();
    bool HasUsers();
    std::optional<Credentials> FindCredentials(const std::string& username);
    std::optional<Credentials> CredentialsById(const std::string& id);
    std::optional<User> FindUser(const std::string& id);
    std::vector<User> ListUsers(const std::string& after, int count, const std::string& q = "", bool include_deleted = false);
    void InsertUser(const User& user, const std::string& password_hash);
    void UpdateUser(const User& user);
    void SetPassword(const std::string& id, const std::string& hash);
    void AddSession(const std::string& digest, const std::string& user_id,
                    std::int64_t expires_at);
    std::optional<User> SessionUser(const std::string& digest, std::int64_t now);
    void DeleteSession(const std::string& digest);
    void DeleteSessions(const std::string& user_id);
    void DeleteUserRelations(const std::string& user_id);
    bool RestoreUser(const std::string& id, std::int64_t expected_version);
    bool PurgeUser(const std::string& id);
    void InsertTeam(const Team& team);
    std::optional<Team> FindTeam(const std::string& id);
    std::vector<Team> ListTeams(const std::string& after, int count, const std::string& q = "");
    void UpdateTeam(const Team& team);
    void DeleteTeam(const std::string& id);
    std::vector<User> ListMembers(const std::string& team_id, const std::string& after, int count);
    void SetMember(const std::string& team_id, const std::string& user_id, bool present);
    void InsertGrant(const Grant& grant);
    std::optional<Grant> FindGrant(const std::string& id);
    std::vector<Grant> ListGrants(const std::string& project_id, const std::string& after, int count);
    void DeleteGrant(const std::string& id);
    void GrantOwner(const std::string& user_id, const std::string& project_id);
    std::vector<std::string> Capabilities(const std::string& user_id, const std::string& project_id);
    bool HasActiveOwner(const std::string& project_id);
    std::vector<std::string> OwnerResources(const std::string& subject_type, const std::string& subject_id);

private:
    platform::Database& database_;
};

}
