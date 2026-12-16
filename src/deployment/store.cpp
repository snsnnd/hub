#include "deployment/store.hpp"
#include <cctype>

#include "platform/crypto.hpp"

#include <sqlite3.h>

namespace hub::deployment {
namespace {

Environment ReadEnvironment(platform::Statement& query) {
    Environment environment;
    environment.id = query.Text(0);
    environment.project_id = query.Text(1);
    environment.slug = query.Text(2);
    environment.name = query.Text(3);
    environment.description = query.Text(4);
    environment.state = query.Text(5);
    environment.version = query.Int64(6);
    environment.target_platform = query.Text(7);
    environment.target_labels_json = query.Text(8);
    const auto current = query.Text(9);
    if (!current.empty()) environment.current_release_id = current;
    const auto previous = query.Text(10);
    if (!previous.empty()) environment.previous_release_id = previous;
    environment.created_by_kind = query.Text(11);
    environment.created_by_id = query.Text(12);
    environment.created_at = query.Int64(13);
    return environment;
}

Release ReadRelease(platform::Statement& query) {
    Release release;
    release.id = query.Text(0);
    release.repository_id = query.Text(1);
    release.commit_oid = query.Text(2);
    release.build_job_id = query.Text(3);
    release.version_label = query.Text(4);
    release.state = query.Text(5);
    release.manifest_json = query.Text(6);
    release.created_by_kind = query.Text(7);
    release.created_by_id = query.Text(8);
    release.created_at = query.Int64(9);
    return release;
}

Deployment ReadDeployment(platform::Statement& query) {
    Deployment deployment;
    deployment.id = query.Text(0);
    deployment.environment_id = query.Text(1);
    deployment.release_id = query.Text(2);
    const auto previous = query.Text(3);
    if (!previous.empty()) deployment.previous_release_id = previous;
    deployment.action = query.Text(4);
    deployment.state = query.Text(5);
    const auto job = query.Text(6);
    if (!job.empty()) deployment.job_id = job;
    deployment.requested_by_kind = query.Text(7);
    deployment.requested_by_id = query.Text(8);
    deployment.error_code = query.Text(9);
    deployment.error_message = query.Text(10);
    deployment.version = query.Int64(11);
    deployment.created_at = query.Int64(12);
    deployment.started_at = query.Int64(13);
    deployment.finished_at = query.Int64(14);
    return deployment;
}

constexpr const char* kEnvironmentColumns =
    "id,project_id,slug,name,description,state,version,target_platform,target_labels_json,"
    "COALESCE(current_release_id,''),COALESCE(previous_release_id,''),created_by_kind,"
    "created_by_id,created_at";
constexpr const char* kReleaseColumns =
    "id,repository_id,commit_oid,build_job_id,version_label,state,manifest_json,"
    "created_by_kind,created_by_id,created_at";
constexpr const char* kDeploymentColumns =
    "id,environment_id,release_id,COALESCE(previous_release_id,''),action,state,"
    "COALESCE(job_id,''),requested_by_kind,requested_by_id,error_code,error_message,"
    "version,created_at,started_at,finished_at";

void InsertArtifacts(sqlite3* db, const Release& release) {
    for (const auto& artifact : release.artifacts) {
        platform::Statement insert(db,
            "INSERT INTO platform_release_artifacts(release_id,artifact_id,name,size,sha256) "
            "VALUES(?,?,?,?,?)");
        insert.Bind(1, release.id);
        insert.Bind(2, artifact.artifact_id);
        insert.Bind(3, artifact.name);
        insert.Bind(4, artifact.size);
        insert.Bind(5, artifact.sha256);
        insert.Step();
    }
}

} // namespace

void Store::InsertEnvironment(const Environment& environment) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement insert(db,
            "INSERT INTO platform_environments(id,project_id,slug,name,description,state,version,"
            "target_platform,target_labels_json,current_release_id,previous_release_id,"
            "created_by_kind,created_by_id,created_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,NULLIF(?,''),NULLIF(?,''),?,?,?)");
        insert.Bind(1, environment.id);
        insert.Bind(2, environment.project_id);
        insert.Bind(3, environment.slug);
        insert.Bind(4, environment.name);
        insert.Bind(5, environment.description);
        insert.Bind(6, environment.state);
        insert.Bind(7, environment.version);
        insert.Bind(8, environment.target_platform);
        insert.Bind(9, environment.target_labels_json);
        insert.Bind(10, environment.current_release_id.value_or(""));
        insert.Bind(11, environment.previous_release_id.value_or(""));
        insert.Bind(12, environment.created_by_kind);
        insert.Bind(13, environment.created_by_id);
        insert.Bind(14, environment.created_at);
        insert.Step();
    });
}

std::optional<Environment> Store::FindEnvironment(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Environment> {
        platform::Statement query(db, std::string("SELECT ") + kEnvironmentColumns +
            " FROM platform_environments WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadEnvironment(query);
    });
}

