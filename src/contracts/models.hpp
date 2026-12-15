#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace hub {

struct User {
    std::string id;
    std::string username;
    bool is_admin{};
    std::int64_t created_at{};
    bool active{true};
    bool deleted{};
    std::int64_t version{1};
};

// Service accounts are not users and can never own human sessions.
struct ServiceAccount {
    std::string id;
    std::string name;
    std::string description;
    bool active{true};
    std::int64_t created_at{};
    std::int64_t version{1};
};

struct AgentToken {
    std::string id;
    std::string service_account_id;
    std::string name;
    std::vector<std::string> scopes;
    std::vector<std::string> project_ids;
    std::vector<std::string> repository_ids;
    std::int64_t expires_at{};
    std::int64_t revoked_at{};
    std::int64_t created_at{};
};

struct CreatedAgentToken {
    AgentToken token;
    std::string access_token; // Only create/rotate responses may serialize this field.
    std::int64_t account_version{1}; // Rotation response ETag, not token metadata.
};

struct Team {
    std::string id;
    std::string name;
    std::string description;
    std::int64_t version{1};
    std::int64_t created_at{};
};

struct Grant {
    std::string id;
    std::string subject_type;
    std::string subject_id;
    std::string resource_type{"project"};
    std::string resource_id;
    std::string role;
    std::int64_t version{1};
    std::int64_t created_at{};
};

template<typename T>
struct Page {
    std::vector<T> items;
    std::optional<std::string> next_cursor;
};

struct AuditEvent {
    std::int64_t sequence{};
    std::string id;
    std::string request_id;
    std::string actor_id; // Empty for unauthenticated/system operations.
    std::string action;
    std::string outcome; // success, denied, failure
    std::string target;
    std::int64_t occurred_at{};
};

struct AuditQuery {
    int limit{50};
    std::optional<std::string> cursor;
    std::optional<std::string> actor;
    std::optional<std::string> action;
    std::optional<std::string> outcome;
    std::optional<std::string> target;
};

struct Repository {
    std::string id;
    std::string project_id;
    std::string slug;
    std::string name;
    std::string description;
    std::string default_branch{"main"};
    std::string object_format{"sha1"};
    std::string state{"ready"};
    std::int64_t version{1};
    std::string created_by;
    std::int64_t created_at{};
};

struct Project {
    std::string id;
    std::string slug;
    std::string name;
    std::string description;
    std::string state{"active"};
    std::int64_t version{1};
    std::int64_t created_at{};
};

struct ProjectPage {
    std::vector<Project> items;
    std::optional<std::string> next_cursor;
};

struct LoginResponse {
    std::string access_token;
    std::int64_t expires_at{};
    User user;
};

struct Readiness {
    bool database{};
    bool fts5{};
    bool initialized{};
    bool git{};
};

struct GitRef {
    std::string name;
    std::string type;
    std::string oid;
};

struct GitCommit {
    std::string oid;
    std::vector<std::string> parents;
    std::string author_name;
    std::string author_email;
    std::int64_t authored_at{};
    std::string committer_name;
    std::string committer_email;
    std::int64_t committed_at{};
    std::string subject;
};

struct CommitPage {
    std::vector<GitCommit> items;
    std::optional<std::int64_t> next_offset;
};

struct GitFileChange {
    std::string path;
    std::optional<std::string> old_path;
    std::string status;
    std::int64_t insertions{};
    std::int64_t deletions{};
    bool binary{};
};

struct CommitStats {
    std::int64_t files_changed{};
    std::int64_t insertions{};
    std::int64_t deletions{};
};

struct CommitDetail {
    GitCommit commit;
    std::string message;
    CommitStats stats;
    std::vector<GitFileChange> files;
};

struct TreeEntry {
    std::string name;
    std::string path;
    std::string type;
    std::string mode;
    std::string oid;
    std::optional<std::int64_t> size;
};

