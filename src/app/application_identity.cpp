#include "app/application_internal.hpp"
#include "platform/observability.hpp"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace hub {

using namespace app_detail;

namespace {

struct LoginFailures {
    std::int64_t window_started{};
    int count{};
};
std::mutex login_failures_mutex;
std::unordered_map<std::string, LoginFailures> login_failures;
constexpr std::int64_t kLoginWindowMs = 60 * 1000;
constexpr int kLoginFailureLimit = 5;

bool LoginRateLimited(const std::string& username, std::int64_t now) {
    std::lock_guard lock(login_failures_mutex);
    const auto it = login_failures.find(username);
    if (it == login_failures.end()) return false;
    if (now - it->second.window_started >= kLoginWindowMs) {
        login_failures.erase(it);
        return false;
    }
    return it->second.count >= kLoginFailureLimit;
}

void RecordLoginFailure(const std::string& username, std::int64_t now) {
    std::lock_guard lock(login_failures_mutex);
    auto& failure = login_failures[username];
    if (now - failure.window_started >= kLoginWindowMs) {
        failure.window_started = now;
        failure.count = 0;
    }
    ++failure.count;
}

void ClearLoginFailures(const std::string& username) {
    std::lock_guard lock(login_failures_mutex);
    login_failures.erase(username);
}

void ValidateUsername(std::string_view name) {
    if (name.size() < 3 || name.size() > 64) Invalid("Username must be 3 to 64 ASCII characters");
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
            Invalid("Invalid username");
        }
    }
}

void ValidatePassword(std::string_view password) {
    if (password.size() < 12 || password.size() > 1024) {
        Invalid("Password must be 12 to 1024 bytes");
    }
}

} // namespace

User Application::Impl::Authenticate(const std::string& token) {
    if (token.rfind("hub_agent_", 0) == 0) {
        throw ApiError(403, "PERMISSION_DENIED", "Agent credentials are read-only");
    }
    if (token.rfind("hub_runner_", 0) == 0) {
        throw ApiError(403, "PERMISSION_DENIED", "Runner credentials cannot use user APIs");
    }
    if (token.size() != 64 || !std::all_of(token.begin(), token.end(), IsHex)) {
        throw ApiError(401, "UNAUTHENTICATED", "Authentication required");
    }
    const auto user = identities.SessionUser(platform::TokenDigest(token), platform::NowMs());
    if (!user) throw ApiError(401, "UNAUTHENTICATED", "Authentication required");
    platform::CurrentRequestContext().actor_id = user->id;
    return *user;
}

User Application::Impl::RequireAdmin(const std::string& token) {
    const auto actor = Authenticate(token);
    if (!actor.is_admin) throw ApiError(403, "PERMISSION_DENIED", "Administrator permission required");
    return actor;
}

User Application::Impl::ExistingUser(const std::string& id) {
    const auto user = identities.FindUser(id);
    if (!user || user->deleted) throw ApiError(404, "NOT_FOUND", "User not found");
    return *user;
}

Team Application::Impl::ExistingTeam(const std::string& id) {
    const auto team = identities.FindTeam(id);
    if (!team) throw ApiError(404, "NOT_FOUND", "Team not found");
    return *team;
}

std::vector<std::string> Application::Impl::Capabilities(const User& user, const std::string& project_id) {
    if (user.is_admin) {
        return {"project.manage", "project.members.manage", "project.read",
                "repository.read", "repository.write",
                "repository.create", "repository.refs.manage"};
    }
    return identities.Capabilities(user.id, project_id);
}

void Application::Impl::RequireAccess(const User& user, const std::string& project_id,
                   const std::string& action) {
    const auto actions = Capabilities(user, project_id);
    if (std::find(actions.begin(), actions.end(), action) == actions.end()) {
        throw ApiError(404, "NOT_FOUND", "Project not found");
    }
}

void Application::Impl::CheckOwners(const std::vector<std::string>& resources) {
    for (const auto& id : resources) {
        if (!identities.HasActiveOwner(id)) {
            throw ApiError(409, "LAST_OWNER", "Transfer ownership before removing the last active Owner");
        }
    }
}

void Application::Impl::IdentityEvent(const std::string& type, const std::string& id, std::int64_t version,
                   const User& actor) {
    database.AppendEvent({platform::NewId(), type, id, version, actor.id, platform::NowMs(), "{}"});
}

