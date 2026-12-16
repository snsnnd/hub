#include "app/application_internal.hpp"

#include "attachment/object_store.hpp"
#include "platform/runner_paths.hpp"

#include <json/json.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>

namespace hub {

using namespace app_detail;

namespace {

constexpr std::size_t kMaxDeployManifestBytes = 64 * 1024;

std::string ActorKind(const Principal& actor) {
    return actor.human ? "user" : "service_account";
}

std::string ActorId(const Principal& actor) {
    return actor.human ? actor.human->id : actor.agent->service_account_id;
}

void RejectJsonFields(const Json::Value& value, std::initializer_list<const char*> allowed) {
    for (const auto& name : value.getMemberNames()) {
        if (std::find(allowed.begin(), allowed.end(), name) == allowed.end()) {
            Invalid("Unknown deploy manifest field: " + name);
        }
    }
}

void ValidateExecutable(const Json::Value& step, const char* label) {
    if (!step.isMember("executable") || !step["executable"].isString()) {
        Invalid(std::string(label) + " executable is required");
    }
    const auto executable = step["executable"].asString();
    if (executable.empty() || executable.size() > 255 ||
        executable.find('\0') != std::string::npos ||
        executable.find('\n') != std::string::npos) {
        Invalid(std::string(label) + " executable is invalid");
    }
}

void ValidateArguments(const Json::Value& step) {
    if (!step.isMember("args")) return;
    if (!step["args"].isArray() || step["args"].size() > 100) {
        Invalid("args must be an array of at most 100 strings");
    }
    for (const auto& argument : step["args"]) {
        if (!argument.isString() || argument.asString().size() > 4096) {
            Invalid("args must be strings of at most 4096 bytes");
        }
    }
}

void ValidateTimeout(const Json::Value& step) {
    if (!step.isMember("timeout_seconds")) return;
    if (!step["timeout_seconds"].isInt64() || step["timeout_seconds"].asInt64() < 1 ||
        step["timeout_seconds"].asInt64() > 3600) {
        Invalid("timeout_seconds must be from 1 to 3600");
    }
}

// Validate the bounded `.hub/deploy.json` contract. It deliberately shares the
// argv-only step grammar with build pipelines and adds only health_check.
void ValidateDeployManifest(const std::string& text) {
    if (text.empty() || text.size() > kMaxDeployManifestBytes) {
        Invalid("Deploy manifest must be 1 to 64 KiB");
    }
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    builder["allowComments"] = false;
    builder["allowTrailingCommas"] = false;
    builder["strictRoot"] = true;
    builder["failIfExtra"] = true;
    builder["rejectDupKeys"] = true;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value root;
    std::string errors;
    if (!reader->parse(text.data(), text.data() + text.size(), &root, &errors) ||
        !root.isObject()) {
        Invalid("Deploy manifest must be a JSON object");
    }
    RejectJsonFields(root, {"version", "steps", "health_check"});
    if (!root.isMember("version") || !root["version"].isInt64() ||
        root["version"].asInt64() != 1) {
        Invalid("Deploy manifest version must be 1");
    }
    if (!root.isMember("steps") || !root["steps"].isArray() || root["steps"].empty() ||
        root["steps"].size() > 50) {
        Invalid("Deploy manifest steps must contain 1 to 50 items");
    }
    for (const auto& step : root["steps"]) {
        if (!step.isObject()) Invalid("Deploy manifest steps must be objects");
        RejectJsonFields(step, {"executable", "args", "timeout_seconds"});
        ValidateExecutable(step, "Step");
        ValidateArguments(step);
        ValidateTimeout(step);
    }
    if (root.isMember("health_check")) {
        const auto& health = root["health_check"];
        if (!health.isObject()) Invalid("health_check must be an object");
        RejectJsonFields(health, {"executable", "args", "timeout_seconds"});
        ValidateExecutable(health, "Health check");
        ValidateArguments(health);
        ValidateTimeout(health);
    }
}

std::string BuildManifest(const Release& release) {
    Json::Value manifest(Json::objectValue);
    manifest["commit_oid"] = release.commit_oid;
    manifest["build_job_id"] = release.build_job_id;
    manifest["version_label"] = release.version_label;
    Json::Value artifacts(Json::arrayValue);
    for (const auto& artifact : release.artifacts) {
        Json::Value item(Json::objectValue);
        item["artifact_id"] = artifact.artifact_id;
        item["name"] = artifact.name;
        item["size"] = Json::Int64(artifact.size);
        item["sha256"] = artifact.sha256;
        artifacts.append(item);
    }
    manifest["artifacts"] = artifacts;
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    return Json::writeString(writer, manifest);
}

void ValidateEnvironmentStateField(const std::string& state) {
    if (state != "active" && state != "blocked") {
        Invalid("state must be active or blocked");
    }
}

std::string ReadDeployManifest(repository::GitService& git, const Repository& repository,
                               const std::string& commit_oid) {
    std::optional<std::string> content;
    try {
        content = git.ReadFile(repository, commit_oid, ".hub/deploy.json",
                               kMaxDeployManifestBytes);
    } catch (const ApiError& error) {
        if (error.code() != "REF_NOT_FOUND") throw;
    }
    if (!content) {
        throw ApiError(409, "DEPLOY_MANIFEST_NOT_FOUND",
                       "Deploy manifest .hub/deploy.json was not found in the release commit");
    }
    ValidateDeployManifest(*content);
    return *content;
}

} // namespace

void Application::Impl::RequireHumanProjectManage(const Principal& principal,
                                                  const std::string& project_id) {
    if (principal.agent) {
        throw ApiError(403, "PERMISSION_DENIED",
                       "This operation requires a human project.manage grant");
    }
    RequireAccess(principal, project_id, "project.manage");
}

Release Application::CreateRelease(const std::string& token, const std::string& repository_id,
                                   const std::string& build_job_id,
                                   const std::string& version_label) {
    ValidateId(repository_id);
    ValidateId(build_job_id);
    ValidateName(version_label);
    const auto actor = impl_->AuthenticatePrincipal(token);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        if (!impl_->CanRepositoryAction(actor, *repository, "repository.write")) {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        if (repository->state != "ready") {
            throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
        }
        const auto job = impl_->jobs.FindJob(build_job_id);
        if (!job || job->repository_id != repository_id) {
            throw ApiError(404, "NOT_FOUND", "Build job not found");
        }
        if (job->kind != "build" || job->state != "succeeded") {
            throw ApiError(409, "RELEASE_JOB_NOT_READY",
                           "Only a succeeded build job can publish a release");
        }
        if (impl_->deployments.FindReleaseByLabel(repository_id, version_label)) {
            throw ApiError(409, "ALREADY_EXISTS", "Release version label already exists");
        }
        Release release;
        release.id = platform::NewId();
        release.repository_id = repository_id;
        release.commit_oid = job->commit_oid;
        release.build_job_id = build_job_id;
        release.version_label = version_label;
        release.state = "published";
        release.created_by_kind = ActorKind(actor);
        release.created_by_id = ActorId(actor);
        release.created_at = platform::NowMs();
        for (const auto& artifact : impl_->jobs.ListArtifacts(build_job_id)) {
            const auto path = impl_->data_dir / "artifacts" / artifact.job_id / artifact.id;
            if (!std::filesystem::is_regular_file(path)) {
                throw ApiError(409, "ARTIFACT_HASH_MISMATCH",
                               "Stored artifact content is unavailable");
            }
            std::ifstream input(path, std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
            if (!input && !input.eof()) {
                throw ApiError(409, "ARTIFACT_HASH_MISMATCH",
                               "Stored artifact content is unavailable");
            }
            if (static_cast<std::int64_t>(content.size()) != artifact.size ||
                attachment::ObjectStore::Sha256Hex(content) != artifact.sha256) {
                throw ApiError(409, "ARTIFACT_HASH_MISMATCH",
                               "Artifact content does not match its stored SHA-256");
            }
            release.artifacts.push_back(
                {artifact.id, artifact.name, artifact.size, artifact.sha256});
        }
        release.manifest_json = BuildManifest(release);
        impl_->database.Transaction([&] {
            const auto current_actor = impl_->AuthenticatePrincipal(token);
            const auto current_repository = impl_->repositories.Find(repository_id);
            if (!current_repository || current_repository->state != "ready") {
                throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
            }
            if (!impl_->CanRepositoryAction(current_actor, *current_repository,
                                            "repository.write")) {
                throw ApiError(404, "NOT_FOUND", "Repository not found");
            }
            if (impl_->deployments.FindReleaseByLabel(repository_id, version_label)) {
                throw ApiError(409, "ALREADY_EXISTS", "Release version label already exists");
            }
            impl_->deployments.InsertRelease(release);
            impl_->database.AppendEvent({platform::NewId(), "ReleasePublished", release.id, 1,
                                         current_actor.ActorId(), platform::NowMs(), "{}"});
        });
        return release;
    });
}

Release Application::GetRelease(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto release = impl_->deployments.FindRelease(id);
        if (!release) throw ApiError(404, "NOT_FOUND", "Release not found");
        const auto repository = impl_->repositories.Find(release->repository_id);
        if (!repository || repository->state == "provisioning" ||
            !impl_->CanReadRepository(actor, *repository)) {
            throw ApiError(404, "NOT_FOUND", "Release not found");
        }
        return *release;
    });
}

