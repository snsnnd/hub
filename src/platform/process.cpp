#include "platform/process.hpp"
#include "platform/observability.hpp"

#include "contracts/error.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace hub::platform {
namespace {

void ObserveProcessFailure(const char* code, const int* exit_code = nullptr) noexcept {
    RecordProcessFailure();
    try {
        std::map<std::string, std::string> fields{
            {"error_code", code},
            {"timeout", std::string_view(code) == "PROCESS_TIMEOUT" ? "true" : "false"}};
        if (exit_code) fields.emplace("exit_code", std::to_string(*exit_code));
        LogEvent("error", "process.failed", fields);
    } catch (...) {
        // Observability must not change process results or exception propagation.
    }
}

const char* ProcessErrorCode(const ApiError& error) noexcept {
    for (const char* code : {"PROCESS_INVALID", "PROCESS_UNAVAILABLE", "PROCESS_TIMEOUT",
                             "PROCESS_OUTPUT_LIMIT", "PROCESS_CANCELED"}) {
        if (error.code() == code) return code;
    }
    return "PROCESS_EXCEPTION";
}

[[noreturn]] void ProcessFailure(const char* code, const char* message) {
    throw ApiError(503, code, message);
}

void Validate(const ProcessOptions& options) {
    if (options.arguments.empty() || options.arguments.front().empty()) {
        throw ApiError(500, "PROCESS_INVALID", "Process command is empty");
    }
    if (options.max_output == 0 || options.timeout.count() <= 0) {
        throw ApiError(500, "PROCESS_INVALID", "Process limits are invalid");
    }
    for (const auto& argument : options.arguments) {
        if (argument.find('\0') != std::string::npos) {
            throw ApiError(500, "PROCESS_INVALID", "Process argument is invalid");
        }
    }
    for (const auto& [name, value] : options.environment) {
        if (name.empty() || name.find('=') != std::string::npos ||
            name.find('\0') != std::string::npos || value.find('\0') != std::string::npos) {
            throw ApiError(500, "PROCESS_INVALID", "Process environment is invalid");
        }
    }
}

template <typename F>
struct ScopeExit {
    F cleanup;
    ~ScopeExit() { cleanup(); }
};

void ConsumeOutput(const ProcessOptions& options, std::string& destination,
                   std::string_view chunk, bool stdout_stream) {
    if (stdout_stream && options.output_consumer) options.output_consumer(chunk);
    else destination.append(chunk);
}

bool Canceled(const ProcessOptions& options) {
    return options.cancellation && options.cancellation->load();
}

#ifndef _WIN32

void ClosePipe(int pipe[2]) {
    if (pipe[0] >= 0) close(pipe[0]);
    if (pipe[1] >= 0) close(pipe[1]);
    pipe[0] = pipe[1] = -1;
}

std::vector<std::string> Environment(const std::map<std::string, std::string>& overrides) {
    std::map<std::string, std::string> values;
    for (char** current = environ; current && *current; ++current) {
        const std::string entry(*current);
        const auto separator = entry.find('=');
        if (separator != std::string::npos) values[entry.substr(0, separator)] = entry.substr(separator + 1);
    }
    for (const auto& [name, value] : overrides) values[name] = value;
    std::vector<std::string> result;
    result.reserve(values.size());
    for (const auto& [name, value] : values) result.push_back(name + "=" + value);
    return result;
}

ProcessResult RunPosix(const ProcessOptions& options) {
    int input_pipe[2]{-1, -1};
    int output_pipe[2]{-1, -1};
    int error_pipe[2]{-1, -1};
    ScopeExit pipes{[&] { ClosePipe(input_pipe); ClosePipe(output_pipe); ClosePipe(error_pipe); }};
    if (pipe(input_pipe) != 0 || pipe(output_pipe) != 0 || pipe(error_pipe) != 0) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to create process pipes");
    }

    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to prepare process");
    }
    ScopeExit destroy_actions{[&] { posix_spawn_file_actions_destroy(&actions); }};
    const auto add = [&](int result) {
        if (result != 0) ProcessFailure("PROCESS_UNAVAILABLE", "Unable to prepare child process");
    };
    add(posix_spawn_file_actions_adddup2(&actions, input_pipe[0], STDIN_FILENO));
    add(posix_spawn_file_actions_adddup2(&actions, output_pipe[1], STDOUT_FILENO));
    add(posix_spawn_file_actions_adddup2(&actions, error_pipe[1], STDERR_FILENO));
#if defined(__GLIBC__)
    if (!options.working_directory.empty()) {
        add(posix_spawn_file_actions_addchdir_np(&actions, options.working_directory.c_str()));
    }
