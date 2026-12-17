#include "automation/store.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace hub::automation {
namespace {

[[noreturn]] void InvalidRouting() {
    throw ApiError(400, "INVALID_ARGUMENT", "Invalid runner platform or labels");
}

bool IsRoutingName(const std::string& value) {
    const auto alnum = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    return !value.empty() && value.size() <= 64 && alnum(value.front()) &&
           std::all_of(value.begin(), value.end(), [&](unsigned char c) {
               return alnum(c) || c == '_' || c == '.' || c == '-';
           });
}

void RequireJsonObject(sqlite3* db, const std::string& json) {
    // SQLite JSON string extraction truncates at decoded NUL, so reject it before
    // decoding rather than silently accepting/matching a shortened key or value.
    for (std::size_t i = 0; i < json.size(); ++i) {
        if (json[i] == '\0') InvalidRouting();
        if (json[i] == '\\' && i + 1 < json.size()) {
            ++i;
            if (json[i] == 'u' && json.compare(i + 1, 4, "0000") == 0) InvalidRouting();
        }
    }
    // CASE keeps malformed JSON away from json_type (which would raise an SQL error).
    platform::Statement check(db,
        "SELECT CASE WHEN json_valid(?) THEN json_type(?)='object' ELSE 0 END");
    check.Bind(1, json); check.Bind(2, json);
    if (!check.Step() || check.Int64(0) != 1) InvalidRouting();
}

using Labels = std::map<std::string, std::string>;

Labels ReadLabels(sqlite3* db, const std::string& json) {
    if (json.size() > 16 * 1024) InvalidRouting();
    RequireJsonObject(db, json);
    platform::Statement query(db, "SELECT key,type,value FROM json_each(?)");
    query.Bind(1, json);
    Labels labels;
    while (query.Step()) {
        const auto key = query.Text(0);
        const auto value = query.Text(2);
        if (query.Text(1) != "text" || !IsRoutingName(key) || value.size() > 256 ||
            std::any_of(value.begin(), value.end(), [](unsigned char c) {
                return c < 0x20 || c == 0x7f;
            }) || !labels.emplace(key, value).second || labels.size() > 32) {
            InvalidRouting();
        }
    }
    return labels;
}

struct Routing {
    std::optional<std::string> platform;
    Labels labels;
};

Routing ReadRouting(sqlite3* db, const std::string& pipeline_json) {
    if (pipeline_json.empty() || pipeline_json.size() > 64 * 1024) InvalidRouting();
    RequireJsonObject(db, pipeline_json);
    platform::Statement query(db, "SELECT key,type,value FROM json_each(?)");
    query.Bind(1, pipeline_json);
    Routing routing;
    std::set<std::string> fields;
    while (query.Step()) {
        const auto key = query.Text(0);
        if (!fields.insert(key).second) InvalidRouting();
        if (key == "platform") {
            const auto value = query.Text(2);
            if (query.Text(1) != "text" || !IsRoutingName(value)) InvalidRouting();
            routing.platform = value;
        } else if (key == "labels") {
            if (query.Text(1) != "object") InvalidRouting();
            routing.labels = ReadLabels(db, query.Text(2));
        }
    }
    return routing;
}

// Deploy jobs carry the environment's target capabilities instead of pipeline
// routing. Only an active environment may release queued deploy work.
std::optional<Routing> ReadDeployRouting(sqlite3* db, const std::string& job_id) {
    platform::Statement query(db,
        "SELECT e.target_platform,e.target_labels_json,e.state FROM platform_deployments d "
        "JOIN platform_environments e ON e.id=d.environment_id WHERE d.job_id=? AND d.state='queued'");
    query.Bind(1, job_id);
    if (!query.Step()) return std::nullopt;
    if (query.Text(2) != "active") return std::nullopt;
    Routing routing;
    const auto platform = query.Text(0);
    if (!platform.empty()) {
        if (!IsRoutingName(platform)) InvalidRouting();
        routing.platform = platform;
    }
    routing.labels = ReadLabels(db, query.Text(1));
    return routing;
}

void AppendDeploymentEvent(sqlite3* db, const std::string& deployment_id,
                           const std::string& type, const std::string& message,
                           std::int64_t now) {
    platform::Statement next(db,
        "SELECT COALESCE(MAX(sequence),0)+1 FROM platform_deployment_events WHERE deployment_id=?");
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
}

void MarkEnvironmentUnknown(sqlite3* db, const std::string& environment_id,
                            std::int64_t now) {
    platform::Statement update(db,
        "UPDATE platform_environments SET state='unknown',version=version+1 WHERE id=?");
    update.Bind(1, environment_id);
    update.Step();
    (void)now;
}

bool Matches(const Routing& routing, const JobRunner& runner, const Labels& labels) {
    if (routing.platform && *routing.platform != runner.platform) return false;
    for (const auto& [key, value] : routing.labels) {
        const auto found = labels.find(key);
        if (found == labels.end() || found->second != value) return false;
    }
    return true;
}

JobRunner ReadRunner(platform::Statement& query) {
    JobRunner runner;
    runner.id = query.Text(0);
    runner.name = query.Text(1);
    runner.status = query.Text(2);
    runner.labels_json = query.Text(3);
    runner.max_concurrency = query.Int64(4);
    runner.version = query.Int64(5);
    runner.last_seen_at = query.Int64(6);
    runner.created_at = query.Int64(7);
    runner.platform = query.Text(8);
    return runner;
}

Job ReadJob(platform::Statement& query) {
    Job job;
    job.id = query.Text(0);
    job.kind = query.Text(1);
    job.repository_id = query.Text(2);
    job.actor_id = query.Text(3);
    job.commit_oid = query.Text(4);
    job.pipeline_path = query.Text(5);
    job.state = query.Text(6);
    job.attempt = query.Int64(7);
    job.max_attempts = query.Int64(8);
    job.lease_owner = query.Text(9);
    job.lease_expires_at = query.Int64(10);
    job.fencing_token = query.Int64(11);
    job.cancel_requested = query.Int64(12) != 0;
    job.error_code = query.Text(13);
    job.error_message = query.Text(14);
    job.created_at = query.Int64(15);
    job.started_at = query.Int64(16);
    job.finished_at = query.Int64(17);
    job.actor_kind = query.Text(18);
    return job;
}

JobAttempt ReadAttempt(platform::Statement& query) {
    JobAttempt attempt;
    attempt.id = query.Text(0);
    attempt.job_id = query.Text(1);
    attempt.attempt_no = query.Int64(2);
    attempt.runner_id = query.Text(3);
    attempt.state = query.Text(4);
    attempt.fencing_token = query.Int64(5);
    attempt.leased_at = query.Int64(6);
    attempt.lease_expires_at = query.Int64(7);
    attempt.last_heartbeat_at = query.Int64(8);
    attempt.started_at = query.Int64(9);
    attempt.finished_at = query.Int64(10);
    attempt.exit_code = query.Int64(11);
    attempt.error_code = query.Text(12);
    attempt.result_json = query.Text(13);
    return attempt;
}

constexpr const char* kJobColumns =
    "id,kind,repository_id,COALESCE(actor_id,actor_service_account_id),commit_oid,pipeline_path,state,attempt,max_attempts,"
    "lease_owner,lease_expires_at,fencing_token,cancel_requested,error_code,error_message,"
    "created_at,started_at,finished_at,CASE WHEN actor_id IS NOT NULL THEN 'user' ELSE 'service_account' END";
constexpr const char* kAttemptColumns =
    "id,job_id,attempt_no,runner_id,state,fencing_token,leased_at,lease_expires_at,"
    "last_heartbeat_at,started_at,finished_at,exit_code,error_code,result_json";
constexpr const char* kRunnerColumns =
    "id,name,status,labels_json,max_concurrency,version,last_seen_at,created_at,platform";

[[noreturn]] void Conflict() {
    throw ApiError(409, "STALE_ATTEMPT", "Attempt lease or fencing token is no longer valid");
}

} // namespace