Page<Release> Application::ListRepositoryReleases(const std::string& token,
                                                  const std::string& repository_id, int limit,
                                                  const std::optional<std::string>& cursor) {
    ValidateId(repository_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning" ||
            !impl_->CanReadRepository(actor, *repository)) {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        return MakePage(impl_->deployments.ListReleases(repository_id, after, limit + 1), limit);
    });
}

Environment Application::CreateEnvironment(const std::string& token, const std::string& project_id,
                                           const std::string& slug, const std::string& name,
                                           const std::string& description,
                                           const std::string& target_platform,
                                           const std::string& target_labels_json) {
    ValidateId(project_id);
    ValidateSlug(slug);
    ValidateName(name);
    ValidateDescription(description);
    impl_->jobs.ValidateRouting(target_platform, target_labels_json);
    Environment environment;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireHumanProjectManage(actor, project_id);
        if (!impl_->projects.Find(project_id)) {
            throw ApiError(404, "NOT_FOUND", "Project not found");
        }
        if (impl_->deployments.FindEnvironmentBySlug(project_id, slug)) {
            throw ApiError(409, "ALREADY_EXISTS", "Environment slug already exists");
        }
        environment.id = platform::NewId();
        environment.project_id = project_id;
        environment.slug = slug;
        environment.name = name;
        environment.description = description;
        environment.state = "active";
        environment.version = 1;
        environment.target_platform = target_platform;
        environment.target_labels_json = target_labels_json;
        environment.created_by_kind = ActorKind(actor);
        environment.created_by_id = ActorId(actor);
        environment.created_at = platform::NowMs();
        impl_->deployments.InsertEnvironment(environment);
        impl_->database.AppendEvent({platform::NewId(), "EnvironmentCreated", environment.id, 1,
                                     actor.ActorId(), platform::NowMs(), "{}"});
    });
    return environment;
}