#else
    if (!options.working_directory.empty()) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Working directory is unsupported on this platform");
    }
#endif
    for (const int descriptor : {input_pipe[0], input_pipe[1], output_pipe[0], output_pipe[1],
                                 error_pipe[0], error_pipe[1]}) {
        add(posix_spawn_file_actions_addclose(&actions, descriptor));
    }
    posix_spawnattr_t attributes;
    add(posix_spawnattr_init(&attributes));
    ScopeExit destroy_attributes{[&] { posix_spawnattr_destroy(&attributes); }};
    // All descendants inherit this group, so inherited pipes cannot outlive the call.
    add(posix_spawnattr_setpgroup(&attributes, 0));
    add(posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP));

    std::vector<std::string> arguments = options.arguments;
    std::vector<char*> argument_pointers;
    for (auto& argument : arguments) argument_pointers.push_back(argument.data());
    argument_pointers.push_back(nullptr);
    auto environment = Environment(options.environment);
    std::vector<char*> environment_pointers;
    for (auto& entry : environment) environment_pointers.push_back(entry.data());
    environment_pointers.push_back(nullptr);

    pid_t process{};
    const int spawned = posix_spawnp(&process, argument_pointers.front(), &actions, &attributes,
                                     argument_pointers.data(), environment_pointers.data());
    if (spawned != 0) ProcessFailure("PROCESS_UNAVAILABLE", "Unable to start child process");

    ProcessResult result;
    std::atomic<std::size_t> output_size{};
    std::atomic<bool> exceeded{}, io_failed{};
    int status{};
    std::jthread writer, output_reader, error_reader;
    bool reaped{}, stopped{};
    const auto stop = [&] {
        if (stopped) return;
        kill(-process, SIGKILL);
        if (!reaped) {
            while (waitpid(process, &status, 0) < 0 && errno == EINTR) {}
        }
        stopped = true;
    };
    // Runs before jthread destructors, including when a thread constructor throws.
    ScopeExit child{stop};
    close(input_pipe[0]); input_pipe[0] = -1;
    close(output_pipe[1]); output_pipe[1] = -1;
    close(error_pipe[1]); error_pipe[1] = -1;

    static std::once_flag signal_once;
    std::call_once(signal_once, [] { std::signal(SIGPIPE, SIG_IGN); });
    const auto read_stream = [&](int descriptor, std::string& destination, bool stdout_stream) {
        try {
            char buffer[16384];
            for (;;) {
                const auto count = read(descriptor, buffer, sizeof(buffer));
                if (count > 0) {
                    const auto size = static_cast<std::size_t>(count);
                    const auto previous = output_size.fetch_add(size);
                    if (previous < options.max_output) {
                        ConsumeOutput(options, destination,
                                      {buffer, std::min(size, options.max_output - previous)}, stdout_stream);
                    }
                    if (size > options.max_output - std::min(previous, options.max_output)) {
                        if (!exceeded.exchange(true)) kill(-process, SIGKILL);
                    }
                    continue;
                }
                if (count < 0 && errno == EINTR) continue;
                break;
            }
        } catch (...) {
            io_failed.store(true);
            kill(-process, SIGKILL);
        }
    };
    writer = std::jthread([&] {
        std::size_t offset{};
        while (offset < options.input.size()) {
            const auto count = write(input_pipe[1], options.input.data() + offset, options.input.size() - offset);
            if (count > 0) offset += static_cast<std::size_t>(count);
            else if (count < 0 && errno == EINTR) continue;
            else break;
        }
        close(input_pipe[1]); input_pipe[1] = -1;
    });
    output_reader = std::jthread(read_stream, output_pipe[0], std::ref(result.output), true);
    error_reader = std::jthread(read_stream, error_pipe[0], std::ref(result.error), false);

    bool timed_out{}, canceled{}, wait_failed{};
    const auto deadline = std::chrono::steady_clock::now() + options.timeout;
    for (;;) {
        const auto waited = waitpid(process, &status, WNOHANG);
        if (waited == process) { reaped = true; break; }
        if (waited < 0 && errno != EINTR) { wait_failed = true; break; }
        if (Canceled(options)) { canceled = true; break; }
        if (std::chrono::steady_clock::now() >= deadline) { timed_out = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // Also remove background children after a successful parent exit, before joining pipes.
    stop();
    writer.join();
    output_reader.join();
    error_reader.join();
    if (canceled) ProcessFailure("PROCESS_CANCELED", "Child process canceled");
    if (timed_out) ProcessFailure("PROCESS_TIMEOUT", "Child process timed out");
    if (exceeded) ProcessFailure("PROCESS_OUTPUT_LIMIT", "Child process output exceeded its limit");
    if (wait_failed || io_failed) ProcessFailure("PROCESS_UNAVAILABLE", "Unable to monitor child process");
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
    else result.exit_code = 255;
    return result;
}

#else

std::wstring Wide(std::string_view input) {
    if (input.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                                          static_cast<int>(input.size()), nullptr, 0);
    if (count <= 0) ProcessFailure("PROCESS_INVALID", "Process text is not valid UTF-8");
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
                            static_cast<int>(input.size()), result.data(), count) != count) {
        ProcessFailure("PROCESS_INVALID", "Process text is not valid UTF-8");
    }
    return result;
}

