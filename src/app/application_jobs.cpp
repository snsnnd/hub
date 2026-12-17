#include "app/application_internal.hpp"

#include "platform/observability.hpp"
#include "platform/runner_paths.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace hub {

using namespace app_detail;

namespace {

constexpr std::size_t kMaxPipelineBytes = 64 * 1024;
constexpr std::size_t kMaxArtifactBytes = 100 * 1024 * 1024;
constexpr std::int64_t kLeaseTtl = 10 * 60 * 1000;

void ValidateRelativePath(std::string_view path, const char* label) {
    platform::ValidatePortableRelativePath(path, label);
}

bool EndsWith(const std::string& value, std::string_view suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

void Application::Impl::RequireJobAccess(const Principal& actor, const Repository& repository,
                                          const std::string& action) {
    // Human callers keep the original repository role policy. Agent scopes never
    // implicitly grant repository access (or vice versa).
    if (actor.human) {
        const auto permission = action == "job.run" || action == "job.cancel"
                                    ? "repository.write" : "repository.read";
        if (!CanRepositoryAction(actor, repository, permission)) {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        return;
    }
    if (!CanReadRepository(actor, repository) ||
        !CanRepositoryAction(actor, repository, action) ||
        (action == "artifact.read" && !CanRepositoryAction(actor, repository, "job.read"))) {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
}

JobRunner Application::Impl::AuthenticateRunner(const std::string& token) {
    if (token.rfind("hub_runner_", 0) != 0) {
        throw ApiError(401, "UNAUTHENTICATED", "Runner credential required");
    }
    const auto secret = token.substr(11);
    if (secret.size() != 64 || !std::all_of(secret.begin(), secret.end(), IsHex)) {
        throw ApiError(401, "UNAUTHENTICATED", "Authentication required");
    }
    const auto runner = jobs.AuthenticateRunner(platform::TokenDigest(token));
    if (!runner) throw ApiError(401, "UNAUTHENTICATED", "Authentication required");
    jobs.TouchRunner(runner->id, platform::NowMs());
    platform::CurrentRequestContext().actor_id = "runner:" + runner->id;
    return *runner;
}

CreatedJobRunner Application::CreateJobRunner(const std::string& token, const std::string& name,
                                               const std::string& runner_platform,
                                               const std::string& labels_json) {
    ValidateName(name);
    CreatedJobRunner created;
    created.runner.id = platform::NewId();
    created.runner.name = name;
    created.runner.platform = runner_platform;
    created.runner.labels_json = labels_json;
    created.runner.created_at = platform::NowMs();
    created.runner.last_seen_at = created.runner.created_at;
    created.access_token = "hub_runner_" + platform::NewToken();
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        impl_->jobs.InsertRunner(created.runner, platform::TokenDigest(created.access_token));
        impl_->IdentityEvent("JobRunnerCreated", created.runner.id, 1, actor);
    });
    return created;
}

Page<JobRunner> Application::ListJobRunners(const std::string& token, int limit,
                                            const std::optional<std::string>& cursor) {
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        return MakePage(impl_->jobs.ListRunners(after, limit + 1), limit);
    });
}

JobRunner Application::GetJobRunner(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        const auto runner = impl_->jobs.FindRunner(id);
        if (!runner) throw ApiError(404,"NOT_FOUND","Runner not found");
        return *runner;
    });
}