void Application::Impl::SaveUser(User& user, const User& actor, const std::string& event) {
    ++user.version;
    identities.UpdateUser(user);
    if (!identities.HasAdmin()) throw ApiError(409, "LAST_ADMIN", "At least one active administrator is required");
    identities.DeleteSessions(user.id);
    IdentityEvent(event, user.id, user.version, actor);
}

User Application::InitializeAdmin(const std::string& username, const std::string& password) {
    ValidateUsername(username);
    ValidatePassword(password);
    const auto hash = platform::HashPassword(password);
    User admin{platform::NewId(), username, true, platform::NowMs()};
    impl_->database.Transaction([&] {
        if (impl_->identities.HasUsers()) {
            throw ApiError(409, "ALREADY_INITIALIZED", "The instance is already initialized");
        }
        impl_->identities.InsertUser(admin, hash);
        impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
            admin.id, "AdminInitialized", "success", admin.id, platform::NowMs()});
    });
    return admin;
}

LoginResponse Application::Login(const std::string& username, const std::string& password) {
    if (username.empty() || username.size() > 64 || password.empty() || password.size() > 1024) {
        Invalid("Invalid login input");
    }
    const auto now = platform::NowMs();
    if (LoginRateLimited(username, now)) {
        throw ApiError(429, "AUTH_RATE_LIMITED", "Too many failed login attempts; try again later");
    }
    const auto credentials = impl_->identities.FindCredentials(username);
    const auto& hash = credentials ? credentials->password_hash : impl_->dummy_hash;
    const bool valid = platform::VerifyPassword(password, hash);
    if (!credentials || !credentials->active || !valid) {
        RecordLoginFailure(username, now);
        try {
            impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
                "", "Login", "denied", "session", platform::NowMs()});
        } catch (...) { platform::LogEvent("error", "audit.write_failed"); }
        throw ApiError(401, "UNAUTHENTICATED", "Invalid username or password");
    }
    LoginResponse response{platform::NewToken(), platform::NowMs() + 8 * 60 * 60 * 1000,
                           credentials->user};
    impl_->database.Transaction([&] {
        const auto current = impl_->identities.CredentialsById(response.user.id);
        if (!current || !current->active || current->user.version != credentials->user.version ||
            current->password_hash != credentials->password_hash || current->user.username != username) {
            throw ApiError(401, "UNAUTHENTICATED", "Invalid username or password");
        }
        response.user = current->user;
        impl_->identities.AddSession(platform::TokenDigest(response.access_token),
                                    response.user.id, response.expires_at);
        impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
            response.user.id, "Login", "success", "session", platform::NowMs()});
    });
    platform::CurrentRequestContext().actor_id = response.user.id;
    ClearLoginFailures(username);
    return response;
}

User Application::Authenticate(const std::string& token) { return impl_->Authenticate(token); }

void Application::Logout(const std::string& token) {
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->identities.DeleteSession(platform::TokenDigest(token));
        impl_->database.AppendAudit({0, platform::NewId(), platform::CurrentRequestContext().request_id,
            actor.id, "Logout", "success", "session", platform::NowMs()});
    });
}

User Application::CreateUser(const std::string& token, const std::string& username,
                             const std::string& password) {
    impl_->RequireAdmin(token);
    ValidateUsername(username);
    ValidatePassword(password);
    const auto hash = platform::HashPassword(password);
    User user{platform::NewId(), username, false, platform::NowMs()};
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        impl_->identities.InsertUser(user, hash);
        impl_->IdentityEvent("UserCreated", user.id, user.version, actor);
    });
    return user;
}

Page<User> Application::ListUsers(const std::string& token, int limit,
                                 const std::optional<std::string>& cursor,
                                 const std::string& q, bool include_deleted) {
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return MakePage(impl_->identities.ListUsers(after, limit + 1, q, include_deleted), limit);
    });
}

User Application::GetUser(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        const auto user = impl_->identities.FindUser(id);
        if (!user) throw ApiError(404, "NOT_FOUND", "User not found");
        return *user;
    });
}

User Application::UpdateUser(const std::string& token, const std::string& id, std::int64_t version,
                             const std::optional<std::string>& username,
                             const std::optional<bool>& is_admin, const std::optional<bool>& active) {
    ValidateId(id);
    ValidateVersion(version);
    if (!username && !is_admin && !active) Invalid("Provide at least one user field");
    if (username) ValidateUsername(*username);
    User user;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        user = impl_->ExistingUser(id);
        MatchVersion(user.version, version);
        const auto owned = impl_->identities.OwnerResources("user", id);
        if (username) user.username = *username;
        if (is_admin) user.is_admin = *is_admin;
        if (active) user.active = *active;
        impl_->SaveUser(user, actor, "UserChanged");
        impl_->CheckOwners(owned);
    });
    return user;
}