void Store::InsertRunner(const JobRunner& runner, const std::string& digest) {
    database_.WithConnection([&](sqlite3* db) {
        if (!runner.platform.empty() && !IsRoutingName(runner.platform)) InvalidRouting();
        ReadLabels(db, runner.labels_json);
        platform::Statement query(db,
            "INSERT INTO job_runners(id,name,credential_hash,status,labels_json,max_concurrency,"
            "version,last_seen_at,created_at,platform) VALUES(?,?,?,?,?,?,?,?,?,?)");
        query.Bind(1, runner.id); query.Bind(2, runner.name); query.Bind(3, digest);
        query.Bind(4, runner.status); query.Bind(5, runner.labels_json);
        query.Bind(6, runner.max_concurrency); query.Bind(7, runner.version);
        query.Bind(8, runner.last_seen_at); query.Bind(9, runner.created_at);
        query.Bind(10, runner.platform);
        query.Step();
    });
}

std::optional<JobRunner> Store::FindRunner(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<JobRunner> {
        platform::Statement query(db, std::string("SELECT ") + kRunnerColumns +
            " FROM job_runners WHERE id=?");
        query.Bind(1, id);
        if (query.Step()) return ReadRunner(query);
        return std::nullopt;
    });
}

std::optional<JobRunner> Store::AuthenticateRunner(const std::string& digest) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<JobRunner> {
        platform::Statement query(db, std::string("SELECT ") + kRunnerColumns +
            " FROM job_runners WHERE credential_hash=? AND status!='disabled'");
        query.Bind(1, digest);
        if (query.Step()) return ReadRunner(query);
        return std::nullopt;
    });
}

