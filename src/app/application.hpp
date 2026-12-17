#pragma once

#include "contracts/models.hpp"
#include "knowledge/index.hpp"
#include "repository/git.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hub {

class Application {
public:
    explicit Application(const std::filesystem::path& data_dir,
                         const std::filesystem::path& hook_executable = {},
                         const knowledge::Options& knowledge_options = {},
                         const std::filesystem::path& ssh_ca_key = {});
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    ServiceAccount CreateServiceAccount(const std::string& token, const std::string& name,
                                        const std::string& description);
    Page<ServiceAccount> ListServiceAccounts(const std::string& token, int limit,
                                            const std::optional<std::string>& cursor);
    ServiceAccount GetServiceAccount(const std::string& token, const std::string& id);
    ServiceAccount UpdateServiceAccount(const std::string& token, const std::string& id,
        std::int64_t version, const std::optional<std::string>& name,
        const std::optional<std::string>& description, const std::optional<bool>& active);
    ServiceAccount RestoreServiceAccount(const std::string& token, const std::string& id,
                                         std::int64_t version);
    void PurgeServiceAccount(const std::string& token, const std::string& id);
    ServiceAccount RevokeAllAgentTokens(const std::string& token, const std::string& id,
                                       std::int64_t version);
    CreatedAgentToken RotateAgentToken(const std::string& token, const std::string& account_id,
                                      const std::string& id, std::int64_t version);
    CreatedAgentToken CreateAgentToken(const std::string& token, const std::string& account_id,
                                      const std::string& name, const std::vector<std::string>& scopes,
                                      const std::vector<std::string>& project_ids,
                                      const std::vector<std::string>& repository_ids,
                                      std::int64_t expires_at);
    Page<AgentToken> ListAgentTokens(const std::string& token, const std::string& account_id,
                                    int limit, const std::optional<std::string>& cursor);
    void RevokeAgentToken(const std::string& token, const std::string& account_id,
                          const std::string& id);
    User InitializeAdmin(const std::string& username, const std::string& password);
    LoginResponse Login(const std::string& username, const std::string& password);
    User Authenticate(const std::string& token);
    void Logout(const std::string& token);
    User CreateUser(const std::string& token, const std::string& username,
                    const std::string& password);
    Page<User> ListUsers(const std::string& token, int limit, const std::optional<std::string>& cursor,
                         const std::string& q = "", bool include_deleted = false);
    User GetUser(const std::string& token, const std::string& id);
    User UpdateUser(const std::string& token, const std::string& id, std::int64_t version,
                    const std::optional<std::string>& username,
                    const std::optional<bool>& is_admin, const std::optional<bool>& active);
    void DeleteUser(const std::string& token, const std::string& id, std::int64_t version);
    User RestoreUser(const std::string& token, const std::string& id, std::int64_t version);
    void PurgeUser(const std::string& token, const std::string& id);
    void ChangePassword(const std::string& token, const std::string& current_password,
                        const std::string& new_password);
    User ResetPassword(const std::string& token, const std::string& id,
                       std::int64_t version, const std::string& password);
    User RevokeSessions(const std::string& token, const std::string& id, std::int64_t version);
    Team CreateTeam(const std::string& token, const std::string& name, const std::string& description);
    Page<Team> ListTeams(const std::string& token, int limit, const std::optional<std::string>& cursor,
                         const std::string& q = "");
    Team GetTeam(const std::string& token, const std::string& id);
    Team UpdateTeam(const std::string& token, const std::string& id, std::int64_t version,
                    const std::optional<std::string>& name, const std::optional<std::string>& description);
    void DeleteTeam(const std::string& token, const std::string& id, std::int64_t version);
    Page<User> ListTeamMembers(const std::string& token, const std::string& id, int limit,
                               const std::optional<std::string>& cursor);
    Team SetTeamMember(const std::string& token, const std::string& id, const std::string& user_id,
                       std::int64_t version, bool present);
    Grant CreateGrant(const std::string& token, const std::string& project_id,
                      const std::string& subject_type, const std::string& subject_id, const std::string& role);
    Page<Grant> ListGrants(const std::string& token, const std::string& project_id, int limit,
                           const std::optional<std::string>& cursor);
    void DeleteGrant(const std::string& token, const std::string& id, std::int64_t version);
    std::vector<std::string> ProjectCapabilities(const std::string& token, const std::string& id);
    Project CreateProject(const std::string& token, const std::string& slug,
                          const std::string& name, const std::string& description);
    Project GetProject(const std::string& token, const std::string& id);
    ProjectPage ListProjects(const std::string& token, int limit,
                             const std::optional<std::string>& cursor,
                             const std::string& q = "", bool deleted = false);
    Project UpdateProject(const std::string& token, const std::string& id,
                          std::int64_t expected_version,
                          const std::optional<std::string>& name,
                          const std::optional<std::string>& description);
    void DeleteProject(const std::string& token, const std::string& id,
                       std::int64_t expected_version);
    Project RestoreProject(const std::string& token, const std::string& id,
                           std::int64_t expected_version);
    void PurgeProject(const std::string& token, const std::string& id);
    Repository CreateRepository(const std::string& token, const std::string& project_id,
                                const std::string& slug, const std::string& name,
                                const std::string& description, const std::string& default_branch);
    Page<Repository> ListRepositories(const std::string& token, const std::string& project_id,
                                      int limit, const std::optional<std::string>& cursor);
    Page<Repository> ListDeletedRepositories(const std::string& token, const std::string& project_id,
                                             int limit, const std::optional<std::string>& cursor);
    Repository GetRepository(const std::string& token, const std::string& id);
    Repository UpdateRepository(const std::string& token, const std::string& id,
                                std::int64_t expected_version,
                                const std::optional<std::string>& name,
                                const std::optional<std::string>& slug,
                                const std::optional<std::string>& description,
                                const std::optional<std::string>& default_branch);
    Repository ArchiveRepository(const std::string& token, const std::string& id,
                                 std::int64_t expected_version);
    Repository RestoreRepository(const std::string& token, const std::string& id,
                                 std::int64_t expected_version);
    void DeleteRepository(const std::string& token, const std::string& id,
                          std::int64_t expected_version);
    Repository RecoverRepository(const std::string& token, const std::string& id,
                                 std::int64_t expected_version);
    int PurgeDeletedRepositories(std::int64_t cutoff_ms);
    repository::RepositoryReconcile ReconcileRepository(const std::string& id, bool accept_current);
    repository::GitHttpResponse ServeGit(const std::string& token, const std::string& id,
                                         bool write, const repository::GitHttpRequest& request);
    std::vector<GitRef> ListRepositoryRefs(const std::string& token, const std::string& id);
    GitRef CreateRepositoryRef(const std::string& token, const std::string& id,
                               const std::string& name, const std::string& oid);
    void DeleteRepositoryRef(const std::string& token, const std::string& id,
                             const std::string& name, const std::string& expected_oid);
    CommitPage ListRepositoryCommits(const std::string& token, const std::string& id,
                                     const std::optional<std::string>& ref, int limit,
                                     std::int64_t offset);
    CommitDetail GetRepositoryCommit(const std::string& token, const std::string& id,
                                     const std::string& oid);
    TreeListing GetRepositoryTree(const std::string& token, const std::string& id,
                                  const std::optional<std::string>& ref, const std::string& path);
    BlobContent GetRepositoryBlob(const std::string& token, const std::string& id,
                                  const std::string& oid);
    DiffResult GetRepositoryDiff(const std::string& token, const std::string& id,
                                 const std::string& base, const std::string& head);
    CommitReceipt CommitRepositoryChanges(const std::string& token, const std::string& id,
                                          const CommitCommand& command);
    CommitReceipt CommitKnowledgeChanges(const std::string& token, const std::string& id,
                                         const CommitCommand& command);
    KnowledgeTree GetKnowledgeTree(const std::string& token, const std::string& id,
                                   const std::optional<std::string>& ref);
    KnowledgePage GetKnowledgePage(const std::string& token, const std::string& id,
                                   const std::optional<std::string>& ref,
                                   const std::optional<std::string>& oid, const std::string& path);
    KnowledgeSearch SearchKnowledge(const std::string& token, const std::string& id,
                                    const std::string& query, int limit);
    GlobalKnowledgeSearch SearchAllKnowledge(const std::string& token, const std::string& query,
                                             int limit = 20);
    KnowledgeStatus GetKnowledgeStatus(const std::string& token, const std::string& id);
    KnowledgeStatus ReindexKnowledge(const std::string& token, const std::string& id);
    CreatedJobRunner CreateJobRunner(const std::string& token, const std::string& name,
                                      const std::string& platform = "",
                                      const std::string& labels_json = "{}");
    Page<JobRunner> ListJobRunners(const std::string& token, int limit,
                                   const std::optional<std::string>& cursor);
    JobRunner GetJobRunner(const std::string& token, const std::string& id);
    JobRunner UpdateJobRunner(const std::string& token, const std::string& id, std::int64_t version,
        const std::optional<std::string>& name, const std::optional<std::string>& platform,
        const std::optional<std::string>& labels_json, const std::optional<std::int64_t>& max_concurrency,
        const std::optional<std::string>& status);
    JobRunner RestoreJobRunner(const std::string& token, const std::string& id, std::int64_t version);
    void PurgeJobRunner(const std::string& token, const std::string& id);
    CreatedJobRunner RotateJobRunnerCredential(const std::string& token, const std::string& id,
                                               std::int64_t version);
    Page<JobAttempt> ListRunnerAttempts(const std::string& token, const std::string& id,
                                        int limit, const std::optional<std::string>& cursor);
    Job CreateBuildJob(const std::string& token, const std::string& repository_id,
                       const std::string& commit_oid, const std::string& pipeline_path,
                       const std::string& pipeline_json);
    std::string ReadRepositoryFile(const std::string& token, const std::string& repository_id,
                                   const std::string& commit_oid, const std::string& path);
    Page<Job> ListRepositoryJobs(const std::string& token, const std::string& repository_id,
                                 int limit, const std::optional<std::string>& cursor);
    Job GetJob(const std::string& token, const std::string& id);
    Page<JobLog> ListJobLogs(const std::string& token, const std::string& id,
                             std::int64_t after, int limit);
    Job CancelJob(const std::string& token, const std::string& id);
    Page<JobArtifact> ListJobArtifacts(const std::string& token, const std::string& id);
    JobArtifact GetJobArtifact(const std::string& token, const std::string& id);
    std::optional<ClaimedJob> ClaimJob(const std::string& runner_token);
    void StartJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                         std::int64_t fencing_token);
    bool HeartbeatJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                             std::int64_t fencing_token);
    void AppendJobLog(const std::string& runner_token, const std::string& attempt_id,
                      std::int64_t fencing_token, const JobLog& log);
    void FinishJobAttempt(const std::string& runner_token, const std::string& attempt_id,
                          std::int64_t fencing_token, const std::string& state, int exit_code,
                          const std::string& error_code, const std::string& error_message,
                          const std::string& result_json);
    std::string ArchiveJobSource(const std::string& runner_token, const std::string& attempt_id);
    JobArtifact StoreJobArtifact(const std::string& runner_token, const std::string& attempt_id,
                                 std::int64_t fencing_token, const std::string& name,
                                 std::string_view content);
    Release CreateRelease(const std::string& token, const std::string& repository_id,
                          const std::string& build_job_id, const std::string& version_label);
    Release GetRelease(const std::string& token, const std::string& id);
    Page<Release> ListRepositoryReleases(const std::string& token,
                                         const std::string& repository_id, int limit,
                                         const std::optional<std::string>& cursor);
    Environment CreateEnvironment(const std::string& token, const std::string& project_id,
                                  const std::string& slug, const std::string& name,
                                  const std::string& description, const std::string& target_platform,
                                  const std::string& target_labels_json);
    Page<Environment> ListProjectEnvironments(const std::string& token,
                                              const std::string& project_id, int limit,
                                              const std::optional<std::string>& cursor,
                                              const std::string& q = "");
    Environment GetEnvironment(const std::string& token, const std::string& id);
    Environment UpdateEnvironment(const std::string& token, const std::string& id,
                                  std::int64_t expected_version,
                                  const std::optional<std::string>& name,
                                  const std::optional<std::string>& description,
                                  const std::optional<std::string>& target_platform,
                                  const std::optional<std::string>& target_labels_json,
                                  const std::optional<std::string>& state);
    void DeleteEnvironment(const std::string& token, const std::string& id,
                           std::int64_t expected_version);
    Deployment CreateDeployment(const std::string& token, const std::string& environment_id,
                                const std::string& release_id);
    Deployment GetDeployment(const std::string& token, const std::string& id);
    Page<Deployment> ListEnvironmentDeployments(const std::string& token,
                                                const std::string& environment_id, int limit,
                                                const std::optional<std::string>& cursor);
    Deployment CancelDeployment(const std::string& token, const std::string& id,
                                std::int64_t expected_version);
    Deployment ReconcileDeployment(const std::string& token, const std::string& id,
                                   std::int64_t expected_version, const std::string& observed,
                                   const std::optional<std::string>& release_id);
    Deployment RollbackDeployment(const std::string& token, const std::string& id,
                                  std::int64_t expected_version);
    EnvironmentSshConfig GetEnvironmentSshConfig(const std::string& token,
                                                 const std::string& environment_id);
    EnvironmentSshConfig CreateEnvironmentSshConfig(const std::string& token,
                                                    const std::string& environment_id,
                                                    const std::string& host, std::int64_t port,
                                                    const std::string& username, bool enabled);
    EnvironmentSshConfig UpdateEnvironmentSshConfig(
        const std::string& token, const std::string& environment_id,
        std::int64_t expected_version, const std::optional<std::string>& host,
        const std::optional<std::int64_t>& port, const std::optional<std::string>& username,
        const std::optional<bool>& enabled);
    void DeleteEnvironmentSshConfig(const std::string& token, const std::string& environment_id,
                                    std::int64_t expected_version);
    IssuedSshCertificate IssueEnvironmentSshCertificate(
        const std::string& token, const std::string& environment_id,
        const std::string& public_key, const std::optional<std::int64_t>& ttl_seconds);
    Page<SshCertificate> ListEnvironmentSshCertificates(
        const std::string& token, const std::string& environment_id, int limit,
        const std::optional<std::string>& cursor);
    SshCaInfo GetSshCa(const std::string& token);
    struct ChunkedUploadSession {
        std::string upload_id;
        std::int64_t uploaded_bytes{};
        std::int64_t total_size{};
        std::int64_t chunk_size{};
        std::int64_t max_size{};
    };
    Attachment CreateAttachment(const std::string& token, const std::string& repository_id,
                                const std::string& kind, const std::string& display_name,
                                const std::string& content_type, std::string_view content);
    ChunkedUploadSession InitAttachmentUpload(const std::string& token,
                                              const std::string& repository_id,
                                              const std::string& display_name,
                                              const std::string& content_type,
                                              std::int64_t total_size);
    std::int64_t GetAttachmentUploadOffset(const std::string& token,
                                           const std::string& repository_id,
                                           const std::string& upload_id);
    std::int64_t AppendAttachmentUploadChunk(const std::string& token,
                                             const std::string& repository_id,
                                             const std::string& upload_id,
                                             std::int64_t offset, std::string_view chunk);
    Attachment CompleteAttachmentUpload(const std::string& token,
                                        const std::string& repository_id,
                                        const std::string& upload_id,
                                        const std::string& display_name,
                                        const std::string& content_type,
                                        std::int64_t expected_size);
    Page<Attachment> ListAttachments(const std::string& token, const std::string& repository_id,
                                     int limit, const std::optional<std::string>& cursor,
                                     bool deleted = false);
    Attachment GetAttachment(const std::string& token, const std::string& id);
    AttachmentContent OpenAttachmentContent(const std::string& token, const std::string& id);
    void DeleteAttachment(const std::string& token, const std::string& id,
                          std::int64_t expected_version);
    Attachment RestoreAttachment(const std::string& token, const std::string& id,
                                 std::int64_t expected_version);
    void PurgeAttachment(const std::string& token, const std::string& id);
    int PurgeDeletedAttachments(std::int64_t cutoff_ms);
    Readiness Ready();
    Page<AuditEvent> ListAudit(const std::string& token, const AuditQuery& query);
    // Transport rejection metadata only; best-effort and never changes the response.
    void RecordRequestFailure(const std::string& transport, int status) noexcept;

private:
    Attachment AccessAttachment(const std::string& token, const std::string& id,
                                const std::string& action, Repository* repository = nullptr);
    CommitReceipt CommitChanges(const std::string& token, const std::string& id,
                                 const CommitCommand& command, bool knowledge_only);
    Deployment QueueDeployment(const std::string& token, const Environment& environment,
                               const Release& release, const std::string& action,
                               const std::string& manifest);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
