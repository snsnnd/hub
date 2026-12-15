#include "platform/instance_lock.hpp"

#include "contracts/error.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace hub::platform {

InstanceLock::InstanceLock(const std::filesystem::path& lock_file) {
#ifdef _WIN32
    const HANDLE file = CreateFileW(lock_file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) {
            throw ApiError(409, "INSTANCE_IN_USE", "数据目录已被其他实例使用");
        }
        throw ApiError(503, "STORAGE_UNAVAILABLE", "无法锁定数据目录");
    }
    handle_ = file;
#else
    const int file = open(lock_file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (file < 0) {
        throw ApiError(503, "STORAGE_UNAVAILABLE", "无法锁定数据目录");
    }
    if (flock(file, LOCK_EX | LOCK_NB) != 0) {
        const int error = errno;
        close(file);
        if (error == EWOULDBLOCK || error == EAGAIN) {
            throw ApiError(409, "INSTANCE_IN_USE", "数据目录已被其他实例使用");
        }
        throw ApiError(503, "STORAGE_UNAVAILABLE", "无法锁定数据目录");
    }
    descriptor_ = file;
#endif
}

InstanceLock::~InstanceLock() {
#ifdef _WIN32
    if (handle_) {
        CloseHandle(static_cast<HANDLE>(handle_));
    }
#else
    if (descriptor_ >= 0) {
        close(descriptor_);
    }
#endif
}

}