JobRunner Application::UpdateJobRunner(const std::string& token, const std::string& id,
    std::int64_t version, const std::optional<std::string>& name,
    const std::optional<std::string>& runner_platform, const std::optional<std::string>& labels_json,
    const std::optional<std::int64_t>& max_concurrency, const std::optional<std::string>& status) {
    ValidateId(id); ValidateVersion(version);
    if (!name && !runner_platform && !labels_json && !max_concurrency && !status)
        Invalid("Provide at least one runner field");
    if (name) ValidateName(*name);
    if (max_concurrency && (*max_concurrency < 1 || *max_concurrency > 64))
        Invalid("max_concurrency must be from 1 to 64");
    if (status && *status != "ready" && *status != "draining" && *status != "disabled")
        Invalid("status must be ready, draining or disabled");
    JobRunner runner;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->jobs.FindRunner(id);
        if (!existing) throw ApiError(404,"NOT_FOUND","Runner not found");
        runner = *existing;
        MatchVersion(runner.version,version);
        if (name) runner.name = *name;
        if (runner_platform) runner.platform = *runner_platform;
        if (labels_json) runner.labels_json = *labels_json;
        if (max_concurrency) runner.max_concurrency = *max_concurrency;
        // Every transition is explicit. Disabling does not cancel or requeue work;
        // leases expire normally. Draining still permits existing attempt reports.
        if (status) runner.status = *status;
        ++runner.version;
        impl_->jobs.UpdateRunner(runner);
        impl_->IdentityEvent("JobRunnerChanged",id,runner.version,actor);
    });
    return runner;
}

JobRunner Application::RestoreJobRunner(const std::string& token, const std::string& id,
    std::int64_t version) {
    ValidateId(id); ValidateVersion(version);
    return UpdateJobRunner(token, id, version, std::nullopt, std::nullopt, std::nullopt,
                           std::nullopt, std::optional<std::string>("ready"));
}

void Application::PurgeJobRunner(const std::string& token, const std::string& id) {
    ValidateId(id);
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->jobs.FindRunner(id);
        if (!existing || existing->status != "disabled") {
            throw ApiError(404, "NOT_FOUND", "Disabled runner not found");
        }
        if (!impl_->jobs.ListActiveAttempts(id, "", 1, platform::NowMs()).empty()) {
            throw ApiError(409, "RUNNER_BUSY", "Runner still has active attempts");
        }
        if (!impl_->jobs.PurgeRunner(id)) {
            throw ApiError(409, "VERSION_CONFLICT", "Runner changed; read the latest version");
        }
        impl_->IdentityEvent("JobRunnerPurged", id, existing->version + 1, actor);
    });
}

CreatedJobRunner Application::RotateJobRunnerCredential(const std::string& token,
    const std::string& id, std::int64_t version) {
    ValidateId(id); ValidateVersion(version);
    CreatedJobRunner created;
    impl_->database.Transaction([&] {
        const auto actor = impl_->RequireAdmin(token);
        const auto existing = impl_->jobs.FindRunner(id);
        if (!existing) throw ApiError(404,"NOT_FOUND","Runner not found");
        created.runner = *existing;
        MatchVersion(created.runner.version,version);
        ++created.runner.version;
        created.access_token = "hub_runner_" + platform::NewToken();
        impl_->jobs.SetRunnerCredential(id,platform::TokenDigest(created.access_token));
        impl_->jobs.UpdateRunner(created.runner);
        impl_->IdentityEvent("JobRunnerCredentialRotated",id,created.runner.version,actor);
    });
    return created;
}

Page<JobAttempt> Application::ListRunnerAttempts(const std::string& token, const std::string& id,
    int limit, const std::optional<std::string>& cursor) {
    ValidateId(id);
    const auto after = ListCursor(limit,cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        impl_->RequireAdmin(token);
        if (!impl_->jobs.FindRunner(id)) throw ApiError(404,"NOT_FOUND","Runner not found");
        return MakePage(impl_->jobs.ListActiveAttempts(id,after,limit+1,platform::NowMs()),limit);
    });
}

