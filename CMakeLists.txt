cmake_minimum_required(VERSION 3.21)
project(Hub VERSION 0.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(HUB_BUILD_SERVER "Build the Drogon HTTP server" ON)
option(HUB_ENABLE_PERF_TESTS "Register opt-in HTTP and Agent-write performance characterization" OFF)
include(CTest)

find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
find_package(jsoncpp CONFIG REQUIRED)

add_library(hub_core
    src/platform/database.cpp
    src/platform/database_audit.cpp
    src/platform/observability.cpp
    src/platform/crypto.cpp
    src/platform/instance_lock.cpp
    src/platform/process.cpp
    src/identity_access/store.cpp
    src/identity_access/agent_store.cpp
    src/project/store.cpp
    src/repository/store.cpp
    src/repository/git.cpp
    src/repository/git_lifecycle.cpp
    src/repository/git_recovery.cpp
    src/repository/git_http.cpp
    src/repository/git_history.cpp
    src/repository/git_refs.cpp
    src/repository/git_mutation.cpp
    src/knowledge/index.cpp
    src/attachment/object_store.cpp
    src/attachment/store.cpp
    src/automation/store.cpp
    src/deployment/store.cpp
    src/ssh/public_key.cpp
    src/ssh/certificate.cpp
    src/ssh/store.cpp
    src/app/application.cpp
    src/app/application_audit.cpp
    src/app/application_identity.cpp
    src/app/application_project.cpp
    src/app/application_repository.cpp
    src/app/application_git.cpp
    src/app/application_knowledge.cpp
    src/app/application_attachment.cpp
    src/app/application_agent.cpp
    src/app/application_jobs.cpp
    src/app/application_deployment.cpp
    src/app/application_ssh.cpp
)
target_include_directories(hub_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(hub_core PUBLIC SQLite::SQLite3 OpenSSL::Crypto Threads::Threads JsonCpp::JsonCpp)
if(MSVC)
    target_compile_options(hub_core PUBLIC /utf-8 PRIVATE /W4 /permissive-)
else()
    target_compile_options(hub_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(hub-admin apps/admin_main.cpp)
target_link_libraries(hub-admin PRIVATE hub_core)

add_executable(hub-hook apps/hook_main.cpp)
target_link_libraries(hub-hook PRIVATE hub_core)

if(HUB_BUILD_SERVER)
    find_package(Drogon 1.9 CONFIG REQUIRED)
    add_executable(hub-server apps/server_main.cpp src/transport/server.cpp src/transport/server_common.cpp src/transport/server_runtime.cpp src/transport/server_auth.cpp src/transport/server_identity.cpp src/transport/server_agent.cpp src/transport/server_jobs.cpp src/transport/server_project.cpp src/transport/server_attachment.cpp src/transport/server_deployment.cpp src/transport/server_ssh.cpp src/transport/server_repository.cpp src/transport/server_git.cpp src/transport/server_json.cpp)
    target_link_libraries(hub-server PRIVATE hub_core Drogon::Drogon)
    add_executable(hub-runner apps/runner_main.cpp)
    target_link_libraries(hub-runner PRIVATE hub_core Drogon::Drogon)
    add_executable(hub-cli apps/cli_main.cpp apps/cli/cli_config.cpp apps/cli/cli_output.cpp apps/cli/cli_payload.cpp apps/cli/cli_runtime.cpp apps/cli/git_process.cpp apps/cli/commands/commands.hpp apps/cli/commands/auth.cpp apps/cli/commands/identity.cpp apps/cli/commands/project.cpp apps/cli/commands/repository.cpp apps/cli/commands/git.cpp apps/cli/commands/agent.cpp apps/cli/commands/ssh.cpp)
    target_link_libraries(hub-cli PRIVATE Drogon::Drogon)
endif()

if(BUILD_TESTING)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tmp")
    set(HUB_TEST_ENV "TMPDIR=${CMAKE_CURRENT_BINARY_DIR}/tmp;TMP=${CMAKE_CURRENT_BINARY_DIR}/tmp;TEMP=${CMAKE_CURRENT_BINARY_DIR}/tmp")
    add_executable(hub-core-tests
        tests/core_tests.cpp
        tests/core_test_support.cpp
        tests/core_platform_tests.cpp
        tests/core_observability_tests.cpp
        tests/core_project_tests.cpp
        tests/core_identity_access_tests.cpp
        tests/core_repository_tests.cpp
        tests/core_git_recovery_tests.cpp
        tests/core_repository_history_tests.cpp
        tests/core_knowledge_tests.cpp
        tests/core_attachment_tests.cpp
        tests/core_migration_tests.cpp
        tests/core_agent_tests.cpp
        tests/core_job_tests.cpp
        tests/core_deployment_tests.cpp
        tests/core_ssh_tests.cpp)
    target_link_libraries(hub-core-tests PRIVATE hub_core)
    add_test(NAME hub-core COMMAND hub-core-tests)
    set_tests_properties(hub-core PROPERTIES TIMEOUT 240 ENVIRONMENT "${HUB_TEST_ENV}")
    add_executable(hub-process-tests tests/process_tests.cpp)
    target_link_libraries(hub-process-tests PRIVATE hub_core)
    add_test(NAME hub-process COMMAND hub-process-tests)
    set_tests_properties(hub-process PROPERTIES TIMEOUT 30 ENVIRONMENT "${HUB_TEST_ENV}")
    if(HUB_BUILD_SERVER)
        find_package(Python3 COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME hub-runner-lifecycle COMMAND "${Python3_EXECUTABLE}" -I
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/runner_e2e.py"
                --runner $<TARGET_FILE:hub-runner>)
            set_tests_properties(hub-runner-lifecycle PROPERTIES TIMEOUT 90 ENVIRONMENT "${HUB_TEST_ENV}")
            add_test(NAME hub-http COMMAND "${Python3_EXECUTABLE}" -I
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/http_e2e.py"
                --server $<TARGET_FILE:hub-server>
                --admin $<TARGET_FILE:hub-admin>
                --runner $<TARGET_FILE:hub-runner>
                --spec "${CMAKE_CURRENT_SOURCE_DIR}/api/openapi.json")
            set_tests_properties(hub-http PROPERTIES TIMEOUT 240 ENVIRONMENT "${HUB_TEST_ENV}")
            add_test(NAME hub-cli COMMAND "${Python3_EXECUTABLE}" -I
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_e2e.py"
                --server $<TARGET_FILE:hub-server>
                --admin $<TARGET_FILE:hub-admin>
                --cli $<TARGET_FILE:hub-cli>
                --spec "${CMAKE_CURRENT_SOURCE_DIR}/api/openapi.json")
            set_tests_properties(hub-cli PROPERTIES TIMEOUT 180 ENVIRONMENT "${HUB_TEST_ENV}")
            if(HUB_ENABLE_PERF_TESTS)
                add_test(NAME hub-performance COMMAND "${Python3_EXECUTABLE}" -I
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/performance.py"
                    --server $<TARGET_FILE:hub-server>
                    --admin $<TARGET_FILE:hub-admin>)
                set_tests_properties(hub-performance PROPERTIES TIMEOUT 300
                    LABELS "performance" ENVIRONMENT "${HUB_TEST_ENV}")
            endif()
        else()
            message(WARNING "Python3 not found: HTTP end-to-end tests are not registered")
        endif()
    endif()
endif()

install(TARGETS hub-admin hub-hook RUNTIME DESTINATION bin)
if(HUB_BUILD_SERVER)
    install(TARGETS hub-server hub-cli hub-runner RUNTIME DESTINATION bin)
endif()
install(FILES api/openapi.json DESTINATION share/hub)
