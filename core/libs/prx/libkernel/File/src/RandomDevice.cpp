#include "prx/libkernel/File/include/RandomDevice.hpp"
#include "prx/libc/include/HostEntropy.hpp"

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

struct DeviceHolders {
    int shared = 0;
    bool exclusive = false;
};

std::mutex g_lockMutex;
std::condition_variable g_lockChanged;
DeviceHolders g_deviceLocks[2];

void ReleaseDeviceLock(int kind, int& held) {
    if (held == 0) return;
    std::lock_guard lock(g_lockMutex);
    auto& holders = g_deviceLocks[kind];
    if (held == 2) holders.exclusive = false;
    else if (held == 1) --holders.shared;
    held = 0;
    g_lockChanged.notify_all();
}

struct DeviceLockState {
    int kind;
    int held = 0;
    ~DeviceLockState() { ReleaseDeviceLock(kind, held); }
};

std::mutex g_mutex;
std::map<int, std::shared_ptr<DeviceLockState>> g_descriptors;
std::map<int, std::shared_ptr<DeviceLockState>> g_nullDescriptors;

}

namespace File {

bool IsRandomDevicePath(std::string_view path) {
    return path == "/dev/random" || path == "/dev/urandom";
}

int OpenRandomDevice() {
#ifdef _WIN32
    const int fd = ::_open("NUL", _O_RDONLY | _O_BINARY);
#else
    const int fd = ::open("/dev/null", O_RDONLY);
#endif
    if (fd < 0) return -1;
    std::lock_guard lock(g_mutex);
    g_descriptors[fd] = std::make_shared<DeviceLockState>(DeviceLockState{0, 0});
    return fd;
}

int OpenNullDevice(int flags) {
    const int access = flags & 3;
#ifdef _WIN32
    const int fd = ::_open("NUL", (access == 0 ? _O_RDONLY : access == 1 ? _O_WRONLY : _O_RDWR) | _O_BINARY);
#else
    const int fd = ::open("/dev/null", access == 0 ? O_RDONLY : access == 1 ? O_WRONLY : O_RDWR);
#endif
    if (fd < 0) return -1;
    std::lock_guard lock(g_mutex);
    g_nullDescriptors[fd] = std::make_shared<DeviceLockState>(DeviceLockState{1, 0});
    return fd;
}

bool IsNullDevice(int fd) {
    std::lock_guard lock(g_mutex);
    return g_nullDescriptors.contains(fd);
}

bool IsRandomDevice(int fd) {
    std::lock_guard lock(g_mutex);
    return g_descriptors.contains(fd);
}

bool ReadRandomDevice(int fd, void* buf, std::size_t nbytes) {
    std::lock_guard lock(g_mutex);
    if (!g_descriptors.contains(fd)) return false;
    HostEntropy_nid_no_patch(buf, nbytes);
    return true;
}

void RememberRandomDevice(int fd) {
    std::lock_guard lock(g_mutex);
    if (!g_descriptors.contains(fd)) g_descriptors[fd] = std::make_shared<DeviceLockState>(DeviceLockState{0, 0});
}

void DuplicateRandomDevice(int from, int to) {
    if (from == to) return;
    std::shared_ptr<DeviceLockState> droppedRandom;
    std::shared_ptr<DeviceLockState> droppedNull;
    {
        std::lock_guard lock(g_mutex);
        if (const auto oldRandom = g_descriptors.find(to); oldRandom != g_descriptors.end()) {
            droppedRandom = std::move(oldRandom->second);
            g_descriptors.erase(oldRandom);
        }
        if (const auto oldNull = g_nullDescriptors.find(to); oldNull != g_nullDescriptors.end()) {
            droppedNull = std::move(oldNull->second);
            g_nullDescriptors.erase(oldNull);
        }
        if (const auto sourceRandom = g_descriptors.find(from); sourceRandom != g_descriptors.end())
            g_descriptors[to] = sourceRandom->second;
        if (const auto sourceNull = g_nullDescriptors.find(from); sourceNull != g_nullDescriptors.end())
            g_nullDescriptors[to] = sourceNull->second;
    }
}

void ForgetRandomDevice(int fd) {
    std::shared_ptr<DeviceLockState> droppedRandom;
    std::shared_ptr<DeviceLockState> droppedNull;
    {
        std::lock_guard lock(g_mutex);
        if (const auto found = g_descriptors.find(fd); found != g_descriptors.end()) {
            droppedRandom = std::move(found->second);
            g_descriptors.erase(found);
        }
        if (const auto found = g_nullDescriptors.find(fd); found != g_nullDescriptors.end()) {
            droppedNull = std::move(found->second);
            g_nullDescriptors.erase(found);
        }
    }
}

int FlockDevice(int fd, int operation) {
    std::shared_ptr<DeviceLockState> state;
    {
        std::lock_guard lock(g_mutex);
        if (const auto found = g_descriptors.find(fd); found != g_descriptors.end()) state = found->second;
        else if (const auto nullFound = g_nullDescriptors.find(fd); nullFound != g_nullDescriptors.end()) state = nullFound->second;
    }
    if (!state) return -1;
    const int mode = operation & 8 ? 8 : operation & 2 ? 2 : operation & 1 ? 1 : 0;
    const bool nonblocking = (operation & 4) != 0;
    std::unique_lock lock(g_lockMutex);
    auto& holders = g_deviceLocks[state->kind];
    const auto release = [&] {
        if (state->held == 2) holders.exclusive = false;
        else if (state->held == 1) --holders.shared;
        state->held = 0;
    };
    const auto busy = [&] {
        const int others = holders.shared - (state->held == 1 ? 1 : 0);
        return (holders.exclusive && state->held != 2) || (mode == 2 && others != 0);
    };
    if (mode != 8 && busy()) {
        if (nonblocking) return 1;
        if (state->held != 0) {
            release();
            g_lockChanged.notify_all();
        }
        g_lockChanged.wait(lock, [&] { return !busy(); });
    }
    release();
    if (mode != 8) {
        if (mode == 2) holders.exclusive = true;
        else ++holders.shared;
        state->held = mode;
    }
    g_lockChanged.notify_all();
    return 0;
}

}