Page<Environment> Application::ListProjectEnvironments(const std::string& token,
                                                       const std::string& project_id, int limit,
                                                       const std::optional<std::string>& cursor,
                                                       const std::string& q) {
    ValidateId(project_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, project_id, "project.read");
        if (!impl_->projects.Find(project_id)) {
            throw ApiError(404, "NOT_FOUND", "Project not found");
        }
        return MakePage(impl_->deployments.ListEnvironments(project_id, after, limit + 1, q), limit);
    });
}

Environment Application::GetEnvironment(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto environment = impl_->deployments.FindEnvironment(id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        return *environment;
    });
}

Environment Application::UpdateEnvironment(const std::string& token, const std::string& id,
                                           std::int64_t expected_version,
                                           const std::optional<std::string>& name,
                                           const std::optional<std::string>& description,
                                           const std::optional<std::string>& target_platform,
                                           const std::optional<std::string>& target_labels_json,
                                           const std::optional<std::string>& state) {
    ValidateId(id);
    ValidateVersion(expected_version);
    if (!name && !description && !target_platform && !target_labels_json && !state) {
        Invalid("Provide at least one environment field");
    }
    if (name) ValidateName(*name);
    if (description) ValidateDescription(*description);
    if (state) ValidateEnvironmentStateField(*state);
    Environment updated;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto current = impl_->deployments.FindEnvironment(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireHumanProjectManage(actor, current->project_id);
        MatchVersion(current->version, expected_version);
        const auto platform = target_platform.value_or(current->target_platform);
        const auto labels = target_labels_json.value_or(current->target_labels_json);
        if (target_platform || target_labels_json) impl_->jobs.ValidateRouting(platform, labels);
        if (state && current->state == "unknown") {
            throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                           "Resolve the unknown deployment before changing environment state");
        }
        updated = *current;
        updated.target_platform = platform;
        updated.target_labels_json = labels;
        if (name) updated.name = *name;
        if (description) updated.description = *description;
        if (state) updated.state = *state;
        ++updated.version;
        if (!impl_->deployments.UpdateEnvironment(updated, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "EnvironmentChanged", id, updated.version,
                                     actor.ActorId(), platform::NowMs(), "{}"});
    });
    return updated;
}