std::vector<JobRunner> Store::ListRunners(const std::string& after, int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kRunnerColumns +
            " FROM job_runners WHERE id>? ORDER BY id LIMIT ?");
        query.Bind(1, after); query.Bind(2, static_cast<std::int64_t>(count));
        std::vector<JobRunner> runners;
        while (query.Step()) runners.push_back(ReadRunner(query));
        return runners;
    });
}

void Store::TouchRunner(const std::string& id, std::int64_t now) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "UPDATE job_runners SET last_seen_at=? WHERE id=?");
        query.Bind(1, now); query.Bind(2, id); query.Step();
    });
}

void Store::UpdateRunner(const JobRunner& runner) {
    database_.WithConnection([&](sqlite3* db) {
        if (!runner.platform.empty() && !IsRoutingName(runner.platform)) InvalidRouting();
        ReadLabels(db, runner.labels_json);
        platform::Statement query(db,
            "UPDATE job_runners SET name=?,platform=?,labels_json=?,max_concurrency=?,status=?,version=? WHERE id=?");
        query.Bind(1,runner.name); query.Bind(2,runner.platform); query.Bind(3,runner.labels_json);
        query.Bind(4,runner.max_concurrency); query.Bind(5,runner.status);
        query.Bind(6,runner.version); query.Bind(7,runner.id); query.Step();
    });
}

bool Store::PurgeRunner(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "DELETE FROM job_runners WHERE id=? AND status='disabled'");
        query.Bind(1, id);
        query.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::SetRunnerCredential(const std::string& id, const std::string& digest) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, "UPDATE job_runners SET credential_hash=? WHERE id=?");
        query.Bind(1,digest); query.Bind(2,id); query.Step();
    });
}

std::vector<JobAttempt> Store::ListActiveAttempts(const std::string& runner_id,
    const std::string& after, int count, std::int64_t now) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kAttemptColumns +
            " FROM job_attempts WHERE runner_id=? AND state IN ('leased','running') "
            "AND lease_expires_at>=? AND id>? ORDER BY id LIMIT ?");
        query.Bind(1,runner_id); query.Bind(2,now); query.Bind(3,after);
        query.Bind(4,std::int64_t(count));
        std::vector<JobAttempt> result;
        while (query.Step()) result.push_back(ReadAttempt(query));
        return result;
    });
}

void Store::ValidateRouting(const std::string& platform, const std::string& labels_json) {
    database_.WithConnection([&](sqlite3* db) {
        if (!platform.empty() && !IsRoutingName(platform)) InvalidRouting();
        ReadLabels(db, labels_json);
    });
}

bool Store::CancelQueuedJobOnly(const std::string& id, std::int64_t now) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement update(db,
            "UPDATE job_jobs SET cancel_requested=1,state='canceled',finished_at=? "
            "WHERE id=? AND state='queued'");
        update.Bind(1, now); update.Bind(2, id); update.Step();
        return sqlite3_changes(db) == 1;
    });
}

bool Store::RequestCancelJobOnly(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement update(db,
            "UPDATE job_jobs SET cancel_requested=1 WHERE id=? AND state IN "
            "('claimed','running')");
        update.Bind(1, id); update.Step();
        return sqlite3_changes(db) == 1;
    });
}

