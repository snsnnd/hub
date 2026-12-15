#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace hub::platform {

struct ProcessOptions {
    std::vector<std::string> arguments;
    std::map<std::string, std::string> environment;
    std::string_view input;
    std::size_t max_output{1024 * 1024};
    std::chrono::milliseconds timeout{30000};
    std::filesystem::path working_directory;
    // Optional shared cancellation flag; must outlive RunProcess. Cancellation throws PROCESS_CANCELED.
    const std::atomic<bool>* cancellation{};
};

struct ProcessResult {
    int exit_code{};
    std::string output;
    std::string error;
};

ProcessResult RunProcess(const ProcessOptions& options);

}