void Application::DeleteEnvironment(const std::string& token, const std::string& id,
                                    std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto current = impl_->deployments.FindEnvironment(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Environment not found");
        impl_->RequireHumanProjectManage(actor, current->project_id);
        MatchVersion(current->version, expected_version);
        if (impl_->deployments.CountActiveDeployments(id) > 0) {
            throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                           "An active deployment is using this environment");
        }
        if (!impl_->deployments.DeleteEnvironment(id, expected_version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->database.AppendEvent({platform::NewId(), "EnvironmentDeleted", id, expected_version + 1,
                                     actor.ActorId(), platform::NowMs(), "{}"});
    });
}

Deployment Application::QueueDeployment(const std::string& token, const Environment& environment,
                                        const Release& release, const std::string& action,
                                        const std::string& manifest) {
    Deployment deployment;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireHumanProjectManage(actor, environment.project_id);
        const auto current_environment = impl_->deployments.FindEnvironment(environment.id);
        if (!current_environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        if (current_environment->state != "active") {
            throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                           "Deployments require an active environment");
        }
        const auto current_release = impl_->deployments.FindRelease(release.id);
        if (!current_release || current_release->state != "published") {
            throw ApiError(409, "RELEASE_NOT_PUBLISHED", "Release is not published");
        }
        const auto repository = impl_->repositories.Find(current_release->repository_id);
        if (!repository || repository->state == "provisioning" ||
            repository->project_id != current_environment->project_id) {
            throw ApiError(404, "NOT_FOUND", "Release repository not found");
        }
        if (action == "rollback" && current_environment->previous_release_id != current_release->id) {
            throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                           "The environment no longer points at that previous release");
        }
        if (impl_->deployments.CountActiveDeployments(current_environment->id) > 0) {
            throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                           "The environment already has an active deployment");
        }
        Job job;
        job.id = platform::NewId();
        job.kind = "deploy";
        job.repository_id = current_release->repository_id;
        job.actor_kind = ActorKind(actor);
        job.actor_id = ActorId(actor);
        job.commit_oid = current_release->commit_oid;
        job.pipeline_path = ".hub/deploy.json";
        job.created_at = platform::NowMs();
        deployment.id = platform::NewId();
        deployment.environment_id = current_environment->id;
        deployment.release_id = current_release->id;
        deployment.previous_release_id = current_environment->current_release_id;
        deployment.action = action;
        deployment.state = "queued";
        deployment.job_id = job.id;
        deployment.requested_by_kind = ActorKind(actor);
        deployment.requested_by_id = ActorId(actor);
        deployment.version = 1;
        deployment.created_at = job.created_at;
        impl_->jobs.InsertJob(job, manifest);
        impl_->deployments.InsertDeployment(deployment);
        impl_->database.AppendEvent({platform::NewId(), "DeploymentCreated", deployment.id, 1,
                                     actor.ActorId(), platform::NowMs(), "{}"});
    });
    deployment.events = impl_->deployments.ListDeploymentEvents(deployment.id);
    return deployment;
}

