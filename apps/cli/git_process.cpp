#include "cli_error.hpp"
#include "git_process.hpp"

#include <cstdlib>
#include <string>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace hub::cli {
namespace {

void DisableGitPrompts() {
#ifdef _WIN32
    SetEnvironmentVariableA("GIT_TERMINAL_PROMPT", "0");
#else
    setenv("GIT_TERMINAL_PROMPT", "0", 1);
#endif
}

#ifdef _WIN32
std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) {
        return std::wstring();
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0);
    std::wstring output(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), output.data(), length);
    return output;
}

std::string QuoteArgument(const std::string& value) {
    if (!value.empty() && value.find_first_of(" \t\"") == std::string::npos) {
        return value;
    }
    std::string output = "\"";
    for (const char character : value) {
        if (character == '\"') {
            output += '\\';
        }
        output += character;
    }
    return output + '"';
}
#endif

}

int RunGit(const std::vector<std::string>& arguments) {
    DisableGitPrompts();
#ifdef _WIN32
    std::string command;
    for (const auto& argument : arguments) {
        if (!command.empty()) {
            command += ' ';
        }
        command += QuoteArgument(argument);
    }
    std::wstring wide = Utf8ToWide(command);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, wide.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup,
                       &process) == 0) {
        throw CliError(1, "GIT", "Cannot start git");
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
#else
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    const pid_t child = fork();
    if (child < 0) {
        throw CliError(1, "GIT", "Cannot fork for git");
    }
    if (child == 0) {
        execvp(argv[0], argv.data());
        ::_exit(127);
    }
    int status{};
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            throw CliError(1, "GIT", "Cannot wait for git");
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 1;
#endif
}

}
