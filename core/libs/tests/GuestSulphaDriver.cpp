#include "prx/libSceSulphaDrv/libSceSulphaDrv.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int ErrorAlreadyInitialized = static_cast<int>(0x804D0001u);
constexpr int ErrorNotInitialized = static_cast<int>(0x804D0002u);
constexpr int ErrorInvalidArgument = static_cast<int>(0x804D0003u);
constexpr int ErrorNotConnected = static_cast<int>(0x804D0004u);

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "%s\n", message);
    std::abort();
}

template <typename Callable>
void RequireThrowsFault(Callable&& callable, const char* message) {
    try {
        callable();
    } catch (const std::runtime_error&) {
        return;
    }
    Require(false, message);
}

struct SulphaConfig {
    std::uint64_t size;
    std::uint64_t capacity;
    std::uint32_t setting;
    std::uint32_t port;
};
static_assert(sizeof(SulphaConfig) == 0x18);

constexpr SulphaConfig ValidConfig{0x18, 0x400000, 3, 4001};

class GuardedPage {
public:
    unsigned char* data = nullptr;
    std::size_t size = 0;
    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        data = static_cast<unsigned char*>(VirtualAlloc(nullptr, size * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(data != nullptr, "VirtualAlloc failed");
        DWORD previous = 0;
        Require(VirtualProtect(data + size, size, PAGE_NOACCESS, &previous) != 0, "VirtualProtect failed");
#else
        const auto pageSize = sysconf(_SC_PAGESIZE);
        Require(pageSize > 0, "sysconf failed");
        size = static_cast<std::size_t>(pageSize);
        auto* mapping = mmap(nullptr, size * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapping != MAP_FAILED, "mmap failed");
        data = static_cast<unsigned char*>(mapping);
        Require(mprotect(data + size, size, PROT_NONE) == 0, "mprotect failed");
#endif
    }
    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(data, 0, MEM_RELEASE);
#else
        munmap(data, size * 2);
#endif
    }
    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;
};

std::array<SulphaConfig, 13> InvalidConfigs() {
    std::array<SulphaConfig, 13> configs{};
    configs.fill(ValidConfig);
    configs[0].setting = 4;
    configs[1].setting = 0xFFFFFFFFu;
    configs[2].size = 0;
    configs[3].size = 0x17;
    configs[4].size = 0x19;
    configs[5].size = 0x231;
    configs[6].size = 0xFFFFFFFFFFFFFFFFull;
    configs[7].capacity = 0;
    configs[8].capacity = 0x3FF;
    configs[9].capacity = 0xFFFFFFFFu;
    configs[10].port = 0x10000;
    configs[11].port = 0xFFFFFFFFu;
    configs[12].size = 0x230;
    configs[12].capacity = 0x3FF;
    return configs;
}

void CheckNotInitializedAnswers() {
    std::uint64_t info = 0;
    Require(sceSulphaGetClientInfo(2, &info) == ErrorInvalidArgument, "GetClientInfo must reject client 2");
    Require(sceSulphaGetClientInfo(0xFFFFFFFFu, &info) == ErrorInvalidArgument, "GetClientInfo must reject client -1");
    Require(sceSulphaGetClientInfo(0, nullptr) == ErrorInvalidArgument, "GetClientInfo must reject a null info");
    Require(sceSulphaGetClientInfo(0, &info) == ErrorNotInitialized, "GetClientInfo(0) must report no init");
    Require(sceSulphaGetClientInfo(1, &info) == ErrorNotInitialized, "GetClientInfo(1) must report no init");
    Require(info == 0, "GetClientInfo must not write before initialization");

    Require(sceSulphaGetConnectedClientCount() == ErrorNotInitialized, "GetConnectedClientCount must report no init");

    const std::uint64_t message = 0;
    Require(sceSulphaMessage(3, &message) == ErrorInvalidArgument, "Message must reject type 3");
    Require(sceSulphaMessage(0xFFFFFFFFu, &message) == ErrorInvalidArgument, "Message must reject type -1");
    Require(sceSulphaMessage(0, nullptr) == ErrorInvalidArgument, "Message must reject a null message");
    for (const std::uint32_t type : {0u, 1u, 2u})
        Require(sceSulphaMessage(type, &message) == ErrorNotInitialized, "Message must report no init");

    const std::uint64_t bookmark = 0;
    Require(sceSulphaSetBookmark(nullptr) == ErrorInvalidArgument, "SetBookmark must reject a null bookmark");
    Require(sceSulphaSetBookmark(&bookmark) == ErrorNotInitialized, "SetBookmark must report no init");

    Require(sceSulphaShutdown() == ErrorNotInitialized, "Shutdown must report no init");
    Require(sceSulphaShutdown() == ErrorNotInitialized, "A second Shutdown must report no init");
}

