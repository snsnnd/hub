#pragma once

#include "app/application.hpp"
#include "attachment/object_store.hpp"
#include "automation/store.hpp"
#include "attachment/store.hpp"
#include "contracts/error.hpp"
#include "deployment/store.hpp"
#include "identity_access/store.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"
#include "platform/instance_lock.hpp"
#include "project/store.hpp"
#include "repository/store.hpp"
#include "ssh/certificate.hpp"
#include "ssh/store.hpp"

#include <utility>

namespace hub {

// Internal credential result. Agent identities are never represented as User.
struct Principal {
    std::optional<User> human;
    std::optional<AgentToken> agent;
    std::string ActorId() const { return human ? human->id : "service_account:" + agent->service_account_id; }
};

// Private implementation shared by the separately compiled Application domains.
// Keep the stores on one database and preserve member construction/destruction order.
struct Application::Impl {
    std::filesystem::path data_dir;
    platform::InstanceLock instance_lock;
    platform::Database database;
    identity::Store identities;
    project::Store projects;
    repository::Store repositories;
    repository::GitService git;
    knowledge::KnowledgeIndex knowledge_index;
    attachment::Store attachments;
    attachment::ObjectStore objects;
    automation::Store jobs;
    deployment::Store deployments;
    ssh::Store ssh;
    std::unique_ptr<ssh::CertificateAuthority> ssh_ca;
    std::filesystem::path hook_executable;
    std::string dummy_hash;

    Impl(const std::filesystem::path& path, const std::filesystem::path& hook,
         const knowledge::Options& knowledge_options, const std::filesystem::path& ssh_ca_key);

    int PurgeExpiredAttachments(std::int64_t cutoff);
    void PurgeRepositoryData(const Repository& repository);
    Principal AuthenticatePrincipal(const std::string& token);
    std::vector<std::string> Capabilities(const Principal& principal, const std::string& project_id);
    void RequireAccess(const Principal& principal, const std::string& project_id,
                       const std::string& action = "project.read");
    bool CanReadRepository(const Principal& principal, const Repository& repository);
    bool CanRepositoryAction(const Principal& principal, const Repository& repository,
                             const std::string& action);
    void RequireRepositoryAccess(const Principal& principal, const Repository& repository);
    void RequireAttachmentAccess(const Principal& principal, const Repository& repository,
                                 const std::string& action);
    void RequireJobAccess(const Principal& principal, const Repository& repository,
                          const std::string& action);
    void RequireHumanProjectManage(const Principal& principal, const std::string& project_id);
    User Authenticate(const std::string& token);
    JobRunner AuthenticateRunner(const std::string& token);
    User RequireAdmin(const std::string& token);
    User ExistingUser(const std::string& id);
    Team ExistingTeam(const std::string& id);
    std::vector<std::string> Capabilities(const User& user, const std::string& project_id);
    void RequireAccess(const User& user, const std::string& project_id,
                       const std::string& action = "project.read");
    void CheckOwners(const std::vector<std::string>& resources);
    void IdentityEvent(const std::string& type, const std::string& id, std::int64_t version,
                       const User& actor);
    void SaveUser(User& user, const User& actor, const std::string& event);
    void Event(const std::string& type, const Project& project, const User& actor);
};

namespace app_detail {

void Invalid(const std::string& message);
bool IsHex(char c);
void ValidateId(std::string_view id);
void ValidateSlug(std::string_view slug);
void ValidateName(std::string_view name);
void ValidateDescription(std::string_view description);
void ValidateVersion(std::int64_t version);
void MatchVersion(std::int64_t current, std::int64_t expected);
std::string ValidateOid(std::string_view oid);
std::string ListCursor(int limit, const std::optional<std::string>& cursor);

template<typename T>
Page<T> MakePage(std::vector<T> items, int limit) {
    Page<T> page;
    if (items.size() > static_cast<std::size_t>(limit)) {
        items.resize(static_cast<std::size_t>(limit));
        page.next_cursor = items.back().id;
    }
    page.items = std::move(items);
    return page;
}

} // namespace app_detail
} // namespace hub