Deployment Application::CreateDeployment(const std::string& token, const std::string& environment_id,
                                         const std::string& release_id) {
    ValidateId(environment_id);
    ValidateId(release_id);
    const auto environment = impl_->deployments.FindEnvironment(environment_id);
    if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
    const auto actor = impl_->AuthenticatePrincipal(token);
    impl_->RequireHumanProjectManage(actor, environment->project_id);
    if (environment->state != "active") {
        throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                       "Deployments require an active environment");
    }
    const auto release = impl_->deployments.FindRelease(release_id);
    if (!release) throw ApiError(404, "NOT_FOUND", "Release not found");
    if (release->state != "published") {
        throw ApiError(409, "RELEASE_NOT_PUBLISHED", "Release is not published");
    }
    const auto repository = impl_->repositories.Find(release->repository_id);
    if (!repository || repository->state == "provisioning" ||
        repository->project_id != environment->project_id) {
        throw ApiError(404, "NOT_FOUND", "Release repository not found");
    }
    const auto manifest = ReadDeployManifest(impl_->git, *repository, release->commit_oid);
    return QueueDeployment(token, *environment, *release, "deploy", manifest);
}

Deployment Application::GetDeployment(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto deployment = impl_->deployments.FindDeployment(id);
        if (!deployment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        const auto environment = impl_->deployments.FindEnvironment(deployment->environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        return *deployment;
    });
}

Page<Deployment> Application::ListEnvironmentDeployments(const std::string& token,
                                                         const std::string& environment_id,
                                                         int limit,
                                                         const std::optional<std::string>& cursor) {
    ValidateId(environment_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto environment = impl_->deployments.FindEnvironment(environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Environment not found");
        const auto actor = impl_->AuthenticatePrincipal(token);
        impl_->RequireAccess(actor, environment->project_id, "project.read");
        return MakePage(
            impl_->deployments.ListDeployments(environment_id, after, limit + 1), limit);
    });
}

Deployment Application::CancelDeployment(const std::string& token, const std::string& id,
                                         std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    Deployment result;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto current = impl_->deployments.FindDeployment(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        const auto environment = impl_->deployments.FindEnvironment(current->environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        impl_->RequireHumanProjectManage(actor, environment->project_id);
        MatchVersion(current->version, expected_version);
        const auto now = platform::NowMs();
        if (current->state == "queued") {
            auto updated = *current;
            updated.state = "canceled";
            updated.finished_at = now;
            ++updated.version;
            if (!impl_->deployments.UpdateDeployment(updated, current->version)) {
                throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
            }
            if (current->job_id) impl_->jobs.CancelQueuedJobOnly(*current->job_id, now);
            impl_->deployments.AppendDeploymentEvent(id, "canceled", "", now);
            result = updated;
        } else if (current->state == "claimed" || current->state == "running") {
            if (!current->job_id || !impl_->jobs.RequestCancelJobOnly(*current->job_id)) {
                throw ApiError(409, "DEPLOYMENT_STATE_CONFLICT",
                               "Deployment cancellation could not be requested");
            }
            impl_->deployments.AppendDeploymentEvent(id, "cancel_requested", "", now);
            result = *current;
        } else {
            throw ApiError(409, "DEPLOYMENT_STATE_CONFLICT",
                           "Only queued or running deployments can be canceled");
        }
        impl_->database.AppendEvent({platform::NewId(), "DeploymentCanceled", id, result.version,
                                     actor.ActorId(), now, "{}"});
    });
    result.events = impl_->deployments.ListDeploymentEvents(result.id);
    return result;
}

