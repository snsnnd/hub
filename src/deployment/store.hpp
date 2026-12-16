#pragma once

#include "contracts/models.hpp"
#include "platform/database.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::deployment {

// Persistence for environments, immutable releases and deployments.
// Actors are stored as raw kind/id TEXT columns: service accounts remain
// representable even though the HTTP surface is human-only for now.
class Store {
public:
    explicit Store(platform::Database& database) : database_(database) {}

    void InsertEnvironment(const Environment& environment);
    std::optional<Environment> FindEnvironment(const std::string& id);
    std::optional<Environment> FindEnvironmentBySlug(const std::string& project_id,
                                                     const std::string& slug);
    std::vector<Environment> ListEnvironments(const std::string& project_id,
                                              const std::string& after, int count,
                                              const std::string& q = "");
    bool UpdateEnvironment(const Environment& environment, std::int64_t expected_version);
    bool DeleteEnvironment(const std::string& id, std::int64_t expected_version);
    int CountActiveDeployments(const std::string& environment_id);

    void InsertRelease(const Release& release);
    std::optional<Release> FindRelease(const std::string& id);
    std::optional<Release> FindReleaseByLabel(const std::string& repository_id,
                                              const std::string& version_label);
    std::vector<Release> ListReleases(const std::string& repository_id,
                                      const std::string& after, int count);
    std::vector<ReleaseArtifact> ListReleaseArtifacts(const std::string& release_id);

    void InsertDeployment(const Deployment& deployment);
    std::optional<Deployment> FindDeployment(const std::string& id);
    std::optional<Deployment> FindDeploymentByJob(const std::string& job_id);
    std::vector<Deployment> ListDeployments(const std::string& environment_id,
                                            const std::string& after, int count);
    bool UpdateDeployment(const Deployment& deployment, std::int64_t expected_version);
    void AppendDeploymentEvent(const std::string& deployment_id, const std::string& type,
                               const std::string& message, std::int64_t now);
    std::vector<DeploymentEvent> ListDeploymentEvents(const std::string& deployment_id);

private:
    platform::Database& database_;
};

} // namespace hub::deployment
