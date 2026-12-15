#pragma once

#include <filesystem>

namespace hub::platform {

class InstanceLock {
public:
    explicit InstanceLock(const std::filesystem::path& lock_file);
    ~InstanceLock();
    InstanceLock(const InstanceLock&) = delete;
    InstanceLock& operator=(const InstanceLock&) = delete;

private:
#ifdef _WIN32
    void* handle_{};
#else
    int descriptor_{-1};
#endif
};

}
