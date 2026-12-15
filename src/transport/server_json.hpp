#pragma once

#include "attachment/store.hpp"
#include "knowledge/index.hpp"
#include "repository/git.hpp"

#include <json/value.h>

namespace hub::transport {

Json::Value UserJson(const User& user);
Json::Value ServiceAccountJson(const ServiceAccount& account);
Json::Value AgentTokenJson(const AgentToken& token);
Json::Value CreatedAgentTokenJson(const CreatedAgentToken& created);
Json::Value JobRunnerJson(const JobRunner& runner);
Json::Value CreatedJobRunnerJson(const CreatedJobRunner& created);
Json::Value JobJson(const Job& job);
Json::Value JobLogJson(const JobLog& log);
Json::Value JobArtifactJson(const JobArtifact& artifact);
Json::Value JobAttemptJson(const JobAttempt& attempt);
Json::Value ClaimedJobJson(const ClaimedJob& claimed);
Json::Value ProjectJson(const Project& project);
Json::Value TeamJson(const Team& team);
Json::Value RepositoryJson(const Repository& repository);
Json::Value GrantJson(const Grant& grant);
Json::Value GitRefJson(const GitRef& ref);
Json::Value GitCommitJson(const GitCommit& commit);
Json::Value CommitStatsJson(const CommitStats& stats);
Json::Value FileChangeJson(const GitFileChange& change);
Json::Value FileChangesJson(const std::vector<GitFileChange>& files);
Json::Value CommitPageJson(const CommitPage& page);
Json::Value CommitDetailJson(const CommitDetail& detail);
Json::Value TreeListingJson(const TreeListing& listing);
Json::Value BlobJson(const BlobContent& blob);
Json::Value DiffJson(const DiffResult& diff);
Json::Value CommitReceiptJson(const CommitReceipt& receipt);
Json::Value KnowledgeTreeJson(const KnowledgeTree& tree);
Json::Value KnowledgePageJson(const KnowledgePage& page);
Json::Value KnowledgeSearchJson(const KnowledgeSearch& search);
Json::Value GlobalKnowledgeSearchJson(const GlobalKnowledgeSearch& search);
Json::Value KnowledgeStatusJson(const KnowledgeStatus& status);
Json::Value AttachmentJson(const Attachment& attachment);
Json::Value ReleaseJson(const Release& release);
Json::Value EnvironmentJson(const Environment& environment);
Json::Value DeploymentEventJson(const DeploymentEvent& event);
Json::Value DeploymentJson(const Deployment& deployment);
Json::Value EnvironmentSshConfigJson(const EnvironmentSshConfig& config);
Json::Value SshCertificateJson(const SshCertificate& certificate);
Json::Value IssuedSshCertificateJson(const IssuedSshCertificate& issued);
Json::Value SshCaJson(const SshCaInfo& info);

}
