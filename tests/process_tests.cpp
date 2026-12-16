#include "contracts/error.hpp"
#include "platform/process.hpp"
#include "platform/runner_paths.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <csignal>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void Check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

std::string Utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

bool Running(unsigned long pid) {
#ifdef _WIN32
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process) return false;
    const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return running;
#else
    if (kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) return false;
#if defined(__linux__)
    // An orphan zombie is already dead; WSL's init may reap it asynchronously.
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string text;
    std::getline(stat, text);
    const auto end = text.rfind(')');
    if (end != std::string::npos && end + 2 < text.size() && text[end + 2] == 'Z') return false;
#endif
    return true;
#endif
}

int Helper(int argc, char** argv) {
    const std::string mode = argv[2];
    if (mode == "echo") {
        for (int i = 3; i < argc; ++i) std::cout << std::string(argv[i]).size() << ':' << argv[i] << '\n';
        const char* value = std::getenv("HUB_PROCESS_TEST");
        std::cerr << (value ? value : "missing");
        return 7;
    }
    if (mode == "stream") {
#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        char buffer[16384];
        while (std::cin.read(buffer, sizeof(buffer)) || std::cin.gcount() > 0) {
            std::cout.write(buffer, std::cin.gcount());
        }
        std::cerr << "stream stderr";
        return 0;
    }
    if (mode == "stream-gated") {
        std::cout << "first" << std::flush;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!fs::exists(fs::u8path(argv[3])) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
        }
        if (!fs::exists(fs::u8path(argv[3]))) return 93;
        std::cout << "second";
        return 0;
    }
    if (mode == "cwd") {
        std::cout << Utf8(fs::current_path());
        return 0;
    }
    const fs::path marker = fs::u8path(argv[3]);
    if (mode == "linger") {
        {
            std::ofstream file(marker.string() + ".tmp");
#ifdef _WIN32
            file << GetCurrentProcessId();
#else
            file << getpid();
#endif
        }
        fs::rename(marker.string() + ".tmp", marker);
        std::this_thread::sleep_for(60s);
        return 0;
    }
    const auto self = fs::absolute(fs::u8path(argv[0]));
#ifdef _WIN32
    std::wstring command = L"\"" + self.wstring() + L"\" --helper linger \"" + marker.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(self.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process)) return 91;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
#else
    const auto child = fork();
    if (child < 0) return 91;
    if (child == 0) {
        execl(self.c_str(), self.c_str(), "--helper", "linger", marker.c_str(), nullptr);
        _exit(92);
    }
#endif
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!fs::exists(marker) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
    if (mode == "tree-exit") return 0;
    if (mode == "tree-flood" || mode == "tree-sink-error") {
        for (;;) std::cout << std::string(8192, 'x') << std::flush;
    }
    std::this_thread::sleep_for(60s);
    return 0;
}

void ExpectProcessError(const hub::platform::ProcessOptions& options, const char* code) {
    try {
        hub::platform::RunProcess(options);
    } catch (const hub::ApiError& error) {
        Check(error.code() == code, "Wrong process error code");
        return;
    }
    throw std::runtime_error("Expected process error was not raised");
}

void TestPaths() {
    for (const auto* path : {"dist/out.txt", ".hub/pipeline.json", "build-output/a b.txt", "COM10.txt"}) {
        hub::platform::ValidatePortableRelativePath(path, "test");
    }
    for (const auto* path : {"", "/absolute", "../escape", "a/../b", "a//b", "a/./b", "a/", "a\\b",
                             "C:/escape", "C:relative", "file:stream", "//server/share", "\\\\?\\C:\\a",
                             "NUL", "dir/con.txt", "AUX.json", "com1.log", "LPT9", "con .txt", "CONIN$",
                             "a.", "a ", "dir./file", "a?b", "a*b", "a|b", "a<b", "a>b", "a\"b",
                             "COM\xc2\xb9.txt", "LPT\xc2\xb3", "a\nb"}) {
        bool rejected{};
        try { hub::platform::ValidatePortableRelativePath(path, "test"); }
        catch (const hub::ApiError& error) { rejected = error.code() == "INVALID_ARGUMENT"; }
        Check(rejected, "Unsafe portable path was accepted");
    }
    bool rejected{};
    try { hub::platform::ValidatePortableRelativePath(std::string("a\0b", 3), "test"); }
    catch (const hub::ApiError&) { rejected = true; }
    Check(rejected, "NUL in path was accepted");
}

