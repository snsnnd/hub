#include "core_test_support.hpp"

#include <iostream>

using namespace hub::tests;

int main() {
    const auto run = [](const char* name, void (*test)()) {
        std::cout << name << "... " << std::flush;
        test();
        std::cout << "ok\n";
    };
    try {
        run("TestCrypto", TestCrypto);
        run("TestDatabase", TestDatabase);
        run("TestObservability", TestObservability);
        run("TestApplication", TestApplication);
        run("TestAccountManagement", TestAccountManagement);
        run("TestTeamsAndRoles", TestTeamsAndRoles);
        run("TestGitHttpStreaming", TestGitHttpStreaming);
        run("TestRepositoryLifecycle", TestRepositoryLifecycle);
        run("TestRepositoryRefWrites", TestRepositoryRefWrites);
        run("TestGitOperationRecovery", TestGitOperationRecovery);
        run("TestInterruptedPushRecovery", TestInterruptedPushRecovery);
        run("TestRepositoryLifecycleManagement", TestRepositoryLifecycleManagement);
        run("TestRepositoryReadOnlyHistory", TestRepositoryReadOnlyHistory);
        run("TestKnowledge", TestKnowledge);
        run("TestKnowledgeReindex", TestKnowledgeReindex);
        run("TestGlobalKnowledgeSearch", TestGlobalKnowledgeSearch);
        run("TestAttachments", TestAttachments);
        run("TestV1Migration", TestV1Migration);
        run("TestAgentTokens", TestAgentTokens);
        run("TestServiceAccountLifecycle", TestServiceAccountLifecycle);
        run("TestRunnerManagement", TestRunnerManagement);
        run("TestJobs", TestJobs);
        run("TestDeployments", TestDeployments);
        run("TestSsh", TestSsh);
        std::cout << "PASS: crypto, migrations, accounts, teams, roles, permissions, repositories, "
                     "Git recovery, unfreeze, pagination, CAS, knowledge, attachments, SSH "
                     "certificates and restart\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "\nFAIL: " << error.what() << '\n';
        return 1;
    }
}
