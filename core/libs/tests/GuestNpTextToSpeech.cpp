#include "prx/libSceNpTextToSpeech/libSceNpTextToSpeech.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool value) {
    if (!value) std::abort();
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
    constexpr int notInitialized = static_cast<int>(0x8194F009u);
    constexpr int alreadyInitialized = static_cast<int>(0x8194F008u);
    constexpr int invalidArgument = static_cast<int>(0x8194F004u);
    constexpr int sentinelErrno = 71;

    alignas(8) unsigned char param[0x40]{};
    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(nullptr) == invalidArgument);
    Require(errno == sentinelErrno);

    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(param) == invalidArgument);
    Require(errno == sentinelErrno);

    param[2] = 0x02;
    param[0] = 0x01;
    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(param) == invalidArgument);
    Require(errno == sentinelErrno);

    param[0] = 0x00;
    errno = 71;
    Require(Faults([] { sceNpTextToSpeechInitialize(reinterpret_cast<const void*>(std::uintptr_t{0x10})); }, "sceNpTextToSpeechInitialize"));
    Require(errno == 71);
    for (int call = 0; call < 2; ++call) {
        Require(sceNpTextToSpeechCreateContext() == notInitialized);
        Require(sceNpTextToSpeechDestroyContext() == notInitialized);
        Require(sceNpTextToSpeechGetEvent() == notInitialized);
        Require(sceNpTextToSpeechTerminate() == notInitialized);
        Require(libSceNpTextToSpeechUnknown__minus_wGjkwcjXWs_nid_no_patch() == notInitialized);
        Require(libSceNpTextToSpeechUnknown_APYz0RAIugo_nid_no_patch() == notInitialized);
        Require(libSceNpTextToSpeechUnknown_Fp7i5mx3JWM_nid_no_patch() == notInitialized);
        Require(libSceNpTextToSpeechUnknown_i3MidGD_minus_Zfk_nid_no_patch() == notInitialized);
        Require(libSceNpTextToSpeechUnknown_oIMRm6q4pUM_nid_no_patch() == notInitialized);
        Require(libSceNpTextToSpeechUnknown_rIXr2WILhUE_nid_no_patch() == notInitialized);
    }

    errno = sentinelErrno;
    Require(Faults([&] { sceNpTextToSpeechInitialize(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x10u))); }, "sceNpTextToSpeechInitialize"));
    Require(errno == sentinelErrno);
    Require(sceNpTextToSpeechTerminate() == notInitialized);

#ifndef _WIN32
    const long pageSizeRaw = sysconf(_SC_PAGESIZE);
    Require(pageSizeRaw > 0);
    const std::size_t pageSize = static_cast<std::size_t>(pageSizeRaw);
    void* mapping = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    auto* base = static_cast<unsigned char*>(mapping);
    Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0);

    errno = sentinelErrno;
    Require(Faults([&] { sceNpTextToSpeechInitialize(base + pageSize); }, "sceNpTextToSpeechInitialize"));
    Require(errno == sentinelErrno);

    base[pageSize - 2] = 0x00;
    base[pageSize - 1] = 0x00;
    errno = sentinelErrno;
    Require(Faults([&] { sceNpTextToSpeechInitialize(base + pageSize - 2); }, "sceNpTextToSpeechInitialize"));
    Require(errno == sentinelErrno);

    Require(munmap(mapping, pageSize * 2) == 0);
    Require(sceNpTextToSpeechTerminate() == notInitialized);
#endif

    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(param) == 0);
    Require(errno == sentinelErrno);

    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(param) == alreadyInitialized);
    Require(errno == sentinelErrno);

    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(nullptr) == invalidArgument);
    Require(errno == sentinelErrno);

    alignas(8) unsigned char badParam[0x40]{};
    badParam[2] = 0x01;
    errno = sentinelErrno;
    Require(sceNpTextToSpeechInitialize(badParam) == invalidArgument);
    Require(errno == sentinelErrno);

    errno = sentinelErrno;
    Require(Faults([&] { sceNpTextToSpeechInitialize(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x10u))); }, "sceNpTextToSpeechInitialize"));
    Require(errno == sentinelErrno);

    Require(sceNpTextToSpeechInitialize(param) == alreadyInitialized);

    Require(sceNpTextToSpeechTerminate() == 0);
    Require(sceNpTextToSpeechTerminate() == notInitialized);

    Require(sceNpTextToSpeechInitialize(param) == 0);
    Require(sceNpTextToSpeechInitialize(param) == alreadyInitialized);
    Require(sceNpTextToSpeechTerminate() == 0);
    Require(sceNpTextToSpeechTerminate() == notInitialized);

    return 0;
}
