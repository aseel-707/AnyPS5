#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKitRequirements/libSceNKWebKitRequirements.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

template <typename TException, typename Callback>
bool ExpectThrowsPreservingErrno(Callback&& callback, int sentinelErrno) {
    errno = sentinelErrno;
    bool threw = false;
    try {
        callback();
    } catch (const TException&) {
        threw = true;
    }
    return threw && errno == sentinelErrno;
}

void* APS5_VABI HeapAllocate(std::size_t bytes) { return std::malloc(bytes); }
void APS5_VABI HeapFree(void* pointer) { std::free(pointer); }
void* APS5_VABI HeapCallocate(std::size_t count, std::size_t bytes) { return std::calloc(count, bytes); }
void* APS5_VABI HeapReallocate(void* pointer, std::size_t bytes) { return std::realloc(pointer, bytes); }
void* APS5_VABI UnexpectedAlign(std::size_t, std::size_t) { std::abort(); }
void* APS5_VABI UnexpectedRealign(void*, std::size_t, std::size_t) { std::abort(); }
int APS5_VABI UnexpectedPosixAlign(void**, std::size_t, std::size_t) { std::abort(); }

std::array<void*, 10> HeapApi() {
    return {reinterpret_cast<void*>(HeapAllocate), reinterpret_cast<void*>(HeapFree),
        reinterpret_cast<void*>(HeapCallocate), reinterpret_cast<void*>(HeapReallocate),
        reinterpret_cast<void*>(UnexpectedAlign), reinterpret_cast<void*>(UnexpectedRealign),
        reinterpret_cast<void*>(UnexpectedPosixAlign)};
}

int RunBasic(const char* backendPath) {
    errno = 31;
    if (wpe_loader_get_loaded_implementation_library_name() != nullptr || errno != 31) {
        std::fprintf(stderr, "wpe_loader_get_loaded_implementation_library_name was not null before init.\n");
        return 1;
    }

    auto* unmappedName = reinterpret_cast<const char*>(std::uintptr_t{0x1000});
    if (!ExpectThrowsPreservingErrno<std::runtime_error>([] { wpe_loader_init(nullptr); }, 32) ||
        !ExpectThrowsPreservingErrno<std::runtime_error>([unmappedName] { wpe_loader_init(unmappedName); }, 33)) {
        std::fprintf(stderr, "wpe_loader_init did not fault on null or unmapped name.\n");
        return 1;
    }

#ifndef _WIN32
    const long rawPageSize = ::sysconf(_SC_PAGESIZE);
    if (rawPageSize <= 0) return 1;
    const std::size_t pageSize = static_cast<std::size_t>(rawPageSize);
    void* mapping = ::mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) return 1;
    auto* base = static_cast<unsigned char*>(mapping);
    char* boundaryName = reinterpret_cast<char*>(base + pageSize - 3);
    std::memcpy(boundaryName, "lib", 3);
    if (::mprotect(base + pageSize, pageSize, PROT_NONE) != 0) {
        ::munmap(mapping, pageSize * 2);
        return 1;
    }
    const bool rejectedBoundary =
        ExpectThrowsPreservingErrno<std::runtime_error>([boundaryName] { wpe_loader_init(boundaryName); }, 34);
    ::munmap(mapping, pageSize * 2);
    if (!rejectedBoundary) {
        std::fprintf(stderr, "wpe_loader_init did not fault on cross-page unterminated name.\n");
        return 1;
    }