void Application::DeleteUser(const std::string& token, const std::string& id, std::int64_t version) {
    ValidateId(id);
    ValidateVersion(version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        auto user = impl_->ExistingUser(id);
        MatchVersion(user.version, version);
        const auto owned = impl_->identities.OwnerResources("user", id);
        user.active = false;
        user.deleted = true;
        user.is_admin = false;
        impl_->SaveUser(user, actor, "UserDeleted");
        impl_->identities.DeleteUserRelations(id);
        impl_->identities.SetPassword(id, "");
        impl_->CheckOwners(owned);
    });
}

User Application::RestoreUser(const std::string& token, const std::string& id, std::int64_t version) {
    ValidateId(id);
    ValidateVersion(version);
    User restored;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto current = impl_->identities.FindUser(id);
        if (!current || !current->deleted) throw ApiError(404, "NOT_FOUND", "Deleted user not found");
        MatchVersion(current->version, version);
        restored = *current;
        restored.deleted = false;
        restored.active = false;
        ++restored.version;
        if (!impl_->identities.RestoreUser(id, version)) {
            throw ApiError(409, "VERSION_CONFLICT", "User changed; read the latest version");
        }
        impl_->IdentityEvent("UserRestored", id, restored.version, actor);
    });
    return restored;
}

void Application::PurgeUser(const std::string& token, const std::string& id) {
    ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto current = impl_->identities.FindUser(id);
        if (!current || !current->deleted) throw ApiError(404, "NOT_FOUND", "Deleted user not found");
        if (!impl_->identities.PurgeUser(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "User changed; read the latest version");
        }
        impl_->IdentityEvent("UserPurged", id, current->version + 1, actor);
    });
}

void Application::ChangePassword(const std::string& token, const std::string& current_password,
                                 const std::string& new_password) {
    const auto actor = impl_->Authenticate(token);
    if (current_password.empty() || current_password.size() > 1024) Invalid("Invalid current password");
    ValidatePassword(new_password);
    const auto credentials = impl_->identities.CredentialsById(actor.id);
    if (!credentials || !credentials->active ||
        !platform::VerifyPassword(current_password, credentials->password_hash)) {
        throw ApiError(401, "UNAUTHENTICATED", "Invalid current password");
    }
    const auto hash = platform::HashPassword(new_password);
    impl_->database.Transaction([&] {
        auto current = impl_->Authenticate(token);
        MatchVersion(current.version, credentials->user.version);
        impl_->identities.SetPassword(current.id, hash);
        impl_->SaveUser(current, current, "PasswordChanged");
    });
}

User Application::ResetPassword(const std::string& token, const std::string& id,
                                std::int64_t version, const std::string& password) {
    impl_->RequireAdmin(token);
    ValidateId(id);
    ValidateVersion(version);
    ValidatePassword(password);
    const auto hash = platform::HashPassword(password);
    User user;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        user = impl_->ExistingUser(id);
        MatchVersion(user.version, version);
        impl_->identities.SetPassword(id, hash);
        impl_->SaveUser(user, actor, "PasswordReset");
    });
    return user;
}

User Application::RevokeSessions(const std::string& token, const std::string& id, std::int64_t version) {
    ValidateId(id);
    ValidateVersion(version);
    User user;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        user = impl_->ExistingUser(id);
        MatchVersion(user.version, version);
        impl_->SaveUser(user, actor, "SessionsRevoked");
    });
    return user;
}

Team Application::CreateTeam(const std::string& token, const std::string& name, const std::string& description) {
    ValidateName(name);
    ValidateDescription(description);
    Team team{platform::NewId(), name, description, 1, platform::NowMs()};
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        impl_->identities.InsertTeam(team);
        impl_->IdentityEvent("TeamCreated", team.id, team.version, actor);
    });
    return team;
}

Page<Team> Application::ListTeams(const std::string& token, int limit,
                                 const std::optional<std::string>& cursor,
                                 const std::string& q) {
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return MakePage(impl_->identities.ListTeams(after, limit + 1, q), limit);
    });
}

Team Application::GetTeam(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return impl_->ExistingTeam(id);
    });
}