void Store::InsertJob(const Job& job, const std::string& pipeline_json) {
    database_.WithConnection([&](sqlite3* db) {
        ReadRouting(db, pipeline_json);
        if (job.actor_kind != "user" && job.actor_kind != "service_account") {
            throw ApiError(400, "INVALID_ARGUMENT", "Invalid job actor kind");
        }
        platform::Statement query(db,
            "INSERT INTO job_jobs(id,kind,repository_id,actor_id,commit_oid,pipeline_path,"
            "pipeline_json,state,attempt,max_attempts,lease_owner,lease_expires_at,fencing_token,"
            "cancel_requested,error_code,error_message,created_at,started_at,finished_at,actor_service_account_id) "
            "VALUES(?,?,?,CASE WHEN ?='user' THEN ? ELSE NULL END,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,"
            "CASE WHEN ?='service_account' THEN ? ELSE NULL END)");
        query.Bind(1, job.id); query.Bind(2, job.kind); query.Bind(3, job.repository_id);
        query.Bind(4, job.actor_kind); query.Bind(5, job.actor_id);
        query.Bind(6, job.commit_oid); query.Bind(7, job.pipeline_path);
        query.Bind(8, pipeline_json); query.Bind(9, job.state); query.Bind(10, job.attempt);
        query.Bind(11, job.max_attempts); query.Bind(12, job.lease_owner);
        query.Bind(13, job.lease_expires_at); query.Bind(14, job.fencing_token);
        query.Bind(15, static_cast<std::int64_t>(job.cancel_requested));
        query.Bind(16, job.error_code); query.Bind(17, job.error_message);
        query.Bind(18, job.created_at); query.Bind(19, job.started_at); query.Bind(20, job.finished_at);
        query.Bind(21, job.actor_kind); query.Bind(22, job.actor_id);
        query.Step();
    });
}

std::optional<Job> Store::FindJob(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Job> {
        platform::Statement query(db, std::string("SELECT ") + kJobColumns +
            " FROM job_jobs WHERE id=?");
        query.Bind(1, id);
        if (query.Step()) return ReadJob(query);
        return std::nullopt;
    });
}

std::vector<Job> Store::ListJobs(const std::string& repository_id, const std::string& after,
                                 int count) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db, std::string("SELECT ") + kJobColumns +
            " FROM job_jobs WHERE repository_id=? AND id>? ORDER BY id LIMIT ?");
        query.Bind(1, repository_id); query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(count));
        std::vector<Job> jobs;
        while (query.Step()) jobs.push_back(ReadJob(query));
        return jobs;
    });
}

std::optional<Job> Store::CancelJob(const std::string& id) {
    std::optional<Job> updated;
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* db) {
            const auto now = platform::NowMs();
            platform::Statement kind(db, "SELECT kind FROM job_jobs WHERE id=?");
            kind.Bind(1, id);
            const std::string job_kind = kind.Step() ? kind.Text(0) : std::string{};
            platform::Statement queued(db,
                "UPDATE job_jobs SET cancel_requested=1,state='canceled',finished_at=? "
                "WHERE id=? AND state='queued'");
            queued.Bind(1, now); queued.Bind(2, id); queued.Step();
            if (sqlite3_changes(db) == 1 && job_kind == "deploy") {
                platform::Statement deployment(db,
                    "UPDATE platform_deployments SET state='canceled',finished_at=?,"
                    "version=version+1 WHERE job_id=? AND state='queued'");
                deployment.Bind(1, now); deployment.Bind(2, id); deployment.Step();
                platform::Statement selected(db,
                    "SELECT id FROM platform_deployments WHERE job_id=?");
                selected.Bind(1, id);
                if (selected.Step()) {
                    AppendDeploymentEvent(db, selected.Text(0), "canceled", "", now);
                }
            }
            platform::Statement running(db,
                "UPDATE job_jobs SET cancel_requested=1 WHERE id=? AND state IN "
                "('claimed','running')");
            running.Bind(1, id); running.Step();
        });
        updated = FindJob(id);
    });
    return updated;
}

std::optional<std::string> Store::FindJobPipeline(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<std::string> {
        platform::Statement query(db, "SELECT pipeline_json FROM job_jobs WHERE id=?");
        query.Bind(1, id);
        if (query.Step()) return query.Text(0);
        return std::nullopt;
    });
}

std::optional<JobAttempt> Store::FindAttempt(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<JobAttempt> {
        platform::Statement query(db, std::string("SELECT ") + kAttemptColumns +
            " FROM job_attempts WHERE id=?");
        query.Bind(1, id);
        if (query.Step()) return ReadAttempt(query);
        return std::nullopt;
    });
}