struct TreeListing {
    std::string ref;
    std::string oid;
    std::string path;
    std::vector<TreeEntry> items;
    bool truncated{};
};

struct BlobContent {
    std::string oid;
    std::int64_t size{};
    std::string content_base64;
};

struct DiffResult {
    std::string base_ref;
    std::string base_oid;
    std::string head_ref;
    std::string head_oid;
    CommitStats stats;
    std::vector<GitFileChange> files;
    std::string patch;
};

struct CommitChange {
    std::string op;
    std::string path;
    std::string from;
    std::string content;
};

struct CommitCommand {
    std::string branch;
    std::optional<std::string> expected_head_oid;
    std::string message;
    std::vector<CommitChange> changes;
};

struct CommitReceipt {
    std::string operation_id;
    std::string commit_oid;
    std::string head_oid;
};

struct KnowledgeItem {
    std::string path;
    std::string name;
    std::string type{"page"};
    std::int64_t size{};
};

struct KnowledgeTree {
    std::string ref;
    std::optional<std::string> resolved_oid;
    std::string root;
    std::vector<KnowledgeItem> items;
    bool truncated{};
};

struct KnowledgePage {
    std::string ref;
    std::string source_oid;
    std::string path;
    std::string title;
    std::string blob_oid;
    std::int64_t size{};
    std::string content;
};

struct KnowledgeHit {
    std::string path;
    std::string title;
    std::string snippet;
    double score{};
    std::string source_oid;
};

struct KnowledgeSearch {
    std::string query;
    std::string status;
    std::optional<std::string> indexed_oid;
    std::vector<KnowledgeHit> hits;
};

struct GlobalKnowledgeHit : KnowledgeHit {
    std::string repository_id;
    std::string project_id;
    std::string repository_slug;
    std::string repository_name;
    std::string blob_oid;
};

struct GlobalKnowledgeSearch {
    std::string query;
    int limit{};
    std::vector<GlobalKnowledgeHit> hits;
};

struct KnowledgeStatus {
    std::string status;
    std::optional<std::string> indexed_oid;
    std::optional<std::string> current_oid;
    std::string root;
    std::int64_t page_count{};
    std::int64_t indexed_at{};
    std::string last_error;
};

struct Attachment {
    std::string id;
    std::string repository_id;
    std::string kind{"attachment"};
    std::string display_name;
    std::string object_key;
    std::string content_type{"application/octet-stream"};
    std::int64_t size{};
    std::string sha256;
    std::string state{"ready"};
    std::string creator_id;
    std::string creator_kind{"user"};
    std::int64_t created_at{};
    std::int64_t deleted_at{};
    std::int64_t version{1};
};

struct AttachmentContent {
    Attachment attachment;
    std::filesystem::path path;
};

struct JobRunner {
    std::string id;
    std::string name;
    std::string status{"ready"};
    std::string labels_json{"{}"};
    std::int64_t max_concurrency{1};
    std::int64_t version{1};
    std::int64_t last_seen_at{};
    std::int64_t created_at{};
    std::string platform;
};

struct CreatedJobRunner {
    JobRunner runner;
    std::string access_token;
};

struct Job {
    std::string id;
    std::string kind{"build"};
    std::string repository_id;
    std::string actor_id;
    std::string commit_oid;
    std::string pipeline_path;
    std::string state{"queued"};
    std::int64_t attempt{};
    std::int64_t max_attempts{1};
    std::string lease_owner;
    std::int64_t lease_expires_at{};
    std::int64_t fencing_token{};
    bool cancel_requested{};
    std::string error_code;
    std::string error_message;
    std::int64_t created_at{};
    std::int64_t started_at{};
    std::int64_t finished_at{};
    std::string actor_kind{"user"};
};