std::optional<Environment> Store::FindEnvironmentBySlug(const std::string& project_id,
                                                        const std::string& slug) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Environment> {
        platform::Statement query(db, std::string("SELECT ") + kEnvironmentColumns +
            " FROM platform_environments WHERE project_id=? AND slug=?");
        query.Bind(1, project_id);
        query.Bind(2, slug);
        if (!query.Step()) return std::nullopt;
        return ReadEnvironment(query);
    });
}

std::vector<Environment> Store::ListEnvironments(const std::string& project_id,
                                                 const std::string& after, int count,
                                                 const std::string& q) {
    return database_.WithConnection([&](sqlite3* db) {
        std::string lower;
        lower.reserve(q.size());
        for (unsigned char c : q) lower.push_back(static_cast<char>(std::tolower(c)));
        const std::string pat = "%" + lower + "%";
        platform::Statement query(db, std::string("SELECT ") + kEnvironmentColumns +
            " FROM platform_environments WHERE project_id=? AND id>? "
            "AND (?='' OR lower(name) LIKE ? OR lower(slug) LIKE ? OR lower(description) LIKE ? OR lower(target_platform) LIKE ?) "
            "ORDER BY id LIMIT ?");
        query.Bind(1, project_id);
        query.Bind(2, after);
        query.Bind(3, q);
        query.Bind(4, pat);
        query.Bind(5, pat);
        query.Bind(6, pat);
        query.Bind(7, pat);
        query.Bind(8, static_cast<std::int64_t>(count));
        std::vector<Environment> environments;
        while (query.Step()) environments.push_back(ReadEnvironment(query));
        return environments;
    });
}

bool Store::UpdateEnvironment(const Environment& environment, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement update(db,
            "UPDATE platform_environments SET slug=?,name=?,description=?,state=?,version=?,"
            "target_platform=?,target_labels_json=?,current_release_id=NULLIF(?,''),"
            "previous_release_id=NULLIF(?,'') WHERE id=? AND version=?");
        update.Bind(1, environment.slug);
        update.Bind(2, environment.name);
        update.Bind(3, environment.description);
        update.Bind(4, environment.state);
        update.Bind(5, environment.version);
        update.Bind(6, environment.target_platform);
        update.Bind(7, environment.target_labels_json);
        update.Bind(8, environment.current_release_id.value_or(""));
        update.Bind(9, environment.previous_release_id.value_or(""));
        update.Bind(10, environment.id);
        update.Bind(11, expected_version);
        update.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::DeleteEnvironment(const std::string& id, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement remove(db,
            "DELETE FROM platform_environments WHERE id=? AND version=?");
        remove.Bind(1, id);
        remove.Bind(2, expected_version);
        remove.Step();
        return sqlite3_changes(db) == 1;
    });
}

int Store::CountActiveDeployments(const std::string& environment_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT COUNT(*) FROM platform_deployments WHERE environment_id=? AND "
            "state IN ('queued','claimed','running')");
        query.Bind(1, environment_id);
        return query.Step() ? static_cast<int>(query.Int64(0)) : 0;
    });
}

void Store::InsertRelease(const Release& release) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement insert(db,
            "INSERT INTO platform_releases(id,repository_id,commit_oid,build_job_id,version_label,"
            "state,manifest_json,created_by_kind,created_by_id,created_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?)");
        insert.Bind(1, release.id);
        insert.Bind(2, release.repository_id);
        insert.Bind(3, release.commit_oid);
        insert.Bind(4, release.build_job_id);
        insert.Bind(5, release.version_label);
        insert.Bind(6, release.state);
        insert.Bind(7, release.manifest_json);
        insert.Bind(8, release.created_by_kind);
        insert.Bind(9, release.created_by_id);
        insert.Bind(10, release.created_at);
        insert.Step();
        InsertArtifacts(db, release);
    });
}

std::optional<Release> Store::FindRelease(const std::string& id) {
    auto release = database_.WithConnection([&](sqlite3* db) -> std::optional<Release> {
        platform::Statement query(db, std::string("SELECT ") + kReleaseColumns +
            " FROM platform_releases WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadRelease(query);
    });
    if (release) release->artifacts = ListReleaseArtifacts(release->id);
    return release;
}

std::optional<Release> Store::FindReleaseByLabel(const std::string& repository_id,
                                                 const std::string& version_label) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Release> {
        platform::Statement query(db, std::string("SELECT ") + kReleaseColumns +
            " FROM platform_releases WHERE repository_id=? AND version_label=?");
        query.Bind(1, repository_id);
        query.Bind(2, version_label);
        if (!query.Step()) return std::nullopt;
        return ReadRelease(query);
    });
}

std::vector<Release> Store::ListReleases(const std::string& repository_id,
                                         const std::string& after, int count) {
    auto releases = database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kReleaseColumns +
            " FROM platform_releases WHERE repository_id=? AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, repository_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Release> result;
        while (query.Step()) result.push_back(ReadRelease(query));
        return result;
    });
    for (auto& release : releases) release.artifacts = ListReleaseArtifacts(release.id);
    return releases;
}