std::optional<ClaimedJob> Store::Claim(const std::string& runner_id, std::int64_t now,
                                       std::int64_t lease_ttl, const std::string& credential_digest) {
    std::optional<ClaimedJob> claimed;
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* db) {
            // Re-read status/capabilities under the same write transaction as the claim.
            // Draining credentials remain valid for reporting existing attempts only.
            const auto runner = FindRunner(runner_id);
            if (!credential_digest.empty()) {
                const auto authenticated = AuthenticateRunner(credential_digest);
                if (!authenticated || authenticated->id != runner_id)
                    throw ApiError(401,"UNAUTHENTICATED","Authentication required");
            }
            if (!runner || runner->status != "ready") return;
            const auto labels = ReadLabels(db, runner->labels_json);
            {
                platform::Statement expired(db,
                    "SELECT a.id,a.job_id,a.attempt_no,j.kind FROM job_attempts a "
                    "JOIN job_jobs j ON j.id=a.job_id WHERE a.state IN "
                    "('leased','running') AND a.lease_expires_at<?");
                expired.Bind(1, now);
                struct ExpiredAttempt { std::string attempt_id, job_id, kind; };
                std::vector<ExpiredAttempt> attempts;
                while (expired.Step()) {
                    attempts.push_back({expired.Text(0), expired.Text(1), expired.Text(3)});
                }
                for (const auto& entry : attempts) {
                    platform::Statement attempt(db,
                        "UPDATE job_attempts SET state='expired',finished_at=? WHERE id=?");
                    attempt.Bind(1, now); attempt.Bind(2, entry.attempt_id); attempt.Step();
                    if (entry.kind != "deploy") {
                        platform::Statement job(db,
                            "UPDATE job_jobs SET state='failed',error_code='LEASE_EXPIRED',"
                            "error_message='Runner lease expired',finished_at=? WHERE id=? AND "
                            "state IN ('claimed','running')");
                        job.Bind(1, now); job.Bind(2, entry.job_id); job.Step();
                        continue;
                    }
                    // A deploy with an expired lease may already have changed the
                    // remote target. It becomes unknown and blocks the environment;
                    // it is never retried automatically.
                    platform::Statement job(db,
                        "UPDATE job_jobs SET state='unknown',error_code='LEASE_EXPIRED',"
                        "error_message='Runner lease expired',finished_at=? WHERE id=? AND "
                        "state IN ('claimed','running')");
                    job.Bind(1, now); job.Bind(2, entry.job_id); job.Step();
                    platform::Statement deployment(db,
                        "UPDATE platform_deployments SET state='unknown',error_code='LEASE_EXPIRED',"
                        "error_message='Runner lease expired',finished_at=?,version=version+1 "
                        "WHERE job_id=? AND state IN ('claimed','running')");
                    deployment.Bind(1, now); deployment.Bind(2, entry.job_id); deployment.Step();
                    if (sqlite3_changes(db) == 0) continue;
                    platform::Statement environment(db,
                        "SELECT environment_id FROM platform_deployments WHERE job_id=?");
                    environment.Bind(1, entry.job_id);
                    if (environment.Step()) {
                        MarkEnvironmentUnknown(db, environment.Text(0), now);
                    }
                    platform::Statement deployment_id(db,
                        "SELECT id FROM platform_deployments WHERE job_id=?");
                    deployment_id.Bind(1, entry.job_id);
                    if (deployment_id.Step()) {
                        AppendDeploymentEvent(db, deployment_id.Text(0), "unknown",
                                              "Runner lease expired", now);
                    }
                }
            }
            // Capacity and insertion share BEGIN IMMEDIATE, including across connections.
            // Sweep expired leases first so abandoned slots cannot pin capacity forever.
            platform::Statement capacity(db,
                "SELECT COUNT(*) FROM job_attempts WHERE runner_id=? AND state IN ('leased','running')");
            capacity.Bind(1,runner_id);
            if (capacity.Step() && capacity.Int64(0) >= runner->max_concurrency) return;
            platform::Statement queued(db, std::string("SELECT ") + kJobColumns +
                ",pipeline_json FROM job_jobs WHERE state='queued' AND cancel_requested=0 "
                "ORDER BY created_at,id");
            Job job;
            std::string pipeline_json;
            bool matched = false;
            while (queued.Step()) {
                const auto candidate = queued.Text(19);
                const auto job_id = queued.Text(0);
                const auto kind = queued.Text(1);
                try {
                    Routing routing;
                    if (kind == "deploy") {
                        const auto deploy = ReadDeployRouting(db, job_id);
                        if (!deploy) continue;
                        routing = *deploy;
                    } else {
                        routing = ReadRouting(db, candidate);
                    }
                    if (!Matches(routing, *runner, labels)) continue;
                } catch (const ApiError& error) {
                    // A corrupt/legacy snapshot must not block later eligible jobs.
                    if (error.code() != "INVALID_ARGUMENT") throw;
                    continue;
                }
                job = ReadJob(queued);
                pipeline_json = candidate;
                matched = true;
                break;
            }
            if (!matched) return;
            const std::int64_t attempt_no = job.attempt + 1;
            const std::int64_t fencing = job.fencing_token + 1;
            JobAttempt attempt;
            attempt.id = platform::NewId();
            attempt.job_id = job.id;
            attempt.attempt_no = attempt_no;
            attempt.runner_id = runner_id;
            attempt.state = "leased";
            attempt.fencing_token = fencing;
            attempt.leased_at = now;
            attempt.lease_expires_at = now + lease_ttl;
            platform::Statement insert(db,
                "INSERT INTO job_attempts(id,job_id,attempt_no,runner_id,state,fencing_token,"
                "leased_at,lease_expires_at,last_heartbeat_at) VALUES(?,?,?,?,?,?,?,?,?)");
            insert.Bind(1, attempt.id); insert.Bind(2, attempt.job_id);
            insert.Bind(3, attempt.attempt_no); insert.Bind(4, attempt.runner_id);
            insert.Bind(5, attempt.state); insert.Bind(6, attempt.fencing_token);
            insert.Bind(7, attempt.leased_at); insert.Bind(8, attempt.lease_expires_at);
            insert.Bind(9, now);
            insert.Step();
            platform::Statement update(db,
                "UPDATE job_jobs SET state='claimed',attempt=?,lease_owner=?,lease_expires_at=?,"
                "fencing_token=? WHERE id=? AND state='queued'");
            update.Bind(1, attempt_no); update.Bind(2, runner_id);
            update.Bind(3, attempt.lease_expires_at); update.Bind(4, fencing);
            update.Bind(5, job.id);
            update.Step();
            if (job.kind == "deploy") {
                platform::Statement deployment(db,
                    "UPDATE platform_deployments SET state='claimed',version=version+1 "
                    "WHERE job_id=? AND state='queued'");
                deployment.Bind(1, job.id);
                deployment.Step();
                platform::Statement selected(db,
                    "SELECT id FROM platform_deployments WHERE job_id=?");
                selected.Bind(1, job.id);
                if (sqlite3_changes(db) == 0 || !selected.Step()) {
                    throw ApiError(409, "DEPLOYMENT_STATE_CONFLICT",
                                   "Deployment is no longer queued");
                }
                AppendDeploymentEvent(db, selected.Text(0), "claimed",
                                      "attempt " + attempt.id, now);
            }
            job.state = "claimed";
            job.attempt = attempt_no;
            job.lease_owner = runner_id;
            job.lease_expires_at = attempt.lease_expires_at;
            job.fencing_token = fencing;
            claimed = ClaimedJob{job, attempt, pipeline_json};
        });
    });
    return claimed;
}