#endif

    errno = 35;
    if (wpe_loader_init("") || errno != 35) {
        std::fprintf(stderr, "wpe_loader_init accepted empty library name.\n");
        return 1;
    }
    errno = 36;
    if (wpe_loader_init("/nonexistent/wpe-backend-library.so") || errno != 36) {
        std::fprintf(stderr, "wpe_loader_init accepted missing library.\n");
        return 1;
    }
    if (wpe_loader_get_loaded_implementation_library_name() != nullptr) {
        std::fprintf(stderr, "wpe_loader_get_loaded_implementation_library_name changed after failed init.\n");
        return 1;
    }

    errno = 37;
    if (!wpe_loader_init(backendPath) || errno != 37) {
        std::fprintf(stderr, "wpe_loader_init failed to load valid backend library: %s\n", backendPath);
        return 1;
    }

    errno = 38;
    const char* loadedName = wpe_loader_get_loaded_implementation_library_name();
    if (!loadedName || std::strcmp(loadedName, backendPath) != 0 || errno != 38) {
        std::fprintf(stderr, "wpe_loader_get_loaded_implementation_library_name returned unexpected name.\n");
        return 1;
    }

    errno = 39;
    if (!wpe_loader_init(backendPath) || errno != 39 ||
        wpe_loader_get_loaded_implementation_library_name() != loadedName) {
        std::fprintf(stderr, "wpe_loader_init was not idempotent for the same library name.\n");
        return 1;
    }

    errno = 40;
    if (wpe_loader_init("different-backend.so") || errno != 40 ||
        wpe_loader_init("") ||
        wpe_loader_get_loaded_implementation_library_name() != loadedName) {
        std::fprintf(stderr, "wpe_loader_init allowed re-initialization with a different library.\n");
        return 1;
    }

    if (!ExpectThrowsPreservingErrno<std::runtime_error>([] { wpe_loader_init(nullptr); }, 41) ||
        wpe_loader_get_loaded_implementation_library_name() != loadedName) {
        std::fprintf(stderr, "wpe_loader_init did not fault on null after initialization.\n");
        return 1;
    }

    return 0;
}

int RunPasteboardBackend(const char* backendPath, const char* expectedValue) {
    if (!wpe_loader_init(backendPath)) {
        std::fprintf(stderr, "wpe_loader_init failed for %s\n", backendPath);
        return 1;
    }
    const char* loadedName = wpe_loader_get_loaded_implementation_library_name();
    if (!loadedName || std::strcmp(loadedName, backendPath) != 0) {
        std::fprintf(stderr, "wpe_loader_get_loaded_implementation_library_name mismatch.\n");
        return 1;
    }
    auto* singleton = wpe_pasteboard_get_singleton();
    if (!singleton || !singleton->interface) {
        std::fprintf(stderr, "wpe_pasteboard_get_singleton returned null.\n");
        return 1;
    }
    NKWebKit::WpePasteboardString value{};
    wpe_pasteboard_get_string(singleton, "text/plain", &value);
    if (!value.data || value.length != std::strlen(expectedValue) ||
        std::strcmp(value.data, expectedValue) != 0) {
        std::fprintf(stderr, "wpe_pasteboard_get_singleton did not use loaded backend interface.\n");
        return 1;
    }
    return 0;
}

int RunPasteboardFallback(const char* backendPath) {
    if (!wpe_loader_init(backendPath)) {
        std::fprintf(stderr, "wpe_loader_init failed for fallback backend %s\n", backendPath);
        return 1;
    }
    auto* singleton = wpe_pasteboard_get_singleton();
    if (!singleton || !singleton->interface) {
        std::fprintf(stderr, "wpe_pasteboard_get_singleton returned null on fallback backend.\n");
        return 1;
    }
    char key[] = "text/plain";
    char val[] = "fallback-ok";
    NKWebKit::WpePasteboardStringPair pair{{key, std::strlen(key)}, {val, std::strlen(val)}};
    NKWebKit::WpePasteboardStringMap map{&pair, 1};
    wpe_pasteboard_write(singleton, &map);
    NKWebKit::WpePasteboardString out{};
    wpe_pasteboard_get_string(singleton, "text/plain", &out);
    const bool ok = out.data && out.length == std::strlen(val) && std::strcmp(out.data, val) == 0;
    wpe_pasteboard_string_free(&out);
    if (!ok) {
        std::fprintf(stderr, "wpe_pasteboard_get_singleton fallback round-trip failed.\n");
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: %s <mode> <backend_library_path>\n", argv[0]);
        return EXIT_FAILURE;
    }
    std::array<void*, 10> heapApi = HeapApi();
    ApplicationHeapRegister_nid_no_patch(heapApi.data());
    const std::string mode = argv[1];
    const char* backendPath = argv[2];
    int status = 1;
    if (mode == "basic") {
        status = RunBasic(backendPath);
    } else if (mode == "loader_interface") {
        status = RunPasteboardBackend(backendPath, "loader-value");
    } else if (mode == "direct_symbol") {
        status = RunPasteboardBackend(backendPath, "direct-value");
    } else if (mode == "fallback") {
        status = RunPasteboardFallback(backendPath);
    } else {
        std::fprintf(stderr, "Unknown WPE loader test mode: %s\n", argv[1]);
        return EXIT_FAILURE;
    }
    if (status != 0) return EXIT_FAILURE;
    std::printf("WpeLoader (%s) passed.\n", argv[1]);
    return EXIT_SUCCESS;
}