std::wstring Quote(std::wstring_view argument) {
    std::wstring result = L"\"";
    std::size_t slashes{};
    for (const wchar_t value : argument) {
        if (value == L'\\') {
            ++slashes;
        } else if (value == L'\"') {
            result.append(slashes * 2 + 1, L'\\');
            result.push_back(value);
            slashes = 0;
        } else {
            result.append(slashes, L'\\');
            slashes = 0;
            result.push_back(value);
        }
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'\"');
    return result;
}

struct CaseInsensitive {
    bool operator()(const std::wstring& left, const std::wstring& right) const {
        return _wcsicmp(left.c_str(), right.c_str()) < 0;
    }
};

std::vector<wchar_t> EnvironmentBlock(const std::map<std::string, std::string>& overrides) {
    std::map<std::wstring, std::wstring, CaseInsensitive> values;
    LPWCH block = GetEnvironmentStringsW();
    if (!block) ProcessFailure("PROCESS_UNAVAILABLE", "Unable to read process environment");
    ScopeExit free_environment{[&] { FreeEnvironmentStringsW(block); }};
    for (const wchar_t* current = block; *current;) {
        std::wstring entry(current);
        current += entry.size() + 1;
        const auto separator = entry.find(L'=', entry.front() == L'=' ? 1 : 0);
        if (separator != std::wstring::npos) values[entry.substr(0, separator)] = entry.substr(separator + 1);
    }
    for (const auto& [name, value] : overrides) values[Wide(name)] = Wide(value);
    std::vector<wchar_t> result;
    for (const auto& [name, value] : values) {
        const auto entry = name + L"=" + value;
        result.insert(result.end(), entry.begin(), entry.end());
        result.push_back(L'\0');
    }
    result.push_back(L'\0');
    if (result.size() == 1) result.push_back(L'\0');
    return result;
}

void CloseHandleIf(HANDLE handle) {
    if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
}