void TestProcesses(const fs::path& self, const fs::path& temp) {
    hub::platform::ProcessOptions options;
    options.arguments = {Utf8(self), "--helper", "echo", "", "a b", "a\"b", "end\\", "two\\\"quotes"};
    options.environment = {{"HUB_PROCESS_TEST", "environment value"}};
    auto result = hub::platform::RunProcess(options);
    Check(result.exit_code == 7, "Exit code was not preserved");
    Check(result.output == "0:\n3:a b\n3:a\"b\n4:end\\\n11:two\\\"quotes\n", "Argument quoting changed");
    Check(result.error == "environment value", "Environment or stderr was not preserved");
    options.arguments = {Utf8(self), "--helper", "cwd"};
    options.working_directory = temp;
    Check(fs::equivalent(fs::u8path(hub::platform::RunProcess(options).output), temp), "Working directory ignored");

    std::atomic<bool> cancel{true};
    options.cancellation = &cancel;
    options.arguments = {"hub-process-does-not-exist"};
    ExpectProcessError(options, "PROCESS_CANCELED");
    cancel.store(false);
    options.cancellation = nullptr;
    ExpectProcessError(options, "PROCESS_UNAVAILABLE");

    options = {};
    options.arguments = {Utf8(self), "--helper", "stream"};
    const std::string binary = std::string(2 * 1024 * 1024, 'x') + std::string("\0\r\n\xff", 4);
    options.input = binary;
    options.max_output = binary.size() + std::string("stream stderr").size();
    std::size_t received{}, calls{};
    options.output_consumer = [&](std::string_view chunk) {
        Check(chunk.size() <= 16384, "Stdout chunk was not bounded");
        Check(chunk == std::string_view(binary).substr(received, chunk.size()), "Streamed binary changed");
        received += chunk.size();
        ++calls;
    };
    result = hub::platform::RunProcess(options);
    Check(result.exit_code == 0 && result.output.empty() && result.error == "stream stderr",
          "Stream sink retained stdout or changed stderr");
    Check(received == binary.size() && calls > 1, "Stdout did not arrive in chunks");
    received = 0;
    --options.max_output;
    ExpectProcessError(options, "PROCESS_OUTPUT_LIMIT");
    Check(received <= options.max_output, "Stream sink bypassed combined output limit");

    options = {};
    const auto gate = temp / "stream-gate";
    options.arguments = {Utf8(self), "--helper", "stream-gated", Utf8(gate)};
    std::string streamed;
    options.output_consumer = [&](std::string_view chunk) {
        streamed.append(chunk);
        std::ofstream(gate) << "continue";
    };
    result = hub::platform::RunProcess(options);
    Check(result.exit_code == 0 && streamed == "firstsecond" && result.output.empty(),
          "Sink was not invoked before child exit");

    for (const auto* mode : {"tree-exit", "tree-wait", "tree-cancel", "tree-flood", "tree-sink-error"}) {
        const auto marker = temp / mode;
        options.arguments = {Utf8(self), "--helper", mode, Utf8(marker)};
        options.timeout = std::string(mode) == "tree-wait" ? 1500ms : 10s;
        options.max_output = 1024;
        options.output_consumer = [mode](std::string_view) {
            if (std::string_view(mode) == "tree-sink-error") throw std::runtime_error("sink failed");
        };
        // Exercise a blocked stdin writer as well as inherited stdout/stderr readers.
        const std::string input(2 * 1024 * 1024, 'i');
        options.input = input;
        cancel.store(false);
        options.cancellation = std::string(mode) == "tree-cancel" ? &cancel : nullptr;
        std::jthread canceler([&](std::stop_token stop) {
            while (!stop.stop_requested() && !fs::exists(marker)) std::this_thread::sleep_for(5ms);
            if (!stop.stop_requested()) cancel.store(true);
        });
        const auto start = std::chrono::steady_clock::now();
        if (std::string(mode) == "tree-exit") {
            Check(hub::platform::RunProcess(options).exit_code == 0, "Parent exit failed");
        } else {
            ExpectProcessError(options, std::string(mode) == "tree-wait" ? "PROCESS_TIMEOUT" :
                                        std::string(mode) == "tree-cancel" ? "PROCESS_CANCELED" :
                                        std::string(mode) == "tree-sink-error" ? "PROCESS_UNAVAILABLE" : "PROCESS_OUTPUT_LIMIT");
        }
        canceler.request_stop();
        canceler.join();
        Check(std::chrono::steady_clock::now() - start < 5s, "Inherited pipes delayed process cleanup");
        unsigned long pid{};
        std::ifstream(marker) >> pid;
        Check(pid != 0, "Descendant did not start");
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (Running(pid) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(5ms);
        Check(!Running(pid), "Descendant survived process cleanup");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--helper") return Helper(argc, argv);
    const auto temp = fs::temp_directory_path() / ("hub-process-tests-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        fs::create_directories(temp);
        TestPaths();
        TestProcesses(fs::absolute(fs::u8path(argv[0])), temp);
        fs::remove_all(temp);
        std::cout << "PASS: portable paths, process arguments, environment, cwd, streaming, cancellation and tree cleanup\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code ignored;
        fs::remove_all(temp, ignored);
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