void Store::Start(const std::string& attempt_id, const std::string& runner_id,
                  std::int64_t fencing_token, std::int64_t now) {
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* db) {
            platform::Statement query(db,
                "UPDATE job_attempts SET state='running',started_at=? WHERE id=? AND runner_id=? "
                "AND fencing_token=? AND state='leased'");
            query.Bind(1, now); query.Bind(2, attempt_id); query.Bind(3, runner_id);
            query.Bind(4, fencing_token); query.Step();
            if (sqlite3_changes(db) == 0) Conflict();
            platform::Statement job(db,
                "UPDATE job_jobs SET state='running',started_at=? WHERE id=("
                "SELECT job_id FROM job_attempts WHERE id=?) AND state='claimed' "
                "AND fencing_token=?");
            job.Bind(1, now); job.Bind(2, attempt_id); job.Bind(3, fencing_token); job.Step();
            if (sqlite3_changes(db) == 0) Conflict();
            platform::Statement context(db,
                "SELECT j.id,j.kind FROM job_jobs j JOIN job_attempts a ON a.job_id=j.id "
                "WHERE a.id=?");
            context.Bind(1, attempt_id);
            if (context.Step() && context.Text(1) == "deploy") {
                platform::Statement deployment(db,
                    "UPDATE platform_deployments SET state='running',started_at=?,"
                    "version=version+1 WHERE job_id=? AND state='claimed'");
                deployment.Bind(1, now); deployment.Bind(2, context.Text(0)); deployment.Step();
                if (sqlite3_changes(db) == 0) Conflict();
                platform::Statement selected(db,
                    "SELECT id FROM platform_deployments WHERE job_id=?");
                selected.Bind(1, context.Text(0));
                if (selected.Step()) {
                    AppendDeploymentEvent(db, selected.Text(0), "running", "", now);
                }
            }
        });
    });
}

