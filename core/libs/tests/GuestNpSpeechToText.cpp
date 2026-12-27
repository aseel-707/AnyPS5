#include "prx/libSceNpSpeechToText/libSceNpSpeechToText.hpp"
#include "prx/libc/include/General.hpp"

#include "GuardedBuffer.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool value) {
    if (!value) std::abort();
}

template <typename TCall>
void RequireNotImplemented(TCall call, const char* name) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        (void)call();
    } catch (const std::runtime_error& error) {
        Require(NotImplementedCalls_nid_no_patch() == before + 1);
        Require(std::string(error.what()) == std::string(name) + " not implemented");
        return;
    }
    Require(false);
}

void RequireAllUnimplementedThrow() {
    RequireNotImplemented(sceNpSpeechToTextCreateContext, "sceNpSpeechToTextCreateContext");
    RequireNotImplemented(sceNpSpeechToTextDestroyContext, "sceNpSpeechToTextDestroyContext");
    RequireNotImplemented(sceNpSpeechToTextGetEvent, "sceNpSpeechToTextGetEvent");
    RequireNotImplemented(sceNpSpeechToTextStart, "sceNpSpeechToTextStart");
    RequireNotImplemented(sceNpSpeechToTextStop, "sceNpSpeechToTextStop");
}

template <typename Callable>
bool Faults(Callable&& callable, const char* function) {
    try {
        callable();
    } catch (const std::runtime_error& error) {
        const char* message = error.what();
        return std::strstr(message, function) != nullptr && std::strstr(message, "faults on") != nullptr;
    }
    return false;
}

} // namespace

int main() {
    constexpr int notInitialized = static_cast<int>(0x8193F000u);
    constexpr int alreadyInitialized = static_cast<int>(0x8193F001u);
    constexpr int invalidArgument = static_cast<int>(0x8193F003u);
    constexpr int sentinelErrno = 71;

    alignas(8) unsigned char param[0x40]{};
    errno = sentinelErrno;
    Require(sceNpSpeechToTextInitialize(nullptr) == invalidArgument);
    Require(errno == sentinelErrno);

    const auto* const unmapped = reinterpret_cast<const void*>(std::uintptr_t{0x10});
    errno = sentinelErrno;
    Require(Faults([&] { sceNpSpeechToTextInitialize(unmapped); }, "sceNpSpeechToTextInitialize"));
    Require(errno == sentinelErrno);

#if !defined(_WIN32)
    {
        const long pageSizeRaw = sysconf(_SC_PAGESIZE);
        Require(pageSizeRaw > 0);
        const std::size_t pageSize = static_cast<std::size_t>(pageSizeRaw);
        void* const mapping = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapping != MAP_FAILED);
        auto* const base = static_cast<unsigned char*>(mapping);
        std::memset(base, 0, pageSize);
        unsigned char* const straddling = base + pageSize - 0x20;
        straddling[2] = 0x02;
        Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0);
        errno = sentinelErrno;
        Require(Faults([&] { sceNpSpeechToTextInitialize(straddling); }, "sceNpSpeechToTextInitialize"));
        Require(errno == sentinelErrno);
        Require(munmap(mapping, pageSize * 2) == 0);
    }
#endif

    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[2] = 0x02;
    param[0] = 0x01;
    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[0] = 0x00;
    param[0x3f] = 1;
    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[0x3f] = 0;
    param[0x20] = 1;
    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[0x20] = 0;
    param[4] = 1;
    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[4] = 0;
    errno = 71;
    Require(Faults([] { sceNpSpeechToTextInitialize(reinterpret_cast<const void*>(std::uintptr_t{0x10})); }, "sceNpSpeechToTextInitialize"));
    Require(errno == 71);
    {
        GuardedBuffer guarded;
        auto* const header = guarded.At<std::byte>(sizeof(std::uint32_t));
        const std::uint32_t invalid = 0;
        std::memcpy(header, &invalid, sizeof(invalid));
        errno = 71;
        Require(sceNpSpeechToTextInitialize(header) == invalidArgument);
        Require(errno == 71);
    }
    {
        GuardedBuffer guarded;
        auto* const header = guarded.At<std::byte>(sizeof(std::uint32_t));
        const std::uint32_t valid = 0x20000u;
        std::memcpy(header, &valid, sizeof(valid));
        errno = 71;
        Require(Faults([&] { sceNpSpeechToTextInitialize(header); }, "sceNpSpeechToTextInitialize"));
        Require(errno == 71);
    }
    for (int call = 0; call < 2; ++call) {
        Require(sceNpSpeechToTextCreateContext() == notInitialized);
        Require(sceNpSpeechToTextDestroyContext() == notInitialized);
        Require(sceNpSpeechToTextGetEvent() == notInitialized);
        Require(sceNpSpeechToTextStart() == notInitialized);
        Require(sceNpSpeechToTextStop() == notInitialized);
        Require(sceNpSpeechToTextTerminate() == notInitialized);
    }

    errno = sentinelErrno;
    Require(sceNpSpeechToTextInitialize(param) == 0);
    Require(errno == sentinelErrno);

    Require(sceNpSpeechToTextInitialize(param) == alreadyInitialized);

    errno = sentinelErrno;
    Require(sceNpSpeechToTextInitialize(nullptr) == invalidArgument);
    Require(errno == sentinelErrno);
    errno = sentinelErrno;
    Require(Faults([&] { sceNpSpeechToTextInitialize(unmapped); }, "sceNpSpeechToTextInitialize"));
    Require(errno == sentinelErrno);
    param[4] = 1;
    Require(sceNpSpeechToTextInitialize(param) == invalidArgument);
    param[4] = 0;

    Require(sceNpSpeechToTextInitialize(param) == alreadyInitialized);

    RequireAllUnimplementedThrow();

    Require(sceNpSpeechToTextTerminate() == 0);
    Require(sceNpSpeechToTextTerminate() == notInitialized);

    Require(sceNpSpeechToTextCreateContext() == notInitialized);
    Require(sceNpSpeechToTextDestroyContext() == notInitialized);
    Require(sceNpSpeechToTextGetEvent() == notInitialized);
    Require(sceNpSpeechToTextStart() == notInitialized);
    Require(sceNpSpeechToTextStop() == notInitialized);

    Require(sceNpSpeechToTextInitialize(param) == 0);
    Require(sceNpSpeechToTextInitialize(param) == alreadyInitialized);
    RequireAllUnimplementedThrow();
    Require(sceNpSpeechToTextTerminate() == 0);

    for (int call = 0; call < 2; ++call) {
        Require(sceNpSpeechToTextCreateContext() == notInitialized);
        Require(sceNpSpeechToTextDestroyContext() == notInitialized);
        Require(sceNpSpeechToTextGetEvent() == notInitialized);
        Require(sceNpSpeechToTextStart() == notInitialized);
        Require(sceNpSpeechToTextStop() == notInitialized);
        Require(sceNpSpeechToTextTerminate() == notInitialized);
    }

    return 0;
}
