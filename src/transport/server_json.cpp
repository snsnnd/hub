#include "transport/server_json.hpp"

#include "platform/crypto.hpp"

#include <json/reader.h>
#include <sstream>

namespace hub::transport {

Json::Value UserJson(const User& user) {
    Json::Value body(Json::objectValue);
    body["id"] = user.id;
    body["username"] = user.username;
    body["is_admin"] = user.is_admin;
    body["active"] = user.active;
    body["deleted"] = user.deleted;
    body["version"] = Json::Int64(user.version);
    body["created_at"] = platform::FormatTime(user.created_at);
    return body;
}

Json::Value ServiceAccountJson(const ServiceAccount& account) {
    Json::Value body(Json::objectValue);
    body["id"] = account.id;
    body["name"] = account.name;
    body["description"] = account.description;
    body["active"] = account.active;
    body["version"] = Json::Int64(account.version);
    body["created_at"] = platform::FormatTime(account.created_at);
    return body;
}

Json::Value AgentTokenJson(const AgentToken& token) {
    Json::Value body(Json::objectValue);
    body["id"] = token.id;
    body["service_account_id"] = token.service_account_id;
    body["name"] = token.name;
    body["scopes"] = Json::Value(Json::arrayValue);
    for (const auto& scope : token.scopes) body["scopes"].append(scope);
    body["project_ids"] = Json::Value(Json::arrayValue);
    for (const auto& id : token.project_ids) body["project_ids"].append(id);
    body["repository_ids"] = Json::Value(Json::arrayValue);
    for (const auto& id : token.repository_ids) body["repository_ids"].append(id);
    body["expires_at"] = token.expires_at ? Json::Value(platform::FormatTime(token.expires_at))
                                      : Json::Value();
    body["revoked_at"] = token.revoked_at ? Json::Value(platform::FormatTime(token.revoked_at))
                                          : Json::Value();
    body["created_at"] = platform::FormatTime(token.created_at);
    return body;
}

Json::Value CreatedAgentTokenJson(const CreatedAgentToken& created) {
    auto body = AgentTokenJson(created.token);
    body["access_token"] = created.access_token;
    body["token_type"] = "Bearer";
    return body;
}

Json::Value JobRunnerJson(const JobRunner& runner) {
    Json::Value body(Json::objectValue);
    body["id"] = runner.id;
    body["name"] = runner.name;
    body["status"] = runner.status;
    body["platform"] = runner.platform;
    Json::CharReaderBuilder reader;
    std::string errors;
    std::istringstream labels(runner.labels_json);
    if (!Json::parseFromStream(reader, labels, &body["labels"], &errors)) {
        body["labels"] = Json::Value(Json::objectValue);
    }
    body["max_concurrency"] = Json::Int64(runner.max_concurrency);
    body["version"] = Json::Int64(runner.version);
    body["last_seen_at"] = runner.last_seen_at ? Json::Value(platform::FormatTime(runner.last_seen_at))
                                               : Json::Value();
    body["created_at"] = platform::FormatTime(runner.created_at);
    return body;
}

Json::Value CreatedJobRunnerJson(const CreatedJobRunner& created) {
    auto body = JobRunnerJson(created.runner);
    body["access_token"] = created.access_token;
    body["token_type"] = "Bearer";
    return body;
}

Json::Value JobJson(const Job& job) {
    Json::Value body(Json::objectValue);
    body["id"] = job.id;
    body["kind"] = job.kind;
    body["repository_id"] = job.repository_id;
    body["actor_id"] = job.actor_kind == "user" ? job.actor_id : "service_account:" + job.actor_id;
    body["actor"]["kind"] = job.actor_kind;
    body["actor"]["id"] = job.actor_id;
    body["commit_oid"] = job.commit_oid;
    body["pipeline_path"] = job.pipeline_path;
    body["state"] = job.state;
    body["attempt"] = Json::Int64(job.attempt);
    body["max_attempts"] = Json::Int64(job.max_attempts);
    body["cancel_requested"] = job.cancel_requested;
    body["error_code"] = job.error_code;
    body["error_message"] = job.error_message;
    body["created_at"] = platform::FormatTime(job.created_at);
    body["started_at"] = job.started_at ? Json::Value(platform::FormatTime(job.started_at)) : Json::Value();
    body["finished_at"] = job.finished_at ? Json::Value(platform::FormatTime(job.finished_at)) : Json::Value();
    return body;
}

Json::Value JobLogJson(const JobLog& log) {
    Json::Value body(Json::objectValue);
    body["sequence"] = Json::Int64(log.sequence);
    body["stream"] = log.stream;
    body["text"] = log.text;
    body["created_at"] = platform::FormatTime(log.created_at);
    return body;
}

Json::Value JobArtifactJson(const JobArtifact& artifact) {
    Json::Value body(Json::objectValue);
    body["id"] = artifact.id;
    body["job_id"] = artifact.job_id;
    body["attempt_id"] = artifact.attempt_id;
    body["name"] = artifact.name;
    body["size"] = Json::Int64(artifact.size);
    body["sha256"] = artifact.sha256;
    body["created_at"] = platform::FormatTime(artifact.created_at);
    body["download_url"] = "/api/v1/artifacts/" + artifact.id + "/content";
    return body;
}

Json::Value JobAttemptJson(const JobAttempt& attempt) {
    Json::Value body(Json::objectValue);
    body["id"] = attempt.id;
    body["job_id"] = attempt.job_id;
    body["attempt_no"] = Json::Int64(attempt.attempt_no);
    body["runner_id"] = attempt.runner_id;
    body["state"] = attempt.state;
    body["fencing_token"] = Json::Int64(attempt.fencing_token);
    body["leased_at"] = platform::FormatTime(attempt.leased_at);
    body["lease_expires_at"] = platform::FormatTime(attempt.lease_expires_at);
    body["last_heartbeat_at"] = attempt.last_heartbeat_at
        ? Json::Value(platform::FormatTime(attempt.last_heartbeat_at)) : Json::Value();
    body["started_at"] = attempt.started_at
        ? Json::Value(platform::FormatTime(attempt.started_at)) : Json::Value();
    return body;
}

Json::Value ClaimedJobJson(const ClaimedJob& claimed) {
    auto body = JobJson(claimed.job);
    Json::Value attempt(Json::objectValue);
    attempt["id"] = claimed.attempt.id;
    attempt["job_id"] = claimed.attempt.job_id;
    attempt["attempt_no"] = Json::Int64(claimed.attempt.attempt_no);
    attempt["runner_id"] = claimed.attempt.runner_id;
    attempt["fencing_token"] = Json::Int64(claimed.attempt.fencing_token);
    attempt["lease_expires_at"] = platform::FormatTime(claimed.attempt.lease_expires_at);
    body["attempt_detail"] = attempt;
    body["pipeline_json"] = claimed.pipeline_json;
    return body;
}

Json::Value ProjectJson(const Project& project) {
    Json::Value body(Json::objectValue);
    body["id"] = project.id;
    body["slug"] = project.slug;
    body["name"] = project.name;
    body["description"] = project.description;
    body["state"] = project.state;
    body["version"] = Json::Int64(project.version);
    body["created_at"] = platform::FormatTime(project.created_at);
    return body;
}

Json::Value TeamJson(const Team& team) {
    Json::Value body(Json::objectValue);
    body["id"] = team.id;
    body["name"] = team.name;
    body["description"] = team.description;
    body["version"] = Json::Int64(team.version);
    body["created_at"] = platform::FormatTime(team.created_at);
    return body;
}

Json::Value RepositoryJson(const Repository& repository) {
    Json::Value body(Json::objectValue);
    body["id"] = repository.id;
    body["project_id"] = repository.project_id;
    body["slug"] = repository.slug;
    body["name"] = repository.name;
    body["description"] = repository.description;
    body["default_branch"] = repository.default_branch;
    body["object_format"] = repository.object_format;
    body["state"] = repository.state;
    body["version"] = Json::Int64(repository.version);
    body["created_by"] = repository.created_by;
    body["created_at"] = platform::FormatTime(repository.created_at);
    body["clone_url"] = "/git/" + repository.id + ".git";
    return body;
}

Json::Value GrantJson(const Grant& grant) {
    Json::Value body(Json::objectValue);
    body["id"] = grant.id;
    body["subject_type"] = grant.subject_type;
    body["subject_id"] = grant.subject_id;
    body["resource_type"] = grant.resource_type;
    body["resource_id"] = grant.resource_id;
    body["role"] = grant.role;
    body["version"] = Json::Int64(grant.version);
    body["created_at"] = platform::FormatTime(grant.created_at);
    return body;
}

Json::Value GitRefJson(const GitRef& ref) {
    Json::Value body(Json::objectValue);
    body["name"] = ref.name;
    body["type"] = ref.type;
    body["oid"] = ref.oid;
    return body;
}

Json::Value GitCommitJson(const GitCommit& commit) {
    Json::Value body(Json::objectValue);
    body["oid"] = commit.oid;
    body["parents"] = Json::Value(Json::arrayValue);
    for (const auto& parent : commit.parents) {
        body["parents"].append(parent);
    }
    body["author_name"] = commit.author_name;
    body["author_email"] = commit.author_email;
    body["authored_at"] = platform::FormatTime(commit.authored_at);
    body["committer_name"] = commit.committer_name;
    body["committer_email"] = commit.committer_email;
    body["committed_at"] = platform::FormatTime(commit.committed_at);
    body["subject"] = commit.subject;
    return body;
}

Json::Value CommitStatsJson(const CommitStats& stats) {
    Json::Value body(Json::objectValue);
    body["files_changed"] = Json::Int64(stats.files_changed);
    body["insertions"] = Json::Int64(stats.insertions);
    body["deletions"] = Json::Int64(stats.deletions);
    return body;
}

Json::Value FileChangeJson(const GitFileChange& change) {
    Json::Value body(Json::objectValue);
    body["path"] = change.path;
    body["old_path"] = change.old_path ? Json::Value(*change.old_path) : Json::Value();
    body["status"] = change.status;
    body["insertions"] = Json::Int64(change.insertions);
    body["deletions"] = Json::Int64(change.deletions);
    body["binary"] = change.binary;
    return body;
}

Json::Value FileChangesJson(const std::vector<GitFileChange>& files) {
    Json::Value body(Json::arrayValue);
    for (const auto& file : files) {
        body.append(FileChangeJson(file));
    }
    return body;
}

Json::Value CommitPageJson(const CommitPage& page) {
    Json::Value body(Json::objectValue);
    body["items"] = Json::Value(Json::arrayValue);
    for (const auto& commit : page.items) {
        body["items"].append(GitCommitJson(commit));
    }
    body["next_offset"] = page.next_offset ? Json::Value(Json::Int64(*page.next_offset)) : Json::Value();
    return body;
}

Json::Value CommitDetailJson(const CommitDetail& detail) {
    auto body = GitCommitJson(detail.commit);
    body["message"] = detail.message;
    body["stats"] = CommitStatsJson(detail.stats);
    body["files"] = FileChangesJson(detail.files);
    return body;
}

Json::Value TreeListingJson(const TreeListing& listing) {
    Json::Value body(Json::objectValue);
    body["ref"] = listing.ref;
    body["oid"] = listing.oid;
    body["path"] = listing.path;
    body["items"] = Json::Value(Json::arrayValue);
    for (const auto& entry : listing.items) {
        Json::Value item(Json::objectValue);
        item["name"] = entry.name;
        item["path"] = entry.path;
        item["type"] = entry.type;
        item["mode"] = entry.mode;
        item["oid"] = entry.oid;
        item["size"] = entry.size ? Json::Value(Json::Int64(*entry.size)) : Json::Value();
        body["items"].append(item);
    }
    body["truncated"] = listing.truncated;
    return body;
}

Json::Value BlobJson(const BlobContent& blob) {
    Json::Value body(Json::objectValue);
    body["oid"] = blob.oid;
    body["size"] = Json::Int64(blob.size);
    body["encoding"] = "base64";
    body["content"] = blob.content_base64;
    return body;
}

Json::Value DiffJson(const DiffResult& diff) {
    Json::Value body(Json::objectValue);
    body["base"]["ref"] = diff.base_ref;
    body["base"]["oid"] = diff.base_oid;
    body["head"]["ref"] = diff.head_ref;
    body["head"]["oid"] = diff.head_oid;
    body["stats"] = CommitStatsJson(diff.stats);
    body["files"] = FileChangesJson(diff.files);
    body["patch"] = diff.patch;
    return body;
}

Json::Value CommitReceiptJson(const CommitReceipt& receipt) {
    Json::Value body(Json::objectValue);
    body["operation_id"] = receipt.operation_id;
    body["commit_oid"] = receipt.commit_oid;
    body["head_oid"] = receipt.head_oid;
    return body;
}

Json::Value KnowledgeTreeJson(const KnowledgeTree& tree) {
    Json::Value body(Json::objectValue);
    body["ref"] = tree.ref;
    body["resolved_oid"] = tree.resolved_oid ? Json::Value(*tree.resolved_oid) : Json::Value();
    body["root"] = tree.root;
    body["items"] = Json::Value(Json::arrayValue);
    for (const auto& entry : tree.items) {
        Json::Value item(Json::objectValue);
        item["path"] = entry.path;
        item["name"] = entry.name;
        item["type"] = entry.type;
        item["size"] = Json::Int64(entry.size);
        body["items"].append(item);
    }
    body["truncated"] = tree.truncated;
    return body;
}

Json::Value KnowledgePageJson(const KnowledgePage& page) {
    Json::Value body(Json::objectValue);
    body["ref"] = page.ref;
    body["source_oid"] = page.source_oid;
    body["path"] = page.path;
    body["title"] = page.title;
    body["blob_oid"] = page.blob_oid;
    body["size"] = Json::Int64(page.size);
    body["content"] = page.content;
    return body;
}

namespace {
Json::Value KnowledgeHitJson(const KnowledgeHit& hit) {
    Json::Value item(Json::objectValue);
    item["path"] = hit.path;
    item["title"] = hit.title;
    item["snippet"] = hit.snippet;
    item["score"] = hit.score;
    item["source_oid"] = hit.source_oid;
    return item;
}
} // namespace

Json::Value KnowledgeSearchJson(const KnowledgeSearch& search) {
    Json::Value body(Json::objectValue);
    body["query"] = search.query;
    body["status"] = search.status;
    body["indexed_oid"] = search.indexed_oid ? Json::Value(*search.indexed_oid) : Json::Value();
    body["hits"] = Json::Value(Json::arrayValue);
    for (const auto& hit : search.hits) body["hits"].append(KnowledgeHitJson(hit));
    return body;
}

Json::Value GlobalKnowledgeSearchJson(const GlobalKnowledgeSearch& search) {
    Json::Value body(Json::objectValue);
    body["query"] = search.query;
    body["limit"] = search.limit;
    body["hits"] = Json::Value(Json::arrayValue);
    for (const auto& hit : search.hits) {
        auto item = KnowledgeHitJson(hit);
        item["repository_id"] = hit.repository_id;
        item["project_id"] = hit.project_id;
        item["repository_slug"] = hit.repository_slug;
        item["repository_name"] = hit.repository_name;
        item["blob_oid"] = hit.blob_oid;
        body["hits"].append(item);
    }
    return body;
}

Json::Value KnowledgeStatusJson(const KnowledgeStatus& status) {
    Json::Value body(Json::objectValue);
    body["status"] = status.status;
    body["indexed_oid"] = status.indexed_oid ? Json::Value(*status.indexed_oid) : Json::Value();
    body["current_oid"] = status.current_oid ? Json::Value(*status.current_oid) : Json::Value();
    body["root"] = status.root;
    body["page_count"] = Json::Int64(status.page_count);
    body["indexed_at"] =
        status.indexed_at > 0 ? Json::Value(platform::FormatTime(status.indexed_at)) : Json::Value();
    body["last_error"] = status.last_error;
    return body;
}

Json::Value AttachmentJson(const Attachment& attachment) {
    Json::Value body(Json::objectValue);
    body["id"] = attachment.id;
    body["repository_id"] = attachment.repository_id;
    body["kind"] = attachment.kind;
    body["display_name"] = attachment.display_name;
    body["content_type"] = attachment.content_type;
    body["size"] = Json::Int64(attachment.size);
    body["sha256"] = attachment.sha256;
    body["state"] = attachment.state;
    body["creator_id"] = attachment.creator_kind == "user"
                             ? attachment.creator_id : "service_account:" + attachment.creator_id;
    body["creator"]["kind"] = attachment.creator_kind;
    body["creator"]["id"] = attachment.creator_id;
    body["created_at"] = platform::FormatTime(attachment.created_at);
    body["version"] = Json::Int64(attachment.version);
    body["download_url"] = "/api/v1/attachments/" + attachment.id + "/content";
    return body;
}

namespace {
Json::Value ParseJsonObjectOrEmpty(const std::string& text) {
    Json::CharReaderBuilder builder;
    builder["collectComments"] = false;
    Json::Value value;
    std::string errors;
    std::istringstream input(text);
    if (!Json::parseFromStream(builder, input, &value, &errors) || !value.isObject()) {
        return Json::Value(Json::objectValue);
    }
    return value;
}
} // namespace

Json::Value ReleaseJson(const Release& release) {
    Json::Value body(Json::objectValue);
    body["id"] = release.id;
    body["repository_id"] = release.repository_id;
    body["commit_oid"] = release.commit_oid;
    body["build_job_id"] = release.build_job_id;
    body["version_label"] = release.version_label;
    body["state"] = release.state;
    body["artifacts"] = Json::Value(Json::arrayValue);
    for (const auto& artifact : release.artifacts) {
        Json::Value item(Json::objectValue);
        item["artifact_id"] = artifact.artifact_id;
        item["name"] = artifact.name;
        item["size"] = Json::Int64(artifact.size);
        item["sha256"] = artifact.sha256;
        body["artifacts"].append(item);
    }
    body["manifest"] = ParseJsonObjectOrEmpty(release.manifest_json);
    body["created_by"]["kind"] = release.created_by_kind;
    body["created_by"]["id"] = release.created_by_id;
    body["created_by_id"] = release.created_by_kind == "user"
                                ? release.created_by_id
                                : "service_account:" + release.created_by_id;
    body["created_at"] = platform::FormatTime(release.created_at);
    return body;
}

Json::Value EnvironmentJson(const Environment& environment) {
    Json::Value body(Json::objectValue);
    body["id"] = environment.id;
    body["project_id"] = environment.project_id;
    body["slug"] = environment.slug;
    body["name"] = environment.name;
    body["description"] = environment.description;
    body["state"] = environment.state;
    body["version"] = Json::Int64(environment.version);
    body["target_platform"] = environment.target_platform;
    body["target_labels"] = ParseJsonObjectOrEmpty(environment.target_labels_json);
    body["current_release_id"] = environment.current_release_id
                                     ? Json::Value(*environment.current_release_id)
                                     : Json::Value();
    body["previous_release_id"] = environment.previous_release_id
                                      ? Json::Value(*environment.previous_release_id)
                                      : Json::Value();
    body["created_by"]["kind"] = environment.created_by_kind;
    body["created_by"]["id"] = environment.created_by_id;
    body["created_by_id"] = environment.created_by_kind == "user"
                                ? environment.created_by_id
                                : "service_account:" + environment.created_by_id;
    body["created_at"] = platform::FormatTime(environment.created_at);
    return body;
}

Json::Value DeploymentEventJson(const DeploymentEvent& event) {
    Json::Value body(Json::objectValue);
    body["sequence"] = Json::Int64(event.sequence);
    body["type"] = event.type;
    body["message"] = event.message;
    body["created_at"] = platform::FormatTime(event.created_at);
    return body;
}

Json::Value EnvironmentSshConfigJson(const EnvironmentSshConfig& config) {
    Json::Value body(Json::objectValue);
    body["environment_id"] = config.environment_id;
    body["enabled"] = config.enabled;
    body["host"] = config.host;
    body["port"] = Json::Int64(config.port);
    body["username"] = config.username;
    body["version"] = Json::Int64(config.version);
    body["updated_by"]["kind"] = config.updated_by_kind;
    body["updated_by"]["id"] = config.updated_by_id;
    body["updated_by_id"] = config.updated_by_kind == "user"
                                ? config.updated_by_id
                                : "service_account:" + config.updated_by_id;
    body["created_at"] = platform::FormatTime(config.created_at);
    body["updated_at"] = platform::FormatTime(config.updated_at);
    return body;
}

Json::Value SshCertificateJson(const SshCertificate& certificate) {
    Json::Value body(Json::objectValue);
    body["id"] = certificate.id;
    body["environment_id"] = certificate.environment_id;
    body["serial"] = Json::Int64(certificate.serial);
    body["key_id"] = certificate.key_id;
    body["principal"] = certificate.principal;
    body["public_key_fingerprint"] = certificate.public_key_fingerprint;
    body["valid_after"] = platform::FormatTime(certificate.valid_after * 1000);
    body["valid_before"] = platform::FormatTime(certificate.valid_before * 1000);
    body["issued_by"]["kind"] = certificate.issued_by_kind;
    body["issued_by"]["id"] = certificate.issued_by_id;
    body["issued_by_id"] = certificate.issued_by_kind == "user"
                               ? certificate.issued_by_id
                               : "service_account:" + certificate.issued_by_id;
    body["created_at"] = platform::FormatTime(certificate.created_at);
    return body;
}

Json::Value IssuedSshCertificateJson(const IssuedSshCertificate& issued) {
    auto body = SshCertificateJson(issued.record);
    body["certificate"] = issued.certificate;
    body["ca_public_key"] = issued.ca_public_key;
    body["host"] = issued.host;
    body["port"] = Json::Int64(issued.port);
    body["username"] = issued.username;
    body["ttl_seconds"] = Json::Int64(issued.ttl_seconds);
    body["expires_at"] = platform::FormatTime(issued.record.valid_before * 1000);
    return body;
}

Json::Value SshCaJson(const SshCaInfo& info) {
    Json::Value body(Json::objectValue);
    body["public_key"] = info.public_key;
    body["fingerprint"] = info.fingerprint;
    body["created_at"] = platform::FormatTime(info.created_at);
    return body;
}

Json::Value DeploymentJson(const Deployment& deployment) {
    Json::Value body(Json::objectValue);
    body["id"] = deployment.id;
    body["environment_id"] = deployment.environment_id;
    body["release_id"] = deployment.release_id;
    body["previous_release_id"] = deployment.previous_release_id
                                      ? Json::Value(*deployment.previous_release_id)
                                      : Json::Value();
    body["action"] = deployment.action;
    body["state"] = deployment.state;
    body["job_id"] = deployment.job_id ? Json::Value(*deployment.job_id) : Json::Value();
    body["requested_by"]["kind"] = deployment.requested_by_kind;
    body["requested_by"]["id"] = deployment.requested_by_id;
    body["requested_by_id"] = deployment.requested_by_kind == "user"
                                  ? deployment.requested_by_id
                                  : "service_account:" + deployment.requested_by_id;
    body["error_code"] = deployment.error_code;
    body["error_message"] = deployment.error_message;
    body["version"] = Json::Int64(deployment.version);
    body["created_at"] = platform::FormatTime(deployment.created_at);
    body["started_at"] = deployment.started_at
                             ? Json::Value(platform::FormatTime(deployment.started_at))
                             : Json::Value();
    body["finished_at"] = deployment.finished_at
                              ? Json::Value(platform::FormatTime(deployment.finished_at))
                              : Json::Value();
    body["events"] = Json::Value(Json::arrayValue);
    for (const auto& event : deployment.events) {
        body["events"].append(DeploymentEventJson(event));
    }
    return body;
}

}