std::string Application::ReadRepositoryFile(const std::string& token, const std::string& repository_id,
                                            const std::string& commit_oid, const std::string& path) {
    ValidateId(repository_id);
    const auto normalized = ValidateOid(commit_oid);
    ValidateRelativePath(path, "path");
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(repository_id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireJobAccess(actor, *repository, "job.run");
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    std::optional<std::string> resolved;
    try {
        resolved = impl_->git.ResolveCommit(*repository, normalized);
    } catch (const ApiError& error) {
        if (error.code() != "REF_NOT_FOUND") throw;
    }
    if (!resolved || *resolved != normalized) {
        throw ApiError(404, "NOT_FOUND", "Commit not found");
    }
    const auto content = impl_->git.ReadFile(*repository, normalized, path, kMaxPipelineBytes);
    if (!content) throw ApiError(409, "PIPELINE_NOT_FOUND", "Pipeline file not found in commit");
    return *content;
}

Job Application::CreateBuildJob(const std::string& token, const std::string& repository_id,
                                const std::string& commit_oid, const std::string& pipeline_path,
                                const std::string& pipeline_json) {
    ValidateId(repository_id);
    const auto normalized = ValidateOid(commit_oid);
    ValidateRelativePath(pipeline_path, "pipeline_path");
    if (!EndsWith(pipeline_path, ".json")) Invalid("pipeline_path must end with .json");
    if (pipeline_json.empty() || pipeline_json.size() > kMaxPipelineBytes) {
        Invalid("pipeline must contain 1 to 64 KiB");
    }
    const auto actor = impl_->AuthenticatePrincipal(token);
    const auto repository = impl_->repositories.Find(repository_id);
    if (!repository || repository->state == "provisioning") {
        throw ApiError(404, "NOT_FOUND", "Repository not found");
    }
    impl_->RequireJobAccess(actor, *repository, "job.run");
    if (repository->state != "ready") {
        throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
    }
    std::optional<std::string> resolved;
    try {
        resolved = impl_->git.ResolveCommit(*repository, normalized);
    } catch (const ApiError& error) {
        if (error.code() != "REF_NOT_FOUND") throw;
    }
    if (!resolved || *resolved != normalized) {
        throw ApiError(404, "NOT_FOUND", "Commit not found");
    }
    const auto snapshot = impl_->git.ReadFile(*repository, normalized, pipeline_path, kMaxPipelineBytes);
    if (!snapshot || *snapshot != pipeline_json) {
        throw ApiError(409, "PIPELINE_CHANGED", "Pipeline changed; read the file again");
    }
    Job job;
    job.id = platform::NewId();
    job.repository_id = repository_id;
    job.actor_kind = actor.human ? "user" : "service_account";
    job.actor_id = actor.human ? actor.human->id : actor.agent->service_account_id;
    job.commit_oid = normalized;
    job.pipeline_path = pipeline_path;
    job.created_at = platform::NowMs();
    impl_->database.Transaction([&] {
        const auto current_actor = impl_->AuthenticatePrincipal(token);
        const auto current_repository = impl_->repositories.Find(repository_id);
        if (!current_repository || current_repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireJobAccess(current_actor, *current_repository, "job.run");
        if (current_repository->state != "ready") {
            throw ApiError(409, "REPOSITORY_NOT_WRITABLE", "Repository is not writable");
        }
        impl_->jobs.InsertJob(job, pipeline_json);
        impl_->database.AppendEvent({platform::NewId(), "JobCreated", job.id, 1, current_actor.ActorId(),
                                     platform::NowMs(), "{}"});
    });
    return job;
}

Page<Job> Application::ListRepositoryJobs(const std::string& token, const std::string& repository_id,
                                          int limit, const std::optional<std::string>& cursor) {
    ValidateId(repository_id);
    const auto after = ListCursor(limit, cursor);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Repository not found");
        }
        impl_->RequireJobAccess(actor, *repository, "job.read");
        return MakePage(impl_->jobs.ListJobs(repository_id, after, limit + 1), limit);
    });
}

Job Application::GetJob(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto job = impl_->jobs.FindJob(id);
        if (!job) throw ApiError(404, "NOT_FOUND", "Job not found");
        const auto repository = impl_->repositories.Find(job->repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Job not found");
        }
        impl_->RequireJobAccess(actor, *repository, "job.read");
        return *job;
    });
}

Page<JobLog> Application::ListJobLogs(const std::string& token, const std::string& id,
                                      std::int64_t after, int limit) {
    if (after < 0 || limit < 1 || limit > 200) Invalid("Invalid log cursor or limit");
    return impl_->database.WithConnection([&](sqlite3*) {
        GetJob(token, id);
        auto items = impl_->jobs.ListLogs(id, after, limit + 1);
        Page<JobLog> page;
        if (items.size() > static_cast<std::size_t>(limit)) {
            items.resize(static_cast<std::size_t>(limit));
            page.next_cursor = std::to_string(items.back().sequence);
        }
        page.items = std::move(items);
        return page;
    });
}

