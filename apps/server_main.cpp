#include "app/application.hpp"
#include "contracts/error.hpp"
#include "platform/observability.hpp"
#include "transport/server.hpp"

#include <charconv>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

std::vector<std::string> SplitList(const std::string& value) {
    std::vector<std::string> items;
    std::size_t start{};
    while (start <= value.size()) {
        auto end = value.find(',', start);
        if (end == std::string::npos) end = value.size();
        std::string item = value.substr(start, end - start);
        if (!item.empty()) items.push_back(std::move(item));
        if (end == value.size()) break;
        start = end + 1;
    }
    return items;
}

}

int main(int argc, char** argv) {
    try {
        std::filesystem::path data_dir = "data";
        std::filesystem::path ssh_ca_key;
        std::string host = "127.0.0.1";
        unsigned int port = 8080;
        hub::knowledge::Options knowledge_options;
        for (int i = 1; i < argc; ++i) {
            const std::string option = argv[i];
            if (option == "--help") {
                std::cout << "Usage: hub-server --data-dir PATH --host ADDRESS --port PORT "
                             "[--knowledge-root PATH] [--knowledge-extensions LIST] "
                             "[--ssh-ca-key PATH]\n";
                return 0;
            }
            if (i + 1 >= argc) {
                throw hub::ApiError(400, "INVALID_ARGUMENT", "Missing command option value");
            }
            const std::string value = argv[++i];
            if (option == "--data-dir") data_dir = value;
            else if (option == "--ssh-ca-key") ssh_ca_key = value;
            else if (option == "--host") host = value;
            else if (option == "--knowledge-root") knowledge_options.root = value;
            else if (option == "--knowledge-extensions") knowledge_options.extensions = SplitList(value);
            else if (option == "--port") {
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
                if (error != std::errc{} || end != value.data() + value.size() || port == 0 || port > 65535) {
                    throw hub::ApiError(400, "INVALID_ARGUMENT", "Invalid port");
                }
            } else {
                throw hub::ApiError(400, "INVALID_ARGUMENT", "Unknown command option");
            }
        }
        if (host.empty()) throw hub::ApiError(400, "INVALID_ARGUMENT", "Host is required");
        if (!std::filesystem::is_regular_file(data_dir / "db" / "hub.db")) {
            hub::platform::LogEvent("error", "server.start_failed", {{"error_code", "NOT_INITIALIZED"}});
            std::cerr << "Initialize the data directory with hub-admin init before starting\n";
            return 1;
        }
        std::filesystem::path hook_executable;
        const auto companion = std::filesystem::absolute(argv[0]).parent_path();
        for (const auto& candidate : {companion / "hub-hook", companion / "hub-hook.exe"}) {
            if (std::filesystem::is_regular_file(candidate)) {
                hook_executable = candidate;
                break;
            }
        }
        auto application = std::make_shared<hub::Application>(
            data_dir, hook_executable, knowledge_options, ssh_ca_key);
        const auto ready = application->Ready();
        if (!ready.database || !ready.fts5 || !ready.initialized) {
            hub::platform::LogEvent("error", "server.start_failed", {{"error_code", "NOT_READY"}});
            std::cerr << "Startup readiness failed: verify schema, FTS5 and administrator initialization\n";
            return 1;
        }
        return hub::transport::RunHttpServer(std::move(application), host, static_cast<std::uint16_t>(port));
    } catch (const hub::ApiError& error) {
        hub::platform::LogEvent("error", "server.start_failed", {{"error_code", error.code()}});
        std::cerr << error.code() << ": " << error.what() << '\n';
    } catch (const std::exception&) {
        hub::platform::LogEvent("error", "server.start_failed", {{"error_code", "INTERNAL_ERROR"}});
        std::cerr << "Server startup failed; check the data directory and listener configuration\n";
    }
    return 1;
}
