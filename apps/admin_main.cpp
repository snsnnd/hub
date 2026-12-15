#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/crypto.hpp"
#include "ssh/certificate.hpp"

#include <filesystem>
#include <iostream>
#include <string>

namespace {

constexpr const char* kUsage =
    "Usage: hub-admin init --data-dir PATH --username NAME --password-stdin\n"
    "       hub-admin repository reconcile --data-dir PATH --repository UUID [--accept-current]\n"
    "       hub-admin repository purge --data-dir PATH [--retention-days N]\n"
    "       hub-admin ssh-ca init --output PATH [--force]\n"
    "       hub-admin ssh-ca public --key PATH\n";

int InitCommand(int argc, char** argv) {
    std::filesystem::path data_dir;
    std::string username;
    bool password_stdin = false;
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--password-stdin") {
            password_stdin = true;
        } else if ((option == "--data-dir" || option == "--username") && i + 1 < argc) {
            if (option == "--data-dir") data_dir = argv[++i];
            else username = argv[++i];
        } else {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown or incomplete command option");
        }
    }
    if (data_dir.empty() || username.empty() || !password_stdin) {
        throw hub::ApiError(400, "INVALID_ARGUMENT", "Provide data-dir, username and password-stdin");
    }
    std::string password;
    for (char c; std::cin.get(c) && c != '\n';) {
        if (password.size() >= 1025) {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Password is too long");
        }
        password.push_back(c);
    }
    if (!password.empty() && password.back() == '\r') password.pop_back();
    hub::Application application(data_dir);
    const auto admin = application.InitializeAdmin(username, password);
    std::cout << "Administrator initialized: " << admin.username << " (" << admin.id << ")\n";
    return 0;
}

int ReconcileCommand(int argc, char** argv) {
    std::filesystem::path data_dir;
    std::string repository_id;
    bool accept_current = false;
    for (int i = 3; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--accept-current") {
            accept_current = true;
        } else if ((option == "--data-dir" || option == "--repository") && i + 1 < argc) {
            if (option == "--data-dir") data_dir = argv[++i];
            else repository_id = argv[++i];
        } else {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown or incomplete command option");
        }
    }
    if (data_dir.empty() || repository_id.empty()) {
        throw hub::ApiError(400, "INVALID_ARGUMENT", "Provide data-dir and repository");
    }
    hub::Application application(data_dir);
    const auto report = application.ReconcileRepository(repository_id, accept_current);
    for (const auto& operation : report.operations) {
        std::cout << "operation " << operation.operation_id << ": " << operation.state
                  << (operation.accepted ? " (accepted as observed)" : "") << '\n';
        for (const auto& ref : operation.refs) {
            std::cout << "  " << ref.name << ": " << ref.outcome << '\n'
                      << "    old=" << ref.old_oid << '\n'
                      << "    expected=" << ref.new_oid << '\n'
                      << "    observed=" << ref.actual_oid.value_or("(absent)") << '\n';
        }
    }
    if (report.operations.empty()) std::cout << "No pending Git operations\n";
    std::cout << "repository " << report.repository_id << ": " << report.state << '\n';
    if (report.state == "reconciling") {
        std::cout << "Repository stays frozen; verify the refs above, then rerun with --accept-current\n";
        return 3;
    }
    return 0;
}

int PurgeCommand(int argc, char** argv) {
    std::filesystem::path data_dir;
    std::int64_t retention_days = 30;
    for (int i = 3; i < argc; ++i) {
        const std::string option = argv[i];
        if ((option == "--data-dir" || option == "--retention-days") && i + 1 < argc) {
            if (option == "--data-dir") {
                data_dir = argv[++i];
            } else {
                try {
                    retention_days = std::stoll(argv[++i]);
                } catch (const std::exception&) {
                    throw hub::ApiError(400, "INVALID_ARGUMENT", "Invalid retention-days");
                }
                if (retention_days < 0) {
                    throw hub::ApiError(400, "INVALID_ARGUMENT", "Invalid retention-days");
                }
            }
        } else {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown or incomplete command option");
        }
    }
    if (data_dir.empty()) {
        throw hub::ApiError(400, "INVALID_ARGUMENT", "Provide data-dir");
    }
    hub::Application application(data_dir);
    const auto cutoff = hub::platform::NowMs() - retention_days * 24 * 60 * 60 * 1000;
    const auto purged = application.PurgeDeletedRepositories(cutoff);
    std::cout << "Purged " << purged << " repositories\n";
    return 0;
}

int RepositoryCommand(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << kUsage;
        return 2;
    }
    const std::string subcommand = argv[2];
    if (subcommand == "reconcile") return ReconcileCommand(argc, argv);
    if (subcommand == "purge") return PurgeCommand(argc, argv);
    std::cerr << kUsage;
    return 2;
}

int SshCaInitCommand(int argc, char** argv) {
    std::filesystem::path output;
    bool force = false;
    for (int i = 3; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--force") {
            force = true;
        } else if (option == "--output" && i + 1 < argc) {
            output = argv[++i];
        } else {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown or incomplete command option");
        }
    }
    if (output.empty()) {
        throw hub::ApiError(400, "INVALID_ARGUMENT", "Provide output");
    }
    hub::ssh::CertificateAuthority::GenerateKeyFile(output, force);
    const auto ca = hub::ssh::CertificateAuthority::Load(output);
    std::cout << "SSH CA key written: " << output.string() << '\n'
              << ca.PublicKeyText() << '\n';
    return 0;
}

int SshCaPublicCommand(int argc, char** argv) {
    std::filesystem::path key;
    for (int i = 3; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--key" && i + 1 < argc) {
            key = argv[++i];
        } else {
            throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown or incomplete command option");
        }
    }
    if (key.empty()) {
        throw hub::ApiError(400, "INVALID_ARGUMENT", "Provide key");
    }
    const auto ca = hub::ssh::CertificateAuthority::Load(key);
    std::cout << ca.PublicKeyText() << '\n';
    return 0;
}

int SshCaCommand(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << kUsage;
        return 2;
    }
    const std::string subcommand = argv[2];
    if (subcommand == "init") return SshCaInitCommand(argc, argv);
    if (subcommand == "public") return SshCaPublicCommand(argc, argv);
    std::cerr << kUsage;
    return 2;
}

}

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            std::cerr << kUsage;
            return 2;
        }
        const std::string command = argv[1];
        if (command == "init") return InitCommand(argc, argv);
        if (command == "repository") return RepositoryCommand(argc, argv);
        if (command == "ssh-ca") return SshCaCommand(argc, argv);
        std::cerr << kUsage;
        return 2;
    } catch (const hub::ApiError& error) {
        std::cerr << error.code() << ": " << error.what() << '\n';
    } catch (const std::exception&) {
        std::cerr << "Command failed; check the data directory and dependencies\n";
    }
    return 1;
}