struct JobAttempt {
    std::string id;
    std::string job_id;
    std::int64_t attempt_no{};
    std::string runner_id;
    std::string state{"leased"};
    std::int64_t fencing_token{};
    std::int64_t leased_at{};
    std::int64_t lease_expires_at{};
    std::int64_t last_heartbeat_at{};
    std::int64_t started_at{};
    std::int64_t finished_at{};
    std::int64_t exit_code{-1};
    std::string error_code;
    std::string result_json{"{}"};
};

struct ClaimedJob {
    Job job;
    JobAttempt attempt;
    std::string pipeline_json;
};

struct JobLog {
    std::int64_t sequence{};
    std::string stream;
    std::string text;
    std::int64_t created_at{};
};

struct JobArtifact {
    std::string id;
    std::string job_id;
    std::string attempt_id;
    std::string name;
    std::int64_t size{};
    std::string sha256;
    std::int64_t created_at{};
    std::filesystem::path path;
};

struct DomainEvent {
    std::string id;
    std::string type;
    std::string aggregate_id;
    std::int64_t aggregate_version{};
    std::string actor_id;
    std::int64_t occurred_at{};
    std::string payload_json{"{}"};
};

struct ReleaseArtifact {
    std::string artifact_id;
    std::string name;
    std::int64_t size{};
    std::string sha256;
};

struct Release {
    std::string id;
    std::string repository_id;
    std::string commit_oid;
    std::string build_job_id;
    std::string version_label;
    std::string state{"published"};
    std::string manifest_json{"{}"};
    std::vector<ReleaseArtifact> artifacts;
    std::string created_by_id;
    std::string created_by_kind{"user"};
    std::int64_t created_at{};
};

struct Environment {
    std::string id;
    std::string project_id;
    std::string slug;
    std::string name;
    std::string description;
    std::string state{"active"};
    std::int64_t version{1};
    std::string target_platform;
    std::string target_labels_json{"{}"};
    std::optional<std::string> current_release_id;
    std::optional<std::string> previous_release_id;
    std::string created_by_id;
    std::string created_by_kind{"user"};
    std::int64_t created_at{};
};

struct DeploymentEvent {
    std::int64_t sequence{};
    std::string type;
    std::string message;
    std::int64_t created_at{};
};

struct Deployment {
    std::string id;
    std::string environment_id;
    std::string release_id;
    std::optional<std::string> previous_release_id;
    std::string action{"deploy"};
    std::string state{"queued"};
    std::optional<std::string> job_id;
    std::string requested_by_id;
    std::string requested_by_kind{"user"};
    std::string error_code;
    std::string error_message;
    std::int64_t version{1};
    std::int64_t created_at{};
    std::int64_t started_at{};
    std::int64_t finished_at{};
    std::vector<DeploymentEvent> events;
};

// SSH configuration and short-lived certificate metadata. Certificate blobs are
// never persisted; only the metadata needed for audit and listing is stored.
struct EnvironmentSshConfig {
    std::string environment_id;
    bool enabled{true};
    std::string host;
    std::int64_t port{22};
    std::string username;
    std::int64_t version{1};
    std::string updated_by_kind{"user"};
    std::string updated_by_id;
    std::int64_t created_at{};
    std::int64_t updated_at{};
};

struct SshCertificate {
    std::int64_t serial{};
    std::string id;
    std::string environment_id;
    std::string key_id;
    std::string principal;
    std::string public_key_fingerprint;
    // Certificate validity is stored as whole Unix seconds to match the
    // OpenSSH wire format; created_at remains milliseconds like other models.
    std::int64_t valid_after{};
    std::int64_t valid_before{};
    std::string issued_by_kind{"user"};
    std::string issued_by_id;
    std::int64_t created_at{};
};

struct IssuedSshCertificate {
    SshCertificate record;
    std::string certificate;
    std::string ca_public_key;
    std::string host;
    std::int64_t port{};
    std::string username;
    std::int64_t ttl_seconds{};
};

struct SshCaInfo {
    std::string public_key;
    std::string fingerprint;
    std::int64_t created_at{};
};

}
