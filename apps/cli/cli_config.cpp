#include "cli_config.hpp"

#include "cli_error.hpp"
#include "cli_output.hpp"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hub::cli {
namespace fs = std::filesystem;

std::string NowIso() {
    const auto now = std::chrono::system_clock::now();
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &seconds);
#else
    gmtime_r(&seconds, &utc);
#endif
    std::ostringstream stream;
    stream << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3) << std::setfill('0')
           << milliseconds.count() << 'Z';
    return stream.str();
}

fs::path ResolveConfigPath(const std::optional<std::string>& flag) {
    if (flag.has_value()) {
        return *flag;
    }
    if (const char* value = std::getenv("HUB_CONFIG"); value != nullptr && *value != '\0') {
        return value;
    }
    if (const char* value = std::getenv("XDG_CONFIG_HOME"); value != nullptr && *value != '\0') {
        return fs::path(value) / "hub" / "config.json";
    }
#ifdef _WIN32
    if (const char* value = std::getenv("APPDATA"); value != nullptr && *value != '\0') {
        return fs::path(value) / "hub" / "config.json";
    }
#endif
    if (const char* value = std::getenv("HOME"); value != nullptr && *value != '\0') {
        return fs::path(value) / ".config" / "hub" / "config.json";
    }
#ifdef _WIN32
    if (const char* value = std::getenv("USERPROFILE"); value != nullptr && *value != '\0') {
        return fs::path(value) / ".config" / "hub" / "config.json";
    }
#endif
    throw CliError(2, "USAGE", "Cannot locate a config directory; pass --config PATH");
}

Config LoadConfig(const fs::path& path) {
    Config config;
    std::error_code error;
    if (!fs::exists(path, error)) {
        return config;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw CliError(1, "CONFIG", "Cannot read config file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    const Json::Value root = ParseJson(buffer.str(), "config file");
    if (!root.isObject()) {
        throw CliError(1, "CONFIG", "Config file must contain a JSON object");
    }
    config.server_url = root["server_url"].asString();
    config.username = root["username"].asString();
    config.token = root["access_token"].asString();
    config.token_expires_at = root["token_expires_at"].asString();
    return config;
}

void StoreConfig(const fs::path& path, const Config& config) {
    Json::Value root = Object();
    root["server_url"] = config.server_url;
    if (!config.username.empty()) {
        root["username"] = config.username;
    }
    if (!config.token.empty()) {
        root["access_token"] = config.token;
    }
    if (!config.token_expires_at.empty()) {
        root["token_expires_at"] = config.token_expires_at;
    }
    const std::string text = PrettyJson(root) + "\n";
    const fs::path parent = path.parent_path();
    std::error_code error;
    if (!parent.empty()) {
        fs::create_directories(parent, error);
        fs::permissions(parent, fs::perms::owner_all, fs::perm_options::replace, error);
    }
    const std::string temporary = path.string() + ".tmp";
#ifndef _WIN32
    const int descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descriptor < 0) {
        throw CliError(1, "CONFIG", "Cannot write config file: " + temporary);
    }
    const auto written = ::write(descriptor, text.data(), text.size());
    ::close(descriptor);
    if (written != static_cast<ssize_t>(text.size())) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        throw CliError(1, "CONFIG", "Cannot write config file: " + temporary);
    }
#else
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw CliError(1, "CONFIG", "Cannot write config file: " + temporary);
        }
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!output) {
            throw CliError(1, "CONFIG", "Cannot write config file: " + temporary);
        }
    }
#endif
    fs::rename(temporary, path, error);
    if (error) {
        std::error_code ignored;
        fs::remove(path, ignored);
        fs::rename(temporary, path, error);
        if (error) {
            throw CliError(1, "CONFIG", "Cannot replace config file: " + path.string());
        }
    }
}

}