Deployment Application::ReconcileDeployment(const std::string& token, const std::string& id,
                                            std::int64_t expected_version,
                                            const std::string& observed,
                                            const std::optional<std::string>& release_id) {
    ValidateId(id);
    ValidateVersion(expected_version);
    if (observed != "succeeded" && observed != "failed" && observed != "rolled_back") {
        Invalid("observed must be succeeded, failed or rolled_back");
    }
    if (release_id) ValidateId(*release_id);
    Deployment result;
    impl_->database.Transaction([&] {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto current = impl_->deployments.FindDeployment(id);
        if (!current) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        auto environment = impl_->deployments.FindEnvironment(current->environment_id);
        if (!environment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
        impl_->RequireHumanProjectManage(actor, environment->project_id);
        MatchVersion(current->version, expected_version);
        if (current->state != "unknown") {
            throw ApiError(409, "DEPLOYMENT_STATE_CONFLICT",
                           "Only an unknown deployment can be reconciled");
        }
        if (release_id) {
            const auto observed_release = impl_->deployments.FindRelease(*release_id);
            const auto deployment_release = impl_->deployments.FindRelease(current->release_id);
            if (!observed_release || !deployment_release ||
                observed_release->repository_id != deployment_release->repository_id) {
                throw ApiError(409, "RELEASE_MISMATCH",
                               "Observed release does not belong to this deployment repository");
            }
            if (observed == "succeeded" && *release_id != current->release_id) {
                throw ApiError(409, "RELEASE_MISMATCH",
                               "Observed release does not match the deployment target");
            }
            if (observed == "rolled_back" &&
                (!environment->current_release_id ||
                 *release_id != *environment->current_release_id)) {
                throw ApiError(409, "RELEASE_MISMATCH",
                               "Observed release is not the environment's current release");
            }
            if (observed == "failed") {
                Invalid("release_id is not accepted when observed=failed");
            }
        }
        const auto now = platform::NowMs();
        auto updated = *current;
        updated.finished_at = now;
        if (observed == "succeeded") {
            updated.state = "succeeded";
            updated.error_code.clear();
            updated.error_message.clear();
        } else {
            updated.state = "failed";
            updated.error_code = observed == "rolled_back" ? "ROLLED_BACK" : "RECONCILED_FAILED";
            updated.error_message = observed == "rolled_back"
                                        ? "Operator observed the deployment was rolled back"
                                        : "Operator observed the deployment failed";
        }
        ++updated.version;
        if (!impl_->deployments.UpdateDeployment(updated, current->version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        auto next_environment = *environment;
        if (observed == "succeeded") {
            next_environment.previous_release_id = next_environment.current_release_id;
            next_environment.current_release_id = current->release_id;
        }
        next_environment.state = "active";
        ++next_environment.version;
        if (!impl_->deployments.UpdateEnvironment(next_environment, environment->version)) {
            throw ApiError(409, "VERSION_CONFLICT", "Resource changed; read the latest version");
        }
        impl_->deployments.AppendDeploymentEvent(id, observed, updated.error_message, now);
        impl_->database.AppendEvent({platform::NewId(), "DeploymentReconciled", id, updated.version,
                                     actor.ActorId(), now, "{}"});
        result = updated;
    });
    result.events = impl_->deployments.ListDeploymentEvents(result.id);
    return result;
}

Deployment Application::RollbackDeployment(const std::string& token, const std::string& id,
                                           std::int64_t expected_version) {
    ValidateId(id);
    ValidateVersion(expected_version);
    const auto deployment = impl_->deployments.FindDeployment(id);
    if (!deployment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
    const auto environment = impl_->deployments.FindEnvironment(deployment->environment_id);
    if (!environment) throw ApiError(404, "NOT_FOUND", "Deployment not found");
    const auto actor = impl_->AuthenticatePrincipal(token);
    impl_->RequireHumanProjectManage(actor, environment->project_id);
    MatchVersion(deployment->version, expected_version);
    if (deployment->state != "succeeded") {
        throw ApiError(409, "DEPLOYMENT_STATE_CONFLICT",
                       "Only a succeeded deployment can be rolled back");
    }
    if (environment->state != "active") {
        throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                       "Rollback requires an active environment");
    }
    if (!environment->previous_release_id) {
        throw ApiError(409, "ENVIRONMENT_STATE_CONFLICT",
                       "The environment has no previous release to roll back to");
    }
    const auto release = impl_->deployments.FindRelease(*environment->previous_release_id);
    if (!release) throw ApiError(404, "NOT_FOUND", "Release not found");
    if (release->state != "published") {
        throw ApiError(409, "RELEASE_NOT_PUBLISHED", "Release is not published");
    }
    const auto repository = impl_->repositories.Find(release->repository_id);
    if (!repository || repository->state == "provisioning" ||
        repository->project_id != environment->project_id) {
        throw ApiError(404, "NOT_FOUND", "Release repository not found");
    }
    const auto manifest = ReadDeployManifest(impl_->git, *repository, release->commit_oid);
    return QueueDeployment(token, *environment, *release, "rollback", manifest);
}

} // namespace hub