Team Application::UpdateTeam(const std::string& token, const std::string& id, std::int64_t version,
                             const std::optional<std::string>& name, const std::optional<std::string>& description) {
    ValidateId(id);
    ValidateVersion(version);
    if (!name && !description) Invalid("Provide at least one team field");
    if (name) ValidateName(*name);
    if (description) ValidateDescription(*description);
    Team team;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        team = impl_->ExistingTeam(id);
        MatchVersion(team.version, version);
        if (name) team.name = *name;
        if (description) team.description = *description;
        ++team.version;
        impl_->identities.UpdateTeam(team);
        impl_->IdentityEvent("TeamChanged", team.id, team.version, actor);
    });
    return team;
}

void Application::DeleteTeam(const std::string& token, const std::string& id, std::int64_t version) {
    ValidateId(id);
    ValidateVersion(version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto team = impl_->ExistingTeam(id);
        MatchVersion(team.version, version);
        const auto owned = impl_->identities.OwnerResources("team", id);
        impl_->identities.DeleteTeam(id);
        impl_->CheckOwners(owned);
        impl_->IdentityEvent("TeamDeleted", id, team.version + 1, actor);
    });
}

Page<User> Application::ListTeamMembers(const std::string& token, const std::string& id,
                                       int limit, const std::optional<std::string>& cursor) {
    ValidateId(id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        impl_->ExistingTeam(id);
        return MakePage(impl_->identities.ListMembers(id, after, limit + 1), limit);
    });
}

Team Application::SetTeamMember(const std::string& token, const std::string& id, const std::string& user_id,
                                std::int64_t version, bool present) {
    ValidateId(id);
    ValidateId(user_id);
    ValidateVersion(version);
    Team team;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        team = impl_->ExistingTeam(id);
        MatchVersion(team.version, version);
        const auto user = impl_->ExistingUser(user_id);
        if (present && !user.active) throw ApiError(404, "NOT_FOUND", "Active user not found");
        const auto owned = impl_->identities.OwnerResources("team", id);
        impl_->identities.SetMember(id, user_id, present);
        impl_->CheckOwners(owned);
        ++team.version;
        impl_->identities.UpdateTeam(team);
        impl_->IdentityEvent("MembershipChanged", id, team.version, actor);
    });
    return team;
}

Grant Application::CreateGrant(const std::string& token, const std::string& project_id,
                               const std::string& subject_type, const std::string& subject_id,
                               const std::string& role) {
    ValidateId(project_id);
    ValidateId(subject_id);
    if (subject_type != "user" && subject_type != "team" && subject_type != "service_account") Invalid("Invalid subject type");
    if (subject_type == "service_account" && role == "owner")
        Invalid("Service accounts cannot be owners");
    if (role != "owner" && role != "maintainer" && role != "developer" && role != "reporter" && role != "viewer") {
        Invalid("Invalid project role");
    }
    Grant grant{platform::NewId(), subject_type, subject_id, "project", project_id, role, 1, platform::NowMs()};
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, project_id, "project.members.manage");
        if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");
        if (subject_type == "team") {
            impl_->ExistingTeam(subject_id);
        } else if (subject_type == "service_account") {
            const auto account = impl_->identities.FindServiceAccount(subject_id);
            if (!account || !account->active) {
                throw ApiError(404, "NOT_FOUND", "Active service account not found");
            }
        } else if (!impl_->ExistingUser(subject_id).active) {
            throw ApiError(404, "NOT_FOUND", "Active user not found");
        }
        impl_->identities.InsertGrant(grant);
        impl_->IdentityEvent("GrantCreated", grant.id, grant.version, actor);
    });
    return grant;
}

Page<Grant> Application::ListGrants(const std::string& token, const std::string& project_id,
                                   int limit, const std::optional<std::string>& cursor) {
    ValidateId(project_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->Authenticate(token);
        impl_->RequireAccess(actor, project_id, "project.members.manage");
        if (!impl_->projects.Find(project_id)) throw ApiError(404, "NOT_FOUND", "Project not found");
        return MakePage(impl_->identities.ListGrants(project_id, after, limit + 1), limit);
    });
}

void Application::DeleteGrant(const std::string& token, const std::string& id, std::int64_t version) {
    ValidateId(id);
    ValidateVersion(version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->Authenticate(token);
        const auto grant = impl_->identities.FindGrant(id);
        if (!grant) throw ApiError(404, "NOT_FOUND", "Grant not found");
        impl_->RequireAccess(actor, grant->resource_id, "project.members.manage");
        MatchVersion(grant->version, version);
        impl_->identities.DeleteGrant(id);
        impl_->CheckOwners({grant->resource_id});
        impl_->IdentityEvent("GrantDeleted", id, grant->version + 1, actor);
    });
}

} // namespace hub