std::optional<bool> Store::Heartbeat(const std::string& attempt_id, const std::string& runner_id,
                                     std::int64_t fencing_token, std::int64_t now,
                                     std::int64_t lease_ttl) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<bool> {
        platform::Statement query(db,
            "UPDATE job_attempts SET last_heartbeat_at=?,lease_expires_at=? WHERE id=? AND "
            "runner_id=? AND fencing_token=? AND state IN ('leased','running')");
        query.Bind(1, now); query.Bind(2, now + lease_ttl); query.Bind(3, attempt_id);
        query.Bind(4, runner_id); query.Bind(5, fencing_token); query.Step();
        if (sqlite3_changes(db) == 0) return std::nullopt;
        platform::Statement job(db,
            "UPDATE job_jobs SET lease_expires_at=? WHERE id=("
            "SELECT job_id FROM job_attempts WHERE id=?) AND state IN ('claimed','running') "
            "AND fencing_token=?");
        job.Bind(1, now + lease_ttl); job.Bind(2, attempt_id); job.Bind(3, fencing_token);
        job.Step();
        platform::Statement cancel(db,
            "SELECT j.cancel_requested FROM job_jobs j JOIN job_attempts a ON a.job_id=j.id "
            "WHERE a.id=?");
        cancel.Bind(1, attempt_id);
        if (!cancel.Step()) return std::nullopt;
        return cancel.Int64(0) != 0;
    });
}

void Store::AppendLog(const std::string& attempt_id, const std::string& runner_id,
                      std::int64_t fencing_token, const JobLog& log) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement check(db,
            "SELECT 1 FROM job_attempts WHERE id=? AND runner_id=? AND fencing_token=? AND "
            "state='running'");
        check.Bind(1, attempt_id); check.Bind(2, runner_id); check.Bind(3, fencing_token);
        if (!check.Step()) Conflict();
        platform::Statement insert(db,
            "INSERT INTO job_logs(attempt_id,sequence,stream,text,created_at) VALUES(?,?,?,?,?) "
            "ON CONFLICT(attempt_id,sequence) DO NOTHING");
        insert.Bind(1, attempt_id); insert.Bind(2, log.sequence); insert.Bind(3, log.stream);
        insert.Bind(4, log.text); insert.Bind(5, log.created_at); insert.Step();
    });
}

std::vector<JobLog> Store::ListLogs(const std::string& job_id, std::int64_t after, int limit) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT l.sequence,l.stream,l.text,l.created_at FROM job_logs l "
            "JOIN job_attempts a ON a.id=l.attempt_id WHERE a.job_id=? AND l.sequence>? "
            "ORDER BY l.sequence LIMIT ?");
        query.Bind(1, job_id); query.Bind(2, after);
        query.Bind(3, static_cast<std::int64_t>(limit));
        std::vector<JobLog> logs;
        while (query.Step()) logs.push_back({query.Int64(0), query.Text(1), query.Text(2), query.Int64(3)});
        return logs;
    });
}