Job Application::CancelJob(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto job = impl_->jobs.FindJob(id);
        if (!job) throw ApiError(404, "NOT_FOUND", "Job not found");
        const auto repository = impl_->repositories.Find(job->repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Job not found");
        }
        impl_->RequireJobAccess(actor, *repository, "job.cancel");
        // Ownership belongs to the service account, not one particular token.
        if (actor.agent && (job->actor_kind != "service_account" ||
                            job->actor_id != actor.agent->service_account_id)) {
            throw ApiError(404, "NOT_FOUND", "Job not found");
        }
        const auto updated = impl_->jobs.CancelJob(id);
        if (!updated) throw ApiError(404, "NOT_FOUND", "Job not found");
        return *updated;
    });
}

Page<JobArtifact> Application::ListJobArtifacts(const std::string& token, const std::string& id) {
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto job = GetJob(token, id);
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto repository = impl_->repositories.Find(job.repository_id);
        if (!repository) throw ApiError(404, "NOT_FOUND", "Job not found");
        impl_->RequireJobAccess(actor, *repository, "artifact.read");
        auto artifacts = impl_->jobs.ListArtifacts(id);
        for (auto& artifact : artifacts) {
            artifact.path = impl_->data_dir / "artifacts" / artifact.job_id / artifact.id;
        }
        return MakePage(std::move(artifacts), 200);
    });
}

JobArtifact Application::GetJobArtifact(const std::string& token, const std::string& id) {
    ValidateId(id);
    return impl_->database.WithConnection([&](sqlite3*) {
        const auto actor = impl_->AuthenticatePrincipal(token);
        const auto artifact = impl_->jobs.FindArtifact(id);
        if (!artifact) throw ApiError(404, "NOT_FOUND", "Artifact not found");
        const auto job = impl_->jobs.FindJob(artifact->job_id);
        if (!job) throw ApiError(404, "NOT_FOUND", "Artifact not found");
        const auto repository = impl_->repositories.Find(job->repository_id);
        if (!repository || repository->state == "provisioning") {
            throw ApiError(404, "NOT_FOUND", "Artifact not found");
        }
        impl_->RequireJobAccess(actor, *repository, "artifact.read");
        auto result = *artifact;
        result.path = impl_->data_dir / "artifacts" / result.job_id / result.id;
        if (!std::filesystem::is_regular_file(result.path)) {
            throw ApiError(503, "STORAGE_UNAVAILABLE", "Artifact content is unavailable");
        }
        return result;
    });
}

std::optional<ClaimedJob> Application::ClaimJob(const std::string& runner_token) {
    const auto runner = impl_->AuthenticateRunner(runner_token);
    return impl_->jobs.Claim(runner.id, platform::NowMs(), kLeaseTtl,
                             platform::TokenDigest(runner_token));
}

void Application::StartJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                                  std::int64_t fencing_token) {
    ValidateId(attempt_id);
    const auto runner = impl_->AuthenticateRunner(runner_token);
    impl_->jobs.Start(attempt_id, runner.id, fencing_token, platform::NowMs());
}

bool Application::HeartbeatJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                                      std::int64_t fencing_token) {
    ValidateId(attempt_id);
    const auto runner = impl_->AuthenticateRunner(runner_token);
    const auto cancel = impl_->jobs.Heartbeat(attempt_id, runner.id, fencing_token,
                                              platform::NowMs(), kLeaseTtl);
    if (!cancel) throw ApiError(409, "STALE_ATTEMPT", "Attempt lease or fencing token is no longer valid");
    return *cancel;
}

void Application::AppendJobLog(const std::string& runner_token, const std::string& attempt_id,
                               std::int64_t fencing_token, const JobLog& log) {
    ValidateId(attempt_id);
    if (log.sequence < 1 || log.sequence > 1000000000 ||
        log.text.size() > 64 * 1024 ||
        (log.stream != "stdout" && log.stream != "stderr" && log.stream != "system")) {
        Invalid("Invalid log entry");
    }
    const auto runner = impl_->AuthenticateRunner(runner_token);
    JobLog entry = log;
    entry.created_at = platform::NowMs();
    impl_->jobs.AppendLog(attempt_id, runner.id, fencing_token, entry);
}