std::vector<ReleaseArtifact> Store::ListReleaseArtifacts(const std::string& release_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT artifact_id,name,size,sha256 FROM platform_release_artifacts "
            "WHERE release_id=? ORDER BY name,artifact_id");
        query.Bind(1, release_id);
        std::vector<ReleaseArtifact> artifacts;
        while (query.Step()) {
            artifacts.push_back({query.Text(0), query.Text(1), query.Int64(2), query.Text(3)});
        }
        return artifacts;
    });
}

void Store::InsertDeployment(const Deployment& deployment) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement insert(db,
            "INSERT INTO platform_deployments(id,environment_id,release_id,previous_release_id,"
            "action,state,job_id,requested_by_kind,requested_by_id,error_code,error_message,"
            "version,created_at,started_at,finished_at) "
            "VALUES(?,?,?,NULLIF(?,''),?,?,NULLIF(?,''),?,?,?,?,?,?,?,?)");
        insert.Bind(1, deployment.id);
        insert.Bind(2, deployment.environment_id);
        insert.Bind(3, deployment.release_id);
        insert.Bind(4, deployment.previous_release_id.value_or(""));
        insert.Bind(5, deployment.action);
        insert.Bind(6, deployment.state);
        insert.Bind(7, deployment.job_id.value_or(""));
        insert.Bind(8, deployment.requested_by_kind);
        insert.Bind(9, deployment.requested_by_id);
        insert.Bind(10, deployment.error_code);
        insert.Bind(11, deployment.error_message);
        insert.Bind(12, deployment.version);
        insert.Bind(13, deployment.created_at);
        insert.Bind(14, deployment.started_at);
        insert.Bind(15, deployment.finished_at);
        insert.Step();
    });
    AppendDeploymentEvent(deployment.id, "queued", "", deployment.created_at);
}

std::optional<Deployment> Store::FindDeployment(const std::string& id) {
    auto deployment = database_.WithConnection([&](sqlite3* db) -> std::optional<Deployment> {
        platform::Statement query(db, std::string("SELECT ") + kDeploymentColumns +
            " FROM platform_deployments WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return ReadDeployment(query);
    });
    if (deployment) deployment->events = ListDeploymentEvents(deployment->id);
    return deployment;
}

std::optional<Deployment> Store::FindDeploymentByJob(const std::string& job_id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Deployment> {
        platform::Statement query(db, std::string("SELECT ") + kDeploymentColumns +
            " FROM platform_deployments WHERE job_id=?");
        query.Bind(1, job_id);
        if (!query.Step()) return std::nullopt;
        return ReadDeployment(query);
    });
}

std::vector<Deployment> Store::ListDeployments(const std::string& environment_id,
                                               const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kDeploymentColumns +
            " FROM platform_deployments WHERE environment_id=? AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, environment_id);
        query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Deployment> deployments;
        while (query.Step()) deployments.push_back(ReadDeployment(query));
        return deployments;
    });
}

bool Store::UpdateDeployment(const Deployment& deployment, std::int64_t expected_version) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement update(db,
            "UPDATE platform_deployments SET release_id=?,previous_release_id=NULLIF(?,''),"
            "action=?,state=?,job_id=NULLIF(?,''),error_code=?,error_message=?,version=?,"
            "started_at=?,finished_at=? WHERE id=? AND version=?");
        update.Bind(1, deployment.release_id);
        update.Bind(2, deployment.previous_release_id.value_or(""));
        update.Bind(3, deployment.action);
        update.Bind(4, deployment.state);
        update.Bind(5, deployment.job_id.value_or(""));
        update.Bind(6, deployment.error_code);
        update.Bind(7, deployment.error_message);
        update.Bind(8, deployment.version);
        update.Bind(9, deployment.started_at);
        update.Bind(10, deployment.finished_at);
        update.Bind(11, deployment.id);
        update.Bind(12, expected_version);
        update.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::AppendDeploymentEvent(const std::string& deployment_id, const std::string& type,
                                  const std::string& message, std::int64_t now) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement next(db,
            "SELECT COALESCE(MAX(sequence),0)+1 FROM platform_deployment_events "
            "WHERE deployment_id=?");
        next.Bind(1, deployment_id);
        std::int64_t sequence = 1;
        if (next.Step()) sequence = next.Int64(0);
        platform::Statement insert(db,
            "INSERT INTO platform_deployment_events(id,deployment_id,sequence,type,message,created_at) "
            "VALUES(?,?,?,?,?,?)");
        insert.Bind(1, platform::NewId());
        insert.Bind(2, deployment_id);
        insert.Bind(3, sequence);
        insert.Bind(4, type);
        insert.Bind(5, message);
        insert.Bind(6, now);
        insert.Step();
    });
}

std::vector<DeploymentEvent> Store::ListDeploymentEvents(const std::string& deployment_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT sequence,type,message,created_at FROM platform_deployment_events "
            "WHERE deployment_id=? ORDER BY sequence");
        query.Bind(1, deployment_id);
        std::vector<DeploymentEvent> events;
        while (query.Step()) {
            events.push_back({query.Int64(0), query.Text(1), query.Text(2), query.Int64(3)});
        }
        return events;
    });
}

} // namespace hub::deployment
