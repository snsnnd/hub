#include "app/application_internal.hpp"
#include "platform/observability.hpp"

#include <algorithm>
#include <set>

namespace hub {
using namespace app_detail;
namespace {
bool Contains(const std::vector<std::string>& values, const std::string& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}
void Unique(const std::vector<std::string>& values) {
    if (values.size() > 200 || std::set<std::string>(values.begin(),values.end()).size() != values.size())
        Invalid("Lists must contain at most 200 unique entries");
}
}

Principal Application::Impl::AuthenticatePrincipal(const std::string& token) {
    if (token.rfind("hub_agent_",0) != 0) return {Authenticate(token), std::nullopt};
    const auto secret = token.substr(10);
    if (secret.size() != 64 || !std::all_of(secret.begin(),secret.end(),IsHex))
        throw ApiError(401,"UNAUTHENTICATED","Authentication required");
    const auto agent = identities.AuthenticateAgentToken(platform::TokenDigest(token),platform::NowMs());
    if (!agent) throw ApiError(401,"UNAUTHENTICATED","Authentication required");
    Principal principal{std::nullopt,agent};
    platform::CurrentRequestContext().actor_id = principal.ActorId();
    return principal;
}
std::vector<std::string> Application::Impl::Capabilities(const Principal& p, const std::string& project_id) {
    if (p.human) return Capabilities(*p.human,project_id);
    const auto& t = *p.agent;
    const auto project = projects.Find(project_id);
    if (!project || project->state != "active") return {};
    const auto granted = identities.ServiceAccountCapabilities(t.service_account_id,project_id);
    std::vector<std::string> result;
    for (const auto& scope : t.scopes) {
        // Project restrictions grant the selected scopes to every repository in the project.
        // Repository restrictions grant repository-scoped actions only to that repository.
        const bool project_resource = Contains(t.project_ids,project_id);
        const bool repository_resource = std::any_of(t.repository_ids.begin(),t.repository_ids.end(),[&](const auto& id) {
            const auto r = repositories.Find(id);
            return r && r->project_id == project_id && r->state != "provisioning";
        });
        const bool resource = scope == "project.read"
            ? project_resource
            : ((scope == "repository.read" || scope == "job.read" || scope == "artifact.read" ||
                       scope == "attachment.read")
                   ? (project_resource || repository_resource) : repository_resource);
        if (resource && Contains(granted,scope)) result.push_back(scope);
    }
    return result;
}
void Application::Impl::RequireAccess(const Principal& p, const std::string& id, const std::string& action) {
    if (!Contains(Capabilities(p,id),action)) throw ApiError(404,"NOT_FOUND","Project not found");
}
bool Application::Impl::CanReadRepository(const Principal& p, const Repository& r) {
    if (r.state == "provisioning") return false;
    if (!Contains(Capabilities(p,r.project_id),"repository.read")) return false;
    if (!p.agent) return true;
    return Contains(p.agent->project_ids,r.project_id) || Contains(p.agent->repository_ids,r.id);
}

bool Application::Impl::CanRepositoryAction(const Principal& p, const Repository& r,
                                             const std::string& action) {
    if (r.state == "provisioning") return false;
    if (!Contains(Capabilities(p,r.project_id),action)) return false;
    if (!p.agent) return true;
    if (action == "repository.write" || action == "repository.refs.manage" ||
        action == "job.run" || action == "job.cancel" || action == "attachment.write") {
        return Contains(p.agent->repository_ids,r.id);
    }
    return Contains(p.agent->project_ids,r.project_id) || Contains(p.agent->repository_ids,r.id);
}

void Application::Impl::RequireRepositoryAccess(const Principal& p, const Repository& r) {
    if (!CanReadRepository(p,r)) throw ApiError(404,"NOT_FOUND","Repository not found");
}

ServiceAccount Application::CreateServiceAccount(const std::string& token, const std::string& name, const std::string& description) {
    ValidateName(name); ValidateDescription(description);
    ServiceAccount account{platform::NewId(),name,description,true,platform::NowMs()};
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        impl_->identities.InsertServiceAccount(account);
        impl_->IdentityEvent("ServiceAccountCreated",account.id,1,actor);
    });
    return account;
}
Page<ServiceAccount> Application::ListServiceAccounts(const std::string& token, int limit, const std::optional<std::string>& cursor) {
    const auto after = ListCursor(limit,cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return MakePage(impl_->identities.ListServiceAccounts(after,limit+1),limit);
    });
}
ServiceAccount Application::GetServiceAccount(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        const auto account = impl_->identities.FindServiceAccount(id);
        if (!account) throw ApiError(404,"NOT_FOUND","Service account not found");
        return *account;
    });
}
ServiceAccount Application::UpdateServiceAccount(const std::string& token, const std::string& id,
    std::int64_t version, const std::optional<std::string>& name,
    const std::optional<std::string>& description, const std::optional<bool>& active) {
    ValidateId(id); ValidateVersion(version);
    if (!name && !description && !active) Invalid("Provide at least one service account field");
    if (name) ValidateName(*name);
    if (description) ValidateDescription(*description);
    ServiceAccount account;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->identities.FindServiceAccount(id);
        if (!existing) throw ApiError(404,"NOT_FOUND","Service account not found");
        account = *existing;
        MatchVersion(account.version,version);
        if (name) account.name = *name;
        if (description) account.description = *description;
        if (active) account.active = *active;
        ++account.version;
        impl_->identities.UpdateServiceAccount(account);
        if (!account.active) impl_->identities.RevokeAllAgentTokens(id,platform::NowMs());
        impl_->IdentityEvent("ServiceAccountChanged",id,account.version,actor);
    });
    return account;
}
ServiceAccount Application::RestoreServiceAccount(const std::string& token, const std::string& id,
    std::int64_t version) {
    ValidateId(id); ValidateVersion(version);
    return UpdateServiceAccount(token, id, version, std::nullopt, std::nullopt, std::optional<bool>(true));
}
void Application::PurgeServiceAccount(const std::string& token, const std::string& id) {
    ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->identities.FindServiceAccount(id);
        if (!existing || existing->active) throw ApiError(404, "NOT_FOUND", "Disabled service account not found");
        impl_->identities.RevokeAllAgentTokens(id, platform::NowMs());
        if (!impl_->identities.PurgeServiceAccount(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "Service account changed; read the latest version");
        }
        impl_->IdentityEvent("ServiceAccountPurged", id, existing->version + 1, actor);
    });
}
ServiceAccount Application::RevokeAllAgentTokens(const std::string& token, const std::string& id,
    std::int64_t version) {
    ValidateId(id); ValidateVersion(version);
    ServiceAccount account;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->identities.FindServiceAccount(id);
        if (!existing) throw ApiError(404,"NOT_FOUND","Service account not found");
        account = *existing;
        MatchVersion(account.version,version);
        impl_->identities.RevokeAllAgentTokens(id,platform::NowMs());
        ++account.version;
        impl_->identities.UpdateServiceAccount(account);
        impl_->IdentityEvent("AgentTokensRevoked",id,account.version,actor);
    });
    return account;
}
CreatedAgentToken Application::RotateAgentToken(const std::string& token, const std::string& account_id,
    const std::string& id, std::int64_t version) {
    ValidateId(account_id); ValidateId(id); ValidateVersion(version);
    CreatedAgentToken created;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->identities.FindServiceAccount(account_id);
        if (!existing) throw ApiError(404,"NOT_FOUND","Service account not found");
        auto account = *existing;
        MatchVersion(account.version,version);
        const auto old = impl_->identities.FindAgentToken(id);
        if (!old || old->service_account_id != account_id) throw ApiError(404,"NOT_FOUND","Token not found");
        const auto now = platform::NowMs();
        if (!account.active || old->revoked_at || (old->expires_at != 0 && old->expires_at <= now))
            throw ApiError(409,"TOKEN_NOT_ROTATABLE","Only active, unexpired tokens can be rotated");
        // Rotation replaces credentials, never expands authority or extends lifetime.
        created.token = *old;
        created.token.id = platform::NewId();
        created.token.created_at = now;
        created.access_token = "hub_agent_" + platform::NewToken();
        impl_->identities.InsertAgentToken(created.token,platform::TokenDigest(created.access_token));
        impl_->identities.RevokeAgentToken(id,now);
        ++account.version;
        created.account_version = account.version;
        impl_->identities.UpdateServiceAccount(account);
        impl_->IdentityEvent("AgentTokenRotated",id,account.version,actor);
    });
    return created;
}
CreatedAgentToken Application::CreateAgentToken(const std::string& token, const std::string& account_id,
    const std::string& name, const std::vector<std::string>& scopes, const std::vector<std::string>& project_ids,
    const std::vector<std::string>& repository_ids, std::int64_t expires_at) {
    ValidateId(account_id); ValidateName(name);
    Unique(scopes); Unique(project_ids); Unique(repository_ids);
    if (scopes.empty() || (project_ids.empty() && repository_ids.empty())) Invalid("Explicit scopes and resources are required");
    for (const auto& scope : scopes)
        if (scope != "project.read" && scope != "repository.read" &&
            scope != "repository.write" && scope != "repository.refs.manage" &&
            scope != "job.read" && scope != "job.run" && scope != "job.cancel" &&
            scope != "artifact.read" && scope != "attachment.read" && scope != "attachment.write")
            Invalid("Unsupported Agent scope");
    if (Contains(scopes,"project.read") && project_ids.empty()) Invalid("project.read requires project_ids");
    if ((Contains(scopes,"repository.write") || Contains(scopes,"repository.refs.manage") ||
         Contains(scopes,"job.run") || Contains(scopes,"job.cancel") ||
         Contains(scopes,"attachment.write")) && repository_ids.empty()) {
        Invalid("write and execution scopes require repository_ids");
    }
    if (Contains(scopes,"repository.refs.manage") && !Contains(scopes,"repository.write")) {
        Invalid("repository.refs.manage requires repository.write");
    }
    for (const auto& id : project_ids) ValidateId(id);
    for (const auto& id : repository_ids) ValidateId(id);
    CreatedAgentToken created;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto account = impl_->identities.FindServiceAccount(account_id);
        if (!account || !account->active) throw ApiError(404,"NOT_FOUND","Active service account not found");
        const auto now = platform::NowMs();
        constexpr std::int64_t max_lifetime = 365LL*24*60*60*1000;
        if (expires_at != 0 && (expires_at <= now || expires_at-now > max_lifetime)) Invalid("expires_at must be 0 (permanent) or in the future, at most 365 days");
        const auto authorized = [&](const std::string& id) {
            const auto p = impl_->projects.Find(id);
            if (!p || p->state != "active" || impl_->identities.ServiceAccountCapabilities(account_id,id).empty())
                Invalid("Resource is unavailable or not granted to the service account");
        };
        for (const auto& id : project_ids) authorized(id);
        for (const auto& id : repository_ids) {
            const auto r = impl_->repositories.Find(id);
            if (!r || r->state == "provisioning") Invalid("Repository unavailable");
            const auto granted = impl_->identities.ServiceAccountCapabilities(account_id, r->project_id);
            for (const auto& scope : scopes) {
                if ((scope == "repository.write" || scope == "repository.refs.manage" ||
                     scope == "job.run" || scope == "job.cancel" || scope == "attachment.write") &&
                    !Contains(granted, scope)) {
                    Invalid("Service account grant does not allow requested write or execution scope");
                }
            }
            authorized(r->project_id);
        }
        created.token = {platform::NewId(),account_id,name,scopes,project_ids,repository_ids,expires_at,0,now};
        created.access_token = "hub_agent_" + platform::NewToken();
        impl_->identities.InsertAgentToken(created.token,platform::TokenDigest(created.access_token));
        impl_->IdentityEvent("AgentTokenCreated",created.token.id,1,actor);
    });
    return created;
}
Page<AgentToken> Application::ListAgentTokens(const std::string& token, const std::string& account_id, int limit, const std::optional<std::string>& cursor) {
    ValidateId(account_id);
    const auto after = ListCursor(limit,cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        if (!impl_->identities.FindServiceAccount(account_id)) throw ApiError(404,"NOT_FOUND","Service account not found");
        return MakePage(impl_->identities.ListAgentTokens(account_id,after,limit+1),limit);
    });
}
void Application::RevokeAgentToken(const std::string& token, const std::string& account_id, const std::string& id) {
    ValidateId(account_id); ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto t = impl_->identities.FindAgentToken(id);
        if (!t || t->service_account_id != account_id) throw ApiError(404,"NOT_FOUND","Token not found");
        if (!t->revoked_at) {
            impl_->identities.RevokeAgentToken(id,platform::NowMs());
            impl_->IdentityEvent("AgentTokenRevoked",id,1,actor);
        }
    });
}
} // namespace hub