void Application::FinishJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                                   std::int64_t fencing_token, const std::string& state,
                                   int exit_code, const std::string& error_code,
                                   const std::string& error_message, const std::string& result_json) {
    ValidateId(attempt_id);
    if (state != "succeeded" && state != "failed" && state != "canceled" && state != "unknown") {
        Invalid("Invalid terminal state");
    }
    if (error_code.size() > 128 || error_message.size() > 4096 || result_json.size() > 64 * 1024) {
        Invalid("Result fields are too large");
    }
    const auto runner = impl_->AuthenticateRunner(runner_token);
    impl_->jobs.Finish(attempt_id, runner.id, fencing_token, state, exit_code, error_code,
                       error_message, result_json, platform::NowMs());
}

std::string Application::ArchiveJobSource(const std::string& runner_token,
                                          const std::string& attempt_id) {
    ValidateId(attempt_id);
    const auto runner = impl_->AuthenticateRunner(runner_token);
    const auto attempt = impl_->jobs.FindAttempt(attempt_id);
    if (!attempt || attempt->runner_id != runner.id ||
        (attempt->state != "leased" && attempt->state != "running")) {
        throw ApiError(409, "STALE_ATTEMPT", "Attempt lease or fencing token is no longer valid");
    }
    const auto job = impl_->jobs.FindJob(attempt->job_id);
    if (!job) throw ApiError(404, "NOT_FOUND", "Job not found");
    const auto repository = impl_->repositories.Find(job->repository_id);
    if (!repository) throw ApiError(404, "NOT_FOUND", "Repository not found");
    return impl_->git.Archive(*repository, job->commit_oid);
}

JobArtifact Application::StoreJobArtifact(const std::string& runner_token,
                                          const std::string& attempt_id,
                                          std::int64_t fencing_token, const std::string& name,
                                          std::string_view content) {
    ValidateRelativePath(name, "artifact name");
    if (content.size() > kMaxArtifactBytes) {
        throw ApiError(413, "PAYLOAD_TOO_LARGE", "Artifact exceeds 100 MiB");
    }
    const auto runner = impl_->AuthenticateRunner(runner_token);
    const auto attempt = impl_->jobs.FindAttempt(attempt_id);
    if (!attempt || attempt->runner_id != runner.id || attempt->fencing_token != fencing_token ||
        attempt->state != "running") {
        throw ApiError(409, "STALE_ATTEMPT", "Attempt lease or fencing token is no longer valid");
    }
    JobArtifact artifact;
    artifact.id = platform::NewId();
    artifact.job_id = attempt->job_id;
    artifact.attempt_id = attempt->id;
    artifact.name = name;
    artifact.size = static_cast<std::int64_t>(content.size());
    artifact.sha256 = attachment::ObjectStore::Sha256Hex(content);
    artifact.created_at = platform::NowMs();
    const auto directory = impl_->data_dir / "artifacts" / artifact.job_id;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) throw ApiError(503, "STORAGE_UNAVAILABLE", "Unable to store the artifact");
    const auto path = directory / artifact.id;
    const auto temp = directory / (artifact.id + ".tmp");
    {
        std::ofstream output(temp, std::ios::binary | std::ios::trunc);
        if (!output) throw ApiError(503, "STORAGE_UNAVAILABLE", "Unable to store the artifact");
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
        output.close();
        if (!output) throw ApiError(503, "STORAGE_UNAVAILABLE", "Unable to store the artifact");
    }
    std::filesystem::rename(temp, path, error);
    if (error) {
        std::filesystem::remove(temp, error);
        throw ApiError(503, "STORAGE_UNAVAILABLE", "Unable to publish the artifact");
    }
    try {
        impl_->jobs.InsertArtifact(artifact);
    } catch (...) {
        std::filesystem::remove(path, error);
        throw;
    }
    artifact.path = path;
    return artifact;
}

} // namespace hub