void CheckConfigAnswers() {
    std::uint64_t needed = 0x5A5A;
    Require(sceSulphaGetNeededMemory(nullptr, &needed) == ErrorInvalidArgument,
            "GetNeededMemory must reject a null configuration");
    Require(sceSulphaGetNeededMemory(&ValidConfig, nullptr) == ErrorInvalidArgument,
            "GetNeededMemory must reject a null result pointer");
    Require(sceSulphaInit(nullptr) == ErrorInvalidArgument, "Init must reject a null configuration");
    for (const SulphaConfig& config : InvalidConfigs()) {
        Require(sceSulphaGetNeededMemory(&config, &needed) == ErrorInvalidArgument,
                "GetNeededMemory must reject an invalid configuration");
        Require(sceSulphaInit(&config) == ErrorInvalidArgument, "Init must reject an invalid configuration");
    }
    const SulphaConfig overflowConfig{0x18, std::numeric_limits<std::uint64_t>::max(), 3, 4001};
    Require(sceSulphaGetNeededMemory(&overflowConfig, &needed) == ErrorInvalidArgument,
            "GetNeededMemory must reject an overflowing capacity");
    Require(sceSulphaInit(&overflowConfig) == ErrorInvalidArgument,
            "Init must reject an overflowing capacity");
    Require(needed == 0x5A5A, "GetNeededMemory must not write for a rejected configuration");
}

void CheckFieldsReadInOrder() {
    GuardedPage page;
    unsigned char* config = page.data + page.size - 0x14;
    std::uint64_t needed = 0;
    const SulphaConfig cases[]{
        {0x18, 0x400000, 4, 0},
        {0x19, 0x400000, 3, 0},
        {0x18, 0x3FF, 3, 0},
    };
    for (const SulphaConfig& value : cases) {
        std::memcpy(config, &value, 0x14);
        Require(sceSulphaGetNeededMemory(config, &needed) == ErrorInvalidArgument,
                "GetNeededMemory must answer an earlier field before reading an unreadable port");
        Require(sceSulphaInit(config) == ErrorInvalidArgument,
                "Init must answer an earlier field before reading an unreadable port");
    }
}

void CheckNeededMemorySizing() {
    std::uint64_t neededDefault = 0;
    Require(sceSulphaGetNeededMemory(&ValidConfig, &neededDefault) == 0,
            "GetNeededMemory must succeed for default configuration");
    Require(neededDefault > ValidConfig.capacity && (neededDefault % 0x1000) == 0,
            "GetNeededMemory must return page-aligned size larger than capacity");

    const SulphaConfig minConfig{0x18, 0x400, 0, 0};
    std::uint64_t neededMin = 0;
    Require(sceSulphaGetNeededMemory(&minConfig, &neededMin) == 0,
            "GetNeededMemory must succeed for minimum capacity configuration");
    Require(neededMin > minConfig.capacity && (neededMin % 0x1000) == 0,
            "GetNeededMemory must align minimum capacity upward");
    Require(neededMin < neededDefault, "GetNeededMemory must scale monotonically with capacity");

    const SulphaConfig unalignedConfig{0x18, 0x1001, 2, 0xFFFF};
    std::uint64_t neededUnaligned = 0;
    Require(sceSulphaGetNeededMemory(&unalignedConfig, &neededUnaligned) == 0,
            "GetNeededMemory must succeed for unaligned capacity");
    Require(neededUnaligned > unalignedConfig.capacity && (neededUnaligned % 0x1000) == 0,
            "GetNeededMemory must align unaligned capacity upward");
    Require(neededUnaligned > neededMin && neededUnaligned < neededDefault,
            "GetNeededMemory must order unaligned capacity between minimum and default");

    std::array<unsigned char, 0x230> extended{};
    const SulphaConfig extendedHeader{0x230, 0x400000, 3, 4001};
    std::memcpy(extended.data(), &extendedHeader, sizeof(extendedHeader));
    std::uint64_t neededExtended = 0;
    Require(sceSulphaGetNeededMemory(extended.data(), &neededExtended) == 0,
            "GetNeededMemory must accept extended 0x230 configuration");
    Require(neededExtended == neededDefault,
            "GetNeededMemory must return consistent sizing for extended configuration");
}

void CheckGuestPointerFaults() {
    GuardedPage page;
    unsigned char* inaccessible = page.data + page.size;
    std::uint64_t needed = 0x5A5A;

    RequireThrowsFault([&] { sceSulphaGetNeededMemory(inaccessible, &needed); },
                       "GetNeededMemory must fault on unreadable configuration");
    RequireThrowsFault([&] { sceSulphaInit(inaccessible); },
                       "Init must fault on unreadable configuration");
    Require(needed == 0x5A5A, "GetNeededMemory must not modify output on config fault");

    unsigned char* truncatedPort = page.data + page.size - 0x14;
    std::memcpy(truncatedPort, &ValidConfig, 0x14);
    RequireThrowsFault([&] { sceSulphaGetNeededMemory(truncatedPort, &needed); },
                       "GetNeededMemory must fault when port crosses into guard page");
    RequireThrowsFault([&] { sceSulphaInit(truncatedPort); },
                       "Init must fault when port crosses into guard page");

    unsigned char* truncatedExtended = page.data + page.size - 0x18;
    const SulphaConfig extendedHeader{0x230, 0x400000, 3, 4001};
    std::memcpy(truncatedExtended, &extendedHeader, sizeof(extendedHeader));
    RequireThrowsFault([&] { sceSulphaGetNeededMemory(truncatedExtended, &needed); },
                       "GetNeededMemory must fault on truncated 0x230 configuration");
    RequireThrowsFault([&] { sceSulphaInit(truncatedExtended); },
                       "Init must fault on truncated 0x230 configuration");

    RequireThrowsFault([&] { sceSulphaGetNeededMemory(&ValidConfig, inaccessible); },
                       "GetNeededMemory must fault on unwritable result pointer");
    Require(sceSulphaShutdown() == ErrorNotInitialized,
            "Faulting Init calls must leave the module uninitialized");
}