void Store::Finish(const std::string& attempt_id, const std::string& runner_id,
                   std::int64_t fencing_token, const std::string& state, int exit_code,
                   const std::string& error_code, const std::string& error_message,
                   const std::string& result_json, std::int64_t now) {
    database_.Transaction([&] {
        database_.WithConnection([&](sqlite3* db) {
            platform::Statement attempt(db,
                "UPDATE job_attempts SET state=?,finished_at=?,exit_code=?,error_code=?,"
                "result_json=? WHERE id=? AND runner_id=? AND fencing_token=? AND "
                "state IN ('leased','running')");
            attempt.Bind(1, state); attempt.Bind(2, now); attempt.Bind(3,
                static_cast<std::int64_t>(exit_code)); attempt.Bind(4, error_code);
            attempt.Bind(5, result_json); attempt.Bind(6, attempt_id); attempt.Bind(7, runner_id);
            attempt.Bind(8, fencing_token); attempt.Step();
            if (sqlite3_changes(db) == 0) Conflict();
            platform::Statement job(db,
                "UPDATE job_jobs SET state=?,finished_at=?,error_code=?,error_message=? WHERE id=("
                "SELECT job_id FROM job_attempts WHERE id=?) AND fencing_token=? AND "
                "state IN ('claimed','running')");
            job.Bind(1, state); job.Bind(2, now); job.Bind(3, error_code);
            job.Bind(4, error_message); job.Bind(5, attempt_id); job.Bind(6, fencing_token);
            job.Step();
            if (sqlite3_changes(db) == 0) Conflict();
            platform::Statement context(db,
                "SELECT j.id,j.kind FROM job_jobs j JOIN job_attempts a ON a.job_id=j.id "
                "WHERE a.id=?");
            context.Bind(1, attempt_id);
            if (!context.Step() || context.Text(1) != "deploy") return;
            const auto job_id = context.Text(0);
            platform::Statement deployment(db,
                "SELECT id,environment_id,release_id FROM platform_deployments "
                "WHERE job_id=? AND state IN ('claimed','running')");
            deployment.Bind(1, job_id);
            if (!deployment.Step()) Conflict();
            const auto deployment_id = deployment.Text(0);
            const auto environment_id = deployment.Text(1);
            const auto release_id = deployment.Text(2);
            platform::Statement update(db,
                "UPDATE platform_deployments SET state=?,error_code=?,error_message=?,"
                "finished_at=?,version=version+1 WHERE job_id=? AND "
                "state IN ('claimed','running')");
            update.Bind(1, state); update.Bind(2, error_code); update.Bind(3, error_message);
            update.Bind(4, now); update.Bind(5, job_id); update.Step();
            if (sqlite3_changes(db) == 0) Conflict();
            if (state == "succeeded") {
                // The environment switches only after the deployment job succeeds.
                platform::Statement environment(db,
                    "UPDATE platform_environments SET previous_release_id=current_release_id,"
                    "current_release_id=?,state='active',version=version+1 WHERE id=?");
                environment.Bind(1, release_id); environment.Bind(2, environment_id);
                environment.Step();
            } else if (state == "unknown") {
                MarkEnvironmentUnknown(db, environment_id, now);
            }
            AppendDeploymentEvent(db, deployment_id, state, error_message, now);
        });
    });
}

void Store::InsertArtifact(const JobArtifact& artifact) {
    database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "INSERT INTO job_artifacts(id,job_id,attempt_id,name,size,sha256,created_at) "
            "VALUES(?,?,?,?,?,?,?)");
        query.Bind(1, artifact.id); query.Bind(2, artifact.job_id); query.Bind(3, artifact.attempt_id);
        query.Bind(4, artifact.name); query.Bind(5, artifact.size); query.Bind(6, artifact.sha256);
        query.Bind(7, artifact.created_at); query.Step();
    });
}

std::vector<JobArtifact> Store::ListArtifacts(const std::string& job_id) {
    return database_.WithConnection([&](sqlite3* db) {
        platform::Statement query(db,
            "SELECT id,job_id,attempt_id,name,size,sha256,created_at FROM job_artifacts "
            "WHERE job_id=? ORDER BY name");
        query.Bind(1, job_id);
        std::vector<JobArtifact> artifacts;
        while (query.Step()) {
            artifacts.push_back({query.Text(0), query.Text(1), query.Text(2), query.Text(3),
                                 query.Int64(4), query.Text(5), query.Int64(6), {}});
        }
        return artifacts;
    });
}

std::optional<JobArtifact> Store::FindArtifact(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<JobArtifact> {
        platform::Statement query(db,
            "SELECT id,job_id,attempt_id,name,size,sha256,created_at FROM job_artifacts WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return JobArtifact{query.Text(0), query.Text(1), query.Text(2), query.Text(3),
                           query.Int64(4), query.Text(5), query.Int64(6), {}};
    });
}

} // namespace hub::automation