ProcessResult RunWindows(const ProcessOptions& options) {
    // Prepare text before opening handles: invalid UTF-8 must not leak pipes.
    std::wstring command;
    for (const auto& argument : options.arguments) {
        if (!command.empty()) command.push_back(L' ');
        command += Quote(Wide(argument));
    }
    std::vector<wchar_t> command_buffer(command.begin(), command.end());
    command_buffer.push_back(L'\0');
    auto environment = EnvironmentBlock(options.environment);
    const auto working_directory = options.working_directory.wstring();

    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE input_read{}, input_write{}, output_read{}, output_write{}, error_read{}, error_write{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    PROCESS_INFORMATION process{};
    ScopeExit handles{[&] {
        CloseHandleIf(input_read); CloseHandleIf(input_write); CloseHandleIf(output_read);
        CloseHandleIf(output_write); CloseHandleIf(error_read); CloseHandleIf(error_write);
        CloseHandleIf(process.hThread); CloseHandleIf(process.hProcess); CloseHandleIf(job);
    }};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to create child process job");
    }
    if (!CreatePipe(&input_read, &input_write, &security, 0) ||
        !CreatePipe(&output_read, &output_write, &security, 0) ||
        !CreatePipe(&error_read, &error_write, &security, 0) ||
        !SetHandleInformation(input_write, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(output_read, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(error_read, HANDLE_FLAG_INHERIT, 0)) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to create process pipes");
    }

    // Restrict inheritance to these three handles, including concurrent RunProcess calls.
    SIZE_T attribute_size{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<unsigned char> attribute_storage(attribute_size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attribute_size)) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to prepare handle inheritance");
    }
    ScopeExit destroy_attributes{[&] { DeleteProcThreadAttributeList(attributes); }};
    HANDLE inherited[]{input_read, output_write, error_write};
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherited, sizeof(inherited), nullptr, nullptr)) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to restrict handle inheritance");
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input_read;
    startup.StartupInfo.hStdOutput = output_write;
    startup.StartupInfo.hStdError = error_write;
    startup.lpAttributeList = attributes;

    ProcessResult result;
    std::atomic<std::size_t> output_size{};
    std::atomic<bool> exceeded{}, io_failed{};
    bool stopped{};
    const auto stop = [&] {
        if (stopped) return;
        TerminateJobObject(job, 1);
        if (process.hProcess) {
            // Also covers assignment failure, while the new process is still suspended.
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, INFINITE);
        }
        stopped = true;
    };
    std::jthread writer, output_reader, error_reader;
    // Kill the tree before joining I/O, on every exit path (including thread allocation failure).
    ScopeExit child{stop};
    if (!CreateProcessW(nullptr, command_buffer.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED |
                            EXTENDED_STARTUPINFO_PRESENT,
                        environment.data(), working_directory.empty() ? nullptr : working_directory.c_str(),
                        &startup.StartupInfo, &process)) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to start child process");
    }
    CloseHandleIf(input_read); input_read = nullptr;
    CloseHandleIf(output_write); output_write = nullptr;
    CloseHandleIf(error_write); error_write = nullptr;
    // Never allow user code to run before it is contained in the job. Do not silently fall back.
    if (!AssignProcessToJobObject(job, process.hProcess) || ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
        ProcessFailure("PROCESS_UNAVAILABLE", "Unable to contain child process in job");
    }

    const auto read_stream = [&](HANDLE handle, std::string& destination, bool stdout_stream) {
        try {
            char buffer[16384];
            DWORD count{};
            while (ReadFile(handle, buffer, sizeof(buffer), &count, nullptr) && count > 0) {
                const auto size = static_cast<std::size_t>(count);
                const auto previous = output_size.fetch_add(size);
                if (previous < options.max_output) {
                    ConsumeOutput(options, destination,
                                  {buffer, std::min(size, options.max_output - previous)}, stdout_stream);
                }
                if (size > options.max_output - std::min(previous, options.max_output)) {
                    if (!exceeded.exchange(true)) TerminateJobObject(job, 1);
                }
            }
        } catch (...) {
            io_failed.store(true);
            TerminateJobObject(job, 1);
        }
    };
    writer = std::jthread([&] {
        std::size_t offset{};
        while (offset < options.input.size()) {
            DWORD written{};
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(options.input.size() - offset, 1U << 20));
            if (!WriteFile(input_write, options.input.data() + offset, chunk, &written, nullptr) || written == 0) break;
            offset += written;
        }
        CloseHandleIf(input_write); input_write = nullptr;
    });
    output_reader = std::jthread(read_stream, output_read, std::ref(result.output), true);
    error_reader = std::jthread(read_stream, error_read, std::ref(result.error), false);
    bool timed_out{}, canceled{}, wait_failed{};
    const auto deadline = std::chrono::steady_clock::now() + options.timeout;
    for (;;) {
        const auto waited = WaitForSingleObject(process.hProcess, 5);
        if (waited == WAIT_OBJECT_0) break;
        if (waited == WAIT_FAILED) { wait_failed = true; break; }
        if (Canceled(options)) { canceled = true; break; }
        if (std::chrono::steady_clock::now() >= deadline) { timed_out = true; break; }
    }
    DWORD exit_code{};
    if (!GetExitCodeProcess(process.hProcess, &exit_code)) wait_failed = true;
    // Terminate any background descendants even when the parent exited normally.
    stop();
    writer.join();
    output_reader.join();
    error_reader.join();
    if (canceled) ProcessFailure("PROCESS_CANCELED", "Child process canceled");
    if (timed_out) ProcessFailure("PROCESS_TIMEOUT", "Child process timed out");
    if (exceeded) ProcessFailure("PROCESS_OUTPUT_LIMIT", "Child process output exceeded its limit");
    if (wait_failed || io_failed) ProcessFailure("PROCESS_UNAVAILABLE", "Unable to monitor child process");
    result.exit_code = static_cast<int>(exit_code);
    return result;
}

#endif

}

ProcessResult RunProcess(const ProcessOptions& options) {
    try {
        Validate(options);
        if (Canceled(options)) ProcessFailure("PROCESS_CANCELED", "Child process canceled");
#ifndef _WIN32
        auto result = RunPosix(options);
#else
        auto result = RunWindows(options);
#endif
        if (result.exit_code != 0) ObserveProcessFailure("PROCESS_EXIT_NONZERO", &result.exit_code);
        return result;
    } catch (const ApiError& error) {
        ObserveProcessFailure(ProcessErrorCode(error));
        throw;
    } catch (...) {
        ObserveProcessFailure("PROCESS_EXCEPTION");
        throw;
    }
}

}
