#pragma once

#include "contracts/models.hpp"
#include "platform/database.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hub::automation {

class Store {
public:
    explicit Store(platform::Database& database) : database_(database) {}

    void InsertRunner(const JobRunner& runner, const std::string& digest);
    std::optional<JobRunner> FindRunner(const std::string& id);
    std::optional<JobRunner> AuthenticateRunner(const std::string& digest);
    std::vector<JobRunner> ListRunners(const std::string& after, int count);
    void TouchRunner(const std::string& id, std::int64_t now);
    void UpdateRunner(const JobRunner& runner);
    bool PurgeRunner(const std::string& id);
    void SetRunnerCredential(const std::string& id, const std::string& digest);
    std::vector<JobAttempt> ListActiveAttempts(const std::string& runner_id,
        const std::string& after, int count, std::int64_t now);

    void InsertJob(const Job& job, const std::string& pipeline_json);
    std::optional<Job> FindJob(const std::string& id);
    std::vector<Job> ListJobs(const std::string& repository_id, const std::string& after, int count);
    std::optional<Job> CancelJob(const std::string& id);
    std::optional<std::string> FindJobPipeline(const std::string& id);

    std::optional<JobAttempt> FindAttempt(const std::string& id);
    std::optional<ClaimedJob> Claim(const std::string& runner_id, std::int64_t now,
                                    std::int64_t lease_ttl, const std::string& credential_digest = "");
    void Start(const std::string& attempt_id, const std::string& runner_id,
               std::int64_t fencing_token, std::int64_t now);
    std::optional<bool> Heartbeat(const std::string& attempt_id, const std::string& runner_id,
                                  std::int64_t fencing_token, std::int64_t now,
                                  std::int64_t lease_ttl);
    void AppendLog(const std::string& attempt_id, const std::string& runner_id,
                   std::int64_t fencing_token, const JobLog& log);
    std::vector<JobLog> ListLogs(const std::string& job_id, std::int64_t after, int limit);
    void Finish(const std::string& attempt_id, const std::string& runner_id,
                std::int64_t fencing_token, const std::string& state, int exit_code,
                const std::string& error_code, const std::string& error_message,
                const std::string& result_json, std::int64_t now);

    // Reuse the Runner routing grammar for environment target capabilities.
    void ValidateRouting(const std::string& platform, const std::string& labels_json);

    // Transaction-free helpers for callers that already hold BEGIN IMMEDIATE.
    bool CancelQueuedJobOnly(const std::string& id, std::int64_t now);
    bool RequestCancelJobOnly(const std::string& id);

    void InsertArtifact(const JobArtifact& artifact);
    std::vector<JobArtifact> ListArtifacts(const std::string& job_id);
    std::optional<JobArtifact> FindArtifact(const std::string& id);

private:
    platform::Database& database_;
};

} // namespace hub::automation