void CheckInitializedLifecycle() {
    GuardedPage page;
    unsigned char* inaccessible = page.data + page.size;

    Require(sceSulphaInit(&ValidConfig) == 0, "Init must succeed for default configuration");
    Require(sceSulphaInit(&ValidConfig) == ErrorAlreadyInitialized,
            "Second Init must report already initialized");
    Require(sceSulphaInit(nullptr) == ErrorInvalidArgument,
            "Init must still reject null configuration while initialized");
    for (const SulphaConfig& config : InvalidConfigs()) {
        Require(sceSulphaInit(&config) == ErrorInvalidArgument,
                "Init must still reject invalid configuration while initialized");
    }

    std::uint64_t needed = 0;
    Require(sceSulphaGetNeededMemory(&ValidConfig, &needed) == 0 && needed > ValidConfig.capacity,
            "GetNeededMemory must continue working while initialized");

    Require(sceSulphaGetConnectedClientCount() == 0,
            "GetConnectedClientCount must report 0 clients after init");

    std::uint64_t info = 0x123456789ABCDEF0ull;
    Require(sceSulphaGetClientInfo(2, &info) == ErrorInvalidArgument,
            "GetClientInfo must reject client 2 while initialized");
    Require(sceSulphaGetClientInfo(0, nullptr) == ErrorInvalidArgument,
            "GetClientInfo must reject null info while initialized");
    Require(sceSulphaGetClientInfo(0, &info) == ErrorNotConnected,
            "GetClientInfo(0) must report not connected when no client is attached");
    Require(sceSulphaGetClientInfo(1, &info) == ErrorNotConnected,
            "GetClientInfo(1) must report not connected when no client is attached");
    Require(info == 0x123456789ABCDEF0ull,
            "GetClientInfo must not overwrite caller storage when no client is connected");
    RequireThrowsFault([&] { sceSulphaGetClientInfo(0, inaccessible); },
                       "GetClientInfo must fault on unwritable info while initialized");

    const std::uint64_t message = 0;
    Require(sceSulphaMessage(3, &message) == ErrorInvalidArgument,
            "Message must reject type 3 while initialized");
    Require(sceSulphaMessage(0, nullptr) == ErrorInvalidArgument,
            "Message must reject null message while initialized");
    for (const std::uint32_t type : {0u, 1u, 2u})
        Require(sceSulphaMessage(type, &message) == 0, "Message must succeed while initialized");
    RequireThrowsFault([&] { sceSulphaMessage(0, inaccessible); },
                       "Message must fault on unreadable message while initialized");

    const std::uint64_t bookmark = 0;
    Require(sceSulphaSetBookmark(nullptr) == ErrorInvalidArgument,
            "SetBookmark must reject null bookmark while initialized");
    Require(sceSulphaSetBookmark(&bookmark) == 0,
            "SetBookmark must succeed while initialized");
    RequireThrowsFault([&] { sceSulphaSetBookmark(inaccessible); },
                       "SetBookmark must fault on unreadable bookmark while initialized");

    Require(sceSulphaShutdown() == 0, "Shutdown must succeed while initialized");
    Require(sceSulphaShutdown() == ErrorNotInitialized,
            "Second Shutdown must report not initialized");
    CheckNotInitializedAnswers();

    std::array<unsigned char, 0x230> extended{};
    const SulphaConfig extendedHeader{0x230, 0x8000, 1, 5000};
    std::memcpy(extended.data(), &extendedHeader, sizeof(extendedHeader));
    Require(sceSulphaInit(extended.data()) == 0,
            "Re-init after shutdown must succeed with extended 0x230 configuration");
    Require(sceSulphaGetConnectedClientCount() == 0,
            "GetConnectedClientCount must report 0 clients after re-init");
    Require(sceSulphaShutdown() == 0, "Shutdown after re-init must succeed");
}

} // namespace

int main() {
    for (const int expectedErrno : {0, 7, 42}) {
        errno = expectedErrno;
        CheckNotInitializedAnswers();
        CheckConfigAnswers();
        CheckFieldsReadInOrder();
        CheckNeededMemorySizing();
        CheckGuestPointerFaults();
        CheckInitializedLifecycle();
        Require(errno == expectedErrno, "Sulpha driver calls must not change errno");
    }
    CheckNotInitializedAnswers();
}
