#include "repository/git.hpp"
#include "repository/git_detail.hpp"

#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "platform/database.hpp"

#include <algorithm>

namespace hub::repository {

using git_detail::GitUnavailable;

namespace {

bool IsZeroOid(std::string_view value) {
    return !value.empty() && std::all_of(value.begin(), value.end(), [](char byte) { return byte == '0'; });
}

bool Matches(const std::optional<std::string>& current, const std::string& expected) {
    if (IsZeroOid(expected)) return !current;
    return current && *current == expected;
}

} // namespace

OperationResolution GitService::Evaluate(const Repository& repository, const GitOperation& operation,
                                         bool accept_current) {
    OperationResolution resolution{operation.id, operation.state, false, {}};
    if (operation.state == "confirmed" || operation.state == "rejected") return resolution;
    bool all_new = !operation.refs.empty();
    bool all_old = !operation.refs.empty();
    resolution.refs.reserve(operation.refs.size());
    for (const auto& update : operation.refs) {
        const auto current = RefValue(repository, update.name);
        const bool matches_new = Matches(current, update.new_oid);
        const bool matches_old = Matches(current, update.old_oid);
        all_new = all_new && matches_new;
        all_old = all_old && matches_old;
        resolution.refs.push_back({update.name, update.old_oid, update.new_oid, current,
                                   matches_new ? "applied" : (matches_old ? "rolled_back" : "unknown")});
    }
    const bool accept = accept_current && !all_new && !all_old;
    database_.Transaction([&] {
        if (all_new || accept) {
            if (accept) {
                for (auto& ref : resolution.refs) {
                    const auto observed = ref.actual_oid.value_or(std::string(ref.new_oid.size(), '0'));
                    store_.SetRefNewOid(operation.id, ref.name, observed);
                    ref.new_oid = observed;
                }
            }
            store_.SetOperationState(operation.id, "confirmed", platform::NowMs());
            if (repository.state == "reconciling") store_.SetState(repository.id, "ready");
            const auto current = store_.Find(repository.id);
            database_.AppendEvent({platform::NewId(), "RepositoryRefsChanged", repository.id,
                                   current ? current->version : repository.version,
                                   operation.actor_id, platform::NowMs(), "{}"});
        } else if (all_old) {
            store_.SetOperationState(operation.id, "rejected", platform::NowMs());
            if (repository.state == "reconciling") store_.SetState(repository.id, "ready");
        } else {
            store_.SetOperationState(operation.id, "uncertain", platform::NowMs());
            if (repository.state != "reconciling") store_.SetState(repository.id, "reconciling");
        }
    });
    resolution.state = (all_new || accept) ? "confirmed" : (all_old ? "rejected" : "uncertain");
    resolution.accepted = accept;
    return resolution;
}

void GitService::Reconcile(const std::string& operation_id) {
    const auto operation = store_.FindOperation(operation_id);
    if (!operation || operation->state == "confirmed" || operation->state == "rejected") return;
    const auto repository = store_.Find(operation->repository_id);
    if (!repository) return;
    Evaluate(*repository, *operation, false);
}

RepositoryReconcile GitService::ReconcileRepository(const std::string& repository_id,
                                                    bool accept_current) {
    if (!Available()) GitUnavailable();
    const auto repository = store_.Find(repository_id);
    if (!repository) throw ApiError(404, "NOT_FOUND", "Repository not found");
    auto mutex = MutationMutex(repository_id);
    std::lock_guard lock(*mutex);
    RepositoryReconcile result{repository_id, repository->state, {}};
    for (const auto& operation : store_.PendingOperationsFor(repository_id)) {
        result.operations.push_back(Evaluate(*repository, operation, accept_current));
    }
    if (result.state == "reconciling" && store_.CountPendingOperations(repository_id) == 0) {
        database_.Transaction([&] {
            const auto current = store_.Find(repository_id);
            if (current && current->state == "reconciling") store_.SetState(repository_id, "ready");
        });
    }
    const auto final = store_.Find(repository_id);
    if (final) result.state = final->state;
    return result;
}

void GitService::RecoverOperations() {
    if (!Available()) return;
    for (const auto& operation : store_.PendingOperations()) {
        auto mutex = MutationMutex(operation.repository_id);
        std::lock_guard lock(*mutex);
        Reconcile(operation.id);
    }
}

} // namespace hub::repository
