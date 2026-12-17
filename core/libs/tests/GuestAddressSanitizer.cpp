#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <sys/resource.h>
#endif

#ifndef _WIN32
static std::atomic<int> gFailNewCountdown{0};

void* operator new(std::size_t bytes) {
    int remaining = gFailNewCountdown.load(std::memory_order_relaxed);
    while (remaining > 0) {
        if (gFailNewCountdown.compare_exchange_weak(remaining, remaining - 1, std::memory_order_acq_rel)) {
            if (remaining == 1) {
                throw std::bad_alloc();
            }
            break;
        }
    }
    if (void* ptr = std::malloc(bytes != 0 ? bytes : 1)) return ptr;
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
#endif

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

class GuestHeapBuffer {
public:
    explicit GuestHeapBuffer(std::size_t bytes) : bufferSize(bytes), ptr(static_cast<unsigned char*>(malloc_nid_postfix(bytes))) {
        Require(ptr != nullptr);
        std::memset(ptr, 0, bytes);
    }
    ~GuestHeapBuffer() {
        if (ptr != nullptr) free_nid_postfix(ptr);
    }
    GuestHeapBuffer(const GuestHeapBuffer&) = delete;
    GuestHeapBuffer& operator=(const GuestHeapBuffer&) = delete;

    unsigned char* data() noexcept { return ptr; }
    const unsigned char* data() const noexcept { return ptr; }
    std::size_t size() const noexcept { return bufferSize; }
    unsigned char& operator[](std::size_t index) noexcept { return ptr[index]; }
    const unsigned char& operator[](std::size_t index) const noexcept { return ptr[index]; }

private:
    std::size_t bufferSize;
    unsigned char* ptr;
};

#ifndef _WIN32
class GuestArenaRegion {
public:
    GuestArenaRegion(std::size_t bytes, std::size_t alignment)
        : regionSize(bytes), ptr(GuestArena::GuestArenaAllocate_nid_postfix(bytes, alignment)) {
        Require(ptr != nullptr);
    }
    ~GuestArenaRegion() {
        if (ptr != nullptr) {
            GuestArena::GuestArenaReset_nid_postfix(ptr, regionSize);
            GuestArena::GuestArenaRelease_nid_postfix(ptr, regionSize);
        }
    }
    GuestArenaRegion(const GuestArenaRegion&) = delete;
    GuestArenaRegion& operator=(const GuestArenaRegion&) = delete;

    void* data() noexcept { return ptr; }

private:
    std::size_t regionSize;
    void* ptr;
};
#endif

template <typename TFunc>
void RequireGuestFault(TFunc&& fn, const char* expectedExport) {
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        Require(message.find(expectedExport) != std::string::npos);
        Require(message.find("called with an input the console module faults on") != std::string::npos);
        Require(message.find("not implemented") == std::string::npos);
        threw = true;
    }
    Require(threw);
}

template <typename TFunc>
void RequireNotImplemented(TFunc&& fn, const char* expectedExport) {
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        Require(message.find(expectedExport) != std::string::npos);
        Require(message.find("not implemented") != std::string::npos);
        threw = true;
    }
    Require(threw);
}

void TestAllocatorAndIntrospection() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    Require(__sanitizer_get_estimated_allocated_size(0) == 16);
    Require(__sanitizer_get_estimated_allocated_size(1) == 16);
    Require(__sanitizer_get_estimated_allocated_size(16) == 16);
    Require(__sanitizer_get_estimated_allocated_size(17) == 32);
    Require(__sanitizer_get_estimated_allocated_size(std::numeric_limits<std::size_t>::max()) ==
            std::numeric_limits<std::size_t>::max());

    Require(__asan_malloc_usable_size(nullptr) == 0);
    Require(__sanitizer_get_ownership(nullptr) == 0);
    Require(__sanitizer_get_allocated_size(nullptr) == 0);
    Require(__sanitizer_get_allocated_size_fast(nullptr) == 0);
    Require(__sanitizer_get_allocated_begin(nullptr) == nullptr);

    int stackLocal = 42;
    Require(__sanitizer_get_ownership(&stackLocal) == 0);
    Require(__sanitizer_get_allocated_size(&stackLocal) == 0);
    Require(__sanitizer_get_allocated_size_fast(&stackLocal) == 0);
    Require(__sanitizer_get_allocated_begin(&stackLocal) == nullptr);

    void* p = __asan_malloc(64);
    Require(p != nullptr);
    Require(__sanitizer_get_ownership(p) == 1);
    Require(__asan_malloc_usable_size(p) == 64);
    Require(__sanitizer_get_allocated_size(p) == 64);
    Require(__sanitizer_get_allocated_size_fast(p) == 64);
    Require(__sanitizer_get_allocated_begin(p) == p);
    Require(__sanitizer_get_allocated_begin(static_cast<unsigned char*>(p) + 31) == p);
    Require(__sanitizer_get_allocated_begin(static_cast<unsigned char*>(p) + 63) == p);
    Require(__sanitizer_get_allocated_begin(static_cast<unsigned char*>(p) + 64) == nullptr);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 64);
    Require(__sanitizer_get_heap_size() >= baseline + 64);
    (void)__sanitizer_get_free_bytes();
    Require(__asan_region_is_poisoned(p, 64) == nullptr);

    __asan_memset(p, 0x5A, 64);
    void* grown = __asan_realloc(p, 128);
    Require(grown != nullptr);
    Require(__sanitizer_get_ownership(grown) == 1);
    Require(__sanitizer_get_allocated_size(grown) == 128);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 128);
    auto* grownBytes = static_cast<unsigned char*>(grown);
    for (std::size_t i = 0; i < 64; ++i) Require(grownBytes[i] == 0x5A);

    void* shrunk = __asan_realloc(grown, 32);
    Require(shrunk != nullptr);
    Require(__sanitizer_get_allocated_size(shrunk) == 32);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 32);
    if (shrunk == grown) {
        Require(__asan_address_is_poisoned(static_cast<unsigned char*>(shrunk) + 32) == 1);
        Require(__asan_address_is_poisoned(static_cast<unsigned char*>(shrunk) + 31) == 0);
    }

    __asan_free(shrunk);
    Require(__sanitizer_get_ownership(shrunk) == 0);
    Require(__sanitizer_get_allocated_size(shrunk) == 0);
    Require(__sanitizer_get_allocated_begin(shrunk) == nullptr);
    Require(__asan_address_is_poisoned(shrunk) == 0);
    Require(__asan_region_is_poisoned(shrunk, 128) == nullptr);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);

    __asan_free(nullptr);

    void* fromNullRealloc = __asan_realloc(nullptr, 48);
    Require(fromNullRealloc != nullptr);
    Require(__sanitizer_get_allocated_size(fromNullRealloc) == 48);
    __asan_free(fromNullRealloc);

    void* zeroed = __asan_calloc(16, 4);
    Require(zeroed != nullptr);
    Require(__sanitizer_get_allocated_size(zeroed) == 64);
    auto* zeroBytes = static_cast<unsigned char*>(zeroed);
    for (std::size_t i = 0; i < 64; ++i) Require(zeroBytes[i] == 0);
    __asan_free(zeroed);

    errno = 0;
    Require(__asan_calloc(std::numeric_limits<std::size_t>::max(), 2) == nullptr);
    Require(errno == ENOMEM);

    void* aligned1 = __asan_memalign(64, 96);
    Require(aligned1 != nullptr);
    Require((reinterpret_cast<std::uintptr_t>(aligned1) % 64) == 0);
    Require(__sanitizer_get_allocated_size(aligned1) == 96);
    __asan_free(aligned1);

    void* aligned2 = __asan_aligned_alloc(64, 128);
    Require(aligned2 != nullptr);
    Require((reinterpret_cast<std::uintptr_t>(aligned2) % 64) == 0);
    Require(__sanitizer_get_allocated_size(aligned2) == 128);

    void* realigned = __asan_reallocalign(aligned2, 256, 128);
    Require(realigned != nullptr);
    Require((reinterpret_cast<std::uintptr_t>(realigned) % 128) == 0);
    Require(__sanitizer_get_allocated_size(realigned) == 256);
    __asan_free(realigned);

    GuestHeapBuffer pmSlot(sizeof(void*));
    auto* pm = reinterpret_cast<void**>(pmSlot.data());
    *pm = nullptr;
    Require(__asan_posix_memalign(nullptr, 64, 64) == EINVAL);
    Require(__asan_posix_memalign(pm, 3, 64) == EINVAL);
    Require(*pm == nullptr);
    Require(__asan_posix_memalign(pm, 128, 80) == 0);
    Require(*pm != nullptr);
    Require((reinterpret_cast<std::uintptr_t>(*pm) % 128) == 0);
    Require(__sanitizer_get_allocated_size(*pm) == 80);
    __asan_free(*pm);

    Require(__sanitizer_get_current_allocated_bytes() == baseline);

    void* reusedCandidate = __asan_malloc(64);
    Require(reusedCandidate != nullptr);
    __asan_poison_memory_region(reusedCandidate, 64);
    __asan_free(reusedCandidate);
    Require(__asan_region_is_poisoned(reusedCandidate, 64) == nullptr);
    std::vector<void*> libcBlocks;
    for (int i = 0; i < 64; ++i) {
        void* raw = malloc_nid_postfix(64);
        Require(raw != nullptr);
        Require(__asan_memset(raw, 0x33, 64) == raw);
        libcBlocks.push_back(raw);
    }
    for (void* raw : libcBlocks) free_nid_postfix(raw);

    std::vector<void*> alignmentProbes;
    void* unaligned256 = nullptr;
    for (int i = 0; i < 32; ++i) {
        void* candidate = __asan_malloc(64);
        Require(candidate != nullptr);
        if ((reinterpret_cast<std::uintptr_t>(candidate) % 256) != 0) {
            unaligned256 = candidate;
            break;
        }
        alignmentProbes.push_back(candidate);
    }
    Require(unaligned256 != nullptr);
    Require(__asan_memset(unaligned256, 0x77, 64) == unaligned256);
    void* zeroRealigned = __asan_reallocalign(unaligned256, 0, 256);
    Require(zeroRealigned != nullptr);
    Require(zeroRealigned != unaligned256);
    Require((reinterpret_cast<std::uintptr_t>(zeroRealigned) % 256) == 0);
    Require(__sanitizer_get_ownership(unaligned256) == 1);
    Require(__sanitizer_get_allocated_size(unaligned256) == 64);
    Require(__sanitizer_get_ownership(zeroRealigned) == 1);
    Require(__sanitizer_get_allocated_size(zeroRealigned) == 0);
    Require(__asan_memset(unaligned256, 0x22, 64) == unaligned256);
    __asan_free(zeroRealigned);
    __asan_free(unaligned256);
    for (void* probe : alignmentProbes) __asan_free(probe);

    void* liveForReject = __asan_malloc(64);
    Require(liveForReject != nullptr);
    Require(__asan_reallocalign(liveForReject, 0, std::size_t{1} << 63) == nullptr);
    Require(__sanitizer_get_ownership(liveForReject) == 1);
    Require(__sanitizer_get_allocated_size(liveForReject) == 64);
    Require(__asan_region_is_poisoned(liveForReject, 64) == nullptr);
    Require(__asan_memset(liveForReject, 0x44, 64) == liveForReject);
    __asan_free(liveForReject);

    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestMemoryIntrinsics() {
    GuestHeapBuffer src(8192);
    GuestHeapBuffer dst(8192);
    for (std::size_t i = 0; i < src.size(); ++i) {
        src[i] = static_cast<unsigned char>((i * 13 + 7) & 0xFF);
    }

    Require(__asan_memcpy(dst.data(), src.data(), 0) == dst.data());
    Require(__asan_memcpy(dst.data(), src.data(), src.size()) == dst.data());
    Require(std::memcmp(dst.data(), src.data(), src.size()) == 0);

    Require(__asan_memset(dst.data(), 0xA5, 0) == dst.data());
    Require(__asan_memset(dst.data(), 0xA5, dst.size()) == dst.data());
    for (std::size_t i = 0; i < dst.size(); ++i) Require(dst[i] == 0xA5);

    GuestHeapBuffer overlap(64);
    for (std::size_t i = 0; i < overlap.size(); ++i) overlap[i] = static_cast<unsigned char>(i);
    Require(__asan_memmove(overlap.data() + 8, overlap.data(), 32) == overlap.data() + 8);
    for (std::size_t i = 0; i < 32; ++i) Require(overlap[i + 8] == static_cast<unsigned char>(i));
    Require(__asan_memmove(overlap.data(), overlap.data() + 8, 32) == overlap.data());
    for (std::size_t i = 0; i < 32; ++i) Require(overlap[i] == static_cast<unsigned char>(i));
    Require(__asan_memmove(overlap.data(), overlap.data(), 32) == overlap.data());

    RequireGuestFault([&] { __asan_memcpy(nullptr, src.data(), 4); }, "__asan_memcpy");
    RequireGuestFault([&] { __asan_memcpy(dst.data(), nullptr, 4); }, "__asan_memcpy");
    RequireGuestFault([&] { __asan_memmove(nullptr, src.data(), 4); }, "__asan_memmove");
    RequireGuestFault([&] { __asan_memset(nullptr, 0, 4); }, "__asan_memset");

    __asan_poison_memory_region(dst.data() + 10, 4);
    RequireGuestFault([&] { __asan_memcpy(dst.data(), src.data(), 32); }, "__asan_memcpy");
    RequireGuestFault([&] { __asan_memmove(src.data(), dst.data(), 32); }, "__asan_memmove");
    RequireGuestFault([&] { __asan_memset(dst.data(), 0, 32); }, "__asan_memset");
    __asan_unpoison_memory_region(dst.data() + 10, 4);
    Require(__asan_memset(dst.data(), 0x11, 32) == dst.data());

#ifndef _WIN32
    const long pageSizeLong = sysconf(_SC_PAGESIZE);
    Require(pageSizeLong > 0);
    const auto pageSize = static_cast<std::size_t>(pageSizeLong);
    {
        GuestArenaRegion roRegion(pageSize, pageSize);
        void* readOnlyPage = mmap(roRegion.data(), pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        Require(readOnlyPage == roRegion.data());
        RequireGuestFault([&] { __asan_memmove(readOnlyPage, readOnlyPage, 1); }, "__asan_memmove");
    }

    {
        std::FILE* tempFile = std::tmpfile();
        Require(tempFile != nullptr);
        const int fd = fileno(tempFile);
        Require(fd >= 0);
        Require(ftruncate(fd, pageSizeLong) == 0);
        GuestArenaRegion truncRegion(pageSize, pageSize);
        void* truncPage = mmap(truncRegion.data(), pageSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
        Require(truncPage == truncRegion.data());
        Require(ftruncate(fd, 0) == 0);
        RequireGuestFault([&] { __asan_memmove(truncPage, truncPage, 1); }, "__asan_memmove");
        Require(std::fclose(tempFile) == 0);
    }
#endif
}

void TestUnalignedAccess() {
    GuestHeapBuffer buffer(32);
    __sanitizer_unaligned_store16(buffer.data() + 1, 0xBEEFu);
    Require(__sanitizer_unaligned_load16(buffer.data() + 1) == 0xBEEFu);

    __sanitizer_unaligned_store32(buffer.data() + 3, 0x12345678u);
    Require(__sanitizer_unaligned_load32(buffer.data() + 3) == 0x12345678u);

    __sanitizer_unaligned_store64(buffer.data() + 5, 0x0123456789ABCDEFull);
    Require(__sanitizer_unaligned_load64(buffer.data() + 5) == 0x0123456789ABCDEFull);

    RequireGuestFault([] { (void)__sanitizer_unaligned_load16(nullptr); }, "__sanitizer_unaligned_load16");
    RequireGuestFault([] { (void)__sanitizer_unaligned_load32(nullptr); }, "__sanitizer_unaligned_load32");
    RequireGuestFault([] { (void)__sanitizer_unaligned_load64(nullptr); }, "__sanitizer_unaligned_load64");
    RequireGuestFault([] { __sanitizer_unaligned_store16(nullptr, 1); }, "__sanitizer_unaligned_store16");
    RequireGuestFault([] { __sanitizer_unaligned_store32(nullptr, 1); }, "__sanitizer_unaligned_store32");
    RequireGuestFault([] { __sanitizer_unaligned_store64(nullptr, 1); }, "__sanitizer_unaligned_store64");

#ifndef _WIN32
    const long pageSizeLong = sysconf(_SC_PAGESIZE);
    Require(pageSizeLong > 0);
    const auto pageSize = static_cast<std::size_t>(pageSizeLong);
    GuestArenaRegion guardRegion(pageSize, pageSize);
    void* guardPage = mmap(guardRegion.data(), pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    Require(guardPage == guardRegion.data());
    RequireGuestFault([&] { (void)__sanitizer_unaligned_load16(guardPage); }, "__sanitizer_unaligned_load16");
    RequireGuestFault([&] { __sanitizer_unaligned_store32(guardPage, 7); }, "__sanitizer_unaligned_store32");
    const std::size_t beforePosixMemalign = __sanitizer_get_current_allocated_bytes();
    RequireGuestFault([&] { (void)__asan_posix_memalign(static_cast<void**>(guardPage), 64, 64); }, "__asan_posix_memalign");
    Require(__sanitizer_get_current_allocated_bytes() == beforePosixMemalign);
#endif
}

void TestPoisonAndContainers() {
    std::array<unsigned char, 128> buf{};
    auto* base = buf.data();

    Require(__asan_address_is_poisoned(base) == 0);
    Require(__asan_region_is_poisoned(base, buf.size()) == nullptr);
    Require(__asan_region_is_poisoned(base, 0) == nullptr);

    __asan_poison_memory_region(base + 10, 20);
    __asan_poison_memory_region(base + 30, 10);
    Require(__asan_address_is_poisoned(base + 9) == 0);
    Require(__asan_address_is_poisoned(base + 10) == 1);
    Require(__asan_address_is_poisoned(base + 39) == 1);
    Require(__asan_address_is_poisoned(base + 40) == 0);
    Require(__asan_region_is_poisoned(base, buf.size()) == base + 10);

    __asan_unpoison_memory_region(base + 15, 10);
    Require(__asan_address_is_poisoned(base + 14) == 1);
    Require(__asan_address_is_poisoned(base + 15) == 0);
    Require(__asan_address_is_poisoned(base + 24) == 0);
    Require(__asan_address_is_poisoned(base + 25) == 1);
    Require(__asan_region_is_poisoned(base + 15, 10) == nullptr);
    Require(__asan_region_is_poisoned(base + 15, 11) == base + 25);

    __asan_unpoison_memory_region(base, buf.size());
    Require(__asan_region_is_poisoned(base, buf.size()) == nullptr);

    const auto stackAddr = reinterpret_cast<std::uintptr_t>(base + 64);
    __asan_poison_stack_memory(stackAddr, 16);
    Require(__asan_address_is_poisoned(base + 64) == 1);
    Require(__asan_address_is_poisoned(base + 79) == 1);
    Require(__asan_address_is_poisoned(base + 80) == 0);
    __asan_unpoison_stack_memory(stackAddr, 16);
    Require(__asan_region_is_poisoned(base + 64, 16) == nullptr);

    const auto redzoneAddr = reinterpret_cast<std::uintptr_t>(base + 96);
    __asan_poison_intra_object_redzone(redzoneAddr, 12);
    Require(__asan_address_is_poisoned(base + 96) == 1);
    Require(__asan_address_is_poisoned(base + 107) == 1);
    Require(__asan_address_is_poisoned(base + 108) == 0);
    __asan_unpoison_intra_object_redzone(redzoneAddr, 12);
    Require(__asan_region_is_poisoned(base + 96, 12) == nullptr);

    __sanitizer_annotate_contiguous_container(base, base + 64, base + 64, base + 24);
    Require(__sanitizer_verify_contiguous_container(base, base + 24, base + 64) == 1);
    Require(__sanitizer_contiguous_container_find_bad_address(base, base + 24, base + 64) == nullptr);

    __asan_poison_memory_region(base + 12, 1);
    Require(__sanitizer_verify_contiguous_container(base, base + 24, base + 64) == 0);
    Require(__sanitizer_contiguous_container_find_bad_address(base, base + 24, base + 64) == base + 12);
    __asan_unpoison_memory_region(base + 12, 1);

    __asan_unpoison_memory_region(base + 40, 2);
    Require(__sanitizer_verify_contiguous_container(base, base + 24, base + 64) == 0);
    Require(__sanitizer_contiguous_container_find_bad_address(base, base + 24, base + 64) == base + 40);

    __sanitizer_annotate_contiguous_container(base, base + 64, base + 24, base + 64);
    Require(__sanitizer_verify_contiguous_container(base, base + 64, base + 64) == 1);

    RequireGuestFault([&] { __sanitizer_annotate_contiguous_container(base + 10, base, base, base); }, "__sanitizer_annotate_contiguous_container");
    RequireGuestFault([&] { __sanitizer_annotate_contiguous_container(base, base + 10, base + 20, base + 5); }, "__sanitizer_annotate_contiguous_container");

    __sanitizer_annotate_double_ended_contiguous_container(base, base + 64, base, base + 64, base + 16, base + 48);
    Require(__sanitizer_verify_double_ended_contiguous_container(base, base + 16, base + 48, base + 64) == 1);
    Require(__sanitizer_double_ended_contiguous_container_find_bad_address(base, base + 16, base + 48, base + 64) == nullptr);

    __asan_unpoison_memory_region(base + 4, 1);
    Require(__sanitizer_verify_double_ended_contiguous_container(base, base + 16, base + 48, base + 64) == 0);
    Require(__sanitizer_double_ended_contiguous_container_find_bad_address(base, base + 16, base + 48, base + 64) == base + 4);
    __asan_poison_memory_region(base + 4, 1);

    __asan_poison_memory_region(base + 20, 1);
    Require(__sanitizer_double_ended_contiguous_container_find_bad_address(base, base + 16, base + 48, base + 64) == base + 20);
    __asan_unpoison_memory_region(base + 20, 1);

    __asan_unpoison_memory_region(base + 55, 1);
    Require(__sanitizer_double_ended_contiguous_container_find_bad_address(base, base + 16, base + 48, base + 64) == base + 55);

    __sanitizer_annotate_double_ended_contiguous_container(base, base + 64, base + 16, base + 48, base, base + 64);
    Require(__sanitizer_verify_double_ended_contiguous_container(base, base, base + 64, base + 64) == 1);
    RequireGuestFault([&] {
        __sanitizer_annotate_double_ended_contiguous_container(base, base + 64, base + 32, base + 16, base + 16, base + 32);
    }, "__sanitizer_annotate_double_ended_contiguous_container");
}

void TestConcurrentMovedRealloc() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    constexpr int threadCount = 4;
    constexpr int iterations = 200;
    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (int t = 0; t < threadCount; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < iterations; ++i) {
                void* p = __asan_malloc(32);
                Require(p != nullptr);
                Require(__asan_memset(p, static_cast<int>((t + i) & 0xFF), 32) == p);
                void* q = __asan_realloc(p, 512);
                Require(q != nullptr);
                Require(__asan_memset(q, static_cast<int>((t + i + 1) & 0xFF), 512) == q);
                __asan_free(q);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestErrnoPreservationAndUnimplemented() {
    GuestHeapBuffer data(16);
    errno = EAGAIN;
    __asan_poison_memory_region(data.data(), 8);
    Require(errno == EAGAIN);
    Require(__asan_address_is_poisoned(data.data()) == 1);
    Require(errno == EAGAIN);
    __asan_unpoison_memory_region(data.data(), 8);
    Require(errno == EAGAIN);
    __sanitizer_unaligned_store32(data.data() + 1, 0xCAFEBABEu);
    Require(errno == EAGAIN);
    Require(__sanitizer_unaligned_load32(data.data() + 1) == 0xCAFEBABEu);
    Require(errno == EAGAIN);
    void* p = __asan_malloc(24);
    Require(p != nullptr);
    Require(errno == EAGAIN);
    __asan_free(p);
    Require(errno == EAGAIN);

    RequireNotImplemented([] { (void)__asan_describe_address(); }, "__asan_describe_address");
    RequireNotImplemented([] { (void)__sanitizer_purge_allocator(); }, "__sanitizer_purge_allocator");
}

void TestRepeatedInPlaceResizeTailPoison() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    void* p = __asan_malloc(200);
    Require(p != nullptr);
    Require(__asan_memset(p, 0x11, 200) == p);

    void* shrunk = __asan_realloc(p, 184);
    Require(shrunk == p);
    Require(__sanitizer_get_allocated_size(shrunk) == 184);
    auto* bytes = static_cast<unsigned char*>(shrunk);
    Require(__asan_address_is_poisoned(bytes + 183) == 0);
    Require(__asan_address_is_poisoned(bytes + 184) == 1);
    Require(__asan_address_is_poisoned(bytes + 199) == 1);
    RequireGuestFault([&] { __asan_memset(shrunk, 0x22, 190); }, "__asan_memset");

    void* sameSize = __asan_realloc(shrunk, 184);
    Require(sameSize == shrunk);
    Require(__sanitizer_get_allocated_size(sameSize) == 184);
    auto* sameBytes = static_cast<unsigned char*>(sameSize);
    Require(__asan_address_is_poisoned(sameBytes + 183) == 0);
    Require(__asan_address_is_poisoned(sameBytes + 184) == 1);
    Require(__asan_address_is_poisoned(sameBytes + 199) == 1);
    RequireGuestFault([&] { __asan_memset(sameSize, 0x33, 190); }, "__asan_memset");
    Require(__asan_memset(sameSize, 0x33, 184) == sameSize);

    void* partialGrow = __asan_realloc(sameSize, 192);
    Require(partialGrow == sameSize);
    Require(__sanitizer_get_allocated_size(partialGrow) == 192);
    auto* growBytes = static_cast<unsigned char*>(partialGrow);
    Require(__asan_region_is_poisoned(partialGrow, 192) == nullptr);
    Require(__asan_memset(partialGrow, 0x44, 192) == partialGrow);
    Require(__asan_address_is_poisoned(growBytes + 192) == 1);
    Require(__asan_address_is_poisoned(growBytes + 199) == 1);
    RequireGuestFault([&] { __asan_memset(partialGrow, 0x55, 196); }, "__asan_memset");

    __asan_free(partialGrow);
    Require(__asan_region_is_poisoned(partialGrow, 200) == nullptr);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestPinnedLeaseRefusal() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    constexpr std::size_t largeSize = 512 * 1024;
    void* p = __asan_malloc(largeSize);
    Require(p != nullptr);
    auto* bytes = static_cast<unsigned char*>(p);
    __asan_poison_memory_region(bytes + 64, 32);
    Require(__asan_address_is_poisoned(bytes + 64) == 1);
    Require(__asan_address_is_poisoned(bytes + 95) == 1);

    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    bool threwPinned = false;
    try {
        __asan_free(p);
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        Require(message.find("is still pinned") != std::string::npos);
        Require(message.find("not implemented") == std::string::npos);
        threwPinned = true;
    }
    Require(threwPinned);
    Require(__sanitizer_get_ownership(p) == 1);
    Require(__sanitizer_get_allocated_size(p) == largeSize);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + largeSize);
    Require(__asan_address_is_poisoned(bytes + 64) == 1);
    Require(__asan_address_is_poisoned(bytes + 95) == 1);

    bool reallocThrewPinned = false;
    try {
        (void)__asan_realloc(p, largeSize * 2);
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        Require(message.find("is still pinned") != std::string::npos);
        Require(message.find("not implemented") == std::string::npos);
        reallocThrewPinned = true;
    }
    Require(reallocThrewPinned);
    Require(__sanitizer_get_ownership(p) == 1);
    Require(__sanitizer_get_allocated_size(p) == largeSize);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + largeSize);
    Require(__asan_address_is_poisoned(bytes + 64) == 1);
    Require(__asan_address_is_poisoned(bytes + 95) == 1);

    lease.clear();
    __asan_free(p);
    Require(__sanitizer_get_ownership(p) == 0);
    Require(__sanitizer_get_allocated_size(p) == 0);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
    Require(__asan_region_is_poisoned(bytes, largeSize) == nullptr);
}

void TestMetadataAllocationFailureSafety() {
#ifndef _WIN32
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();

    std::array<unsigned char, 128> buf{};
    auto* base = buf.data();
    __asan_poison_memory_region(base, buf.size());
    Require(__asan_address_is_poisoned(base) == 1);
    Require(__asan_address_is_poisoned(base + 127) == 1);

    gFailNewCountdown.store(1, std::memory_order_release);
    bool splitThrew = false;
    try {
        __asan_unpoison_memory_region(base + 32, 32);
    } catch (const std::bad_alloc&) {
        splitThrew = true;
    }
    gFailNewCountdown.store(0, std::memory_order_release);
    Require(splitThrew);
    for (std::size_t i = 0; i < buf.size(); ++i) {
        Require(__asan_address_is_poisoned(base + i) == 1);
    }
    __asan_unpoison_memory_region(base, buf.size());
    Require(__asan_region_is_poisoned(base, buf.size()) == nullptr);

    auto requireBadAlloc = [&](auto&& fn) {
        gFailNewCountdown.store(1, std::memory_order_release);
        bool threw = false;
        try {
            fn();
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        gFailNewCountdown.store(0, std::memory_order_release);
        Require(threw);
        Require(__sanitizer_get_current_allocated_bytes() == baseline);
    };

    requireBadAlloc([] { (void)__asan_malloc(64); });
    requireBadAlloc([] { (void)__asan_calloc(8, 8); });
    requireBadAlloc([] { (void)__asan_memalign(64, 64); });
    requireBadAlloc([] { (void)__asan_aligned_alloc(64, 64); });
    requireBadAlloc([] { (void)__asan_reallocalign(nullptr, 64, 64); });

    void* orig = __asan_malloc(32);
    Require(orig != nullptr);
    Require(__asan_memset(orig, 0xAB, 32) == orig);
    gFailNewCountdown.store(1, std::memory_order_release);
    bool reallocThrew = false;
    try {
        (void)__asan_realloc(orig, 4096);
    } catch (const std::bad_alloc&) {
        reallocThrew = true;
    }
    gFailNewCountdown.store(0, std::memory_order_release);
    Require(reallocThrew);
    Require(__sanitizer_get_ownership(orig) == 1);
    Require(__sanitizer_get_allocated_size(orig) == 32);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 32);
    auto* origBytes = static_cast<unsigned char*>(orig);
    for (std::size_t i = 0; i < 32; ++i) Require(origBytes[i] == 0xAB);
    __asan_free(orig);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
#endif
}

void TestPartialWriteAndStraddlingPosixMemalign() {
#ifndef _WIN32
    const long pageSizeLong = sysconf(_SC_PAGESIZE);
    Require(pageSizeLong > 0);
    const std::size_t pageSize = static_cast<std::size_t>(pageSizeLong);

    {
        GuestArenaRegion twoRegion(pageSize * 2, pageSize);
        void* twoPages = mmap(twoRegion.data(), pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        Require(twoPages == twoRegion.data());
        auto* page0 = static_cast<unsigned char*>(twoPages);
        Require(mprotect(page0 + pageSize, pageSize, PROT_NONE) == 0);
        std::memset(page0, 0x55, pageSize);

        RequireGuestFault([&] { __asan_memset(page0, 0xAA, pageSize + 16); }, "__asan_memset");
        for (std::size_t i = 0; i < pageSize; ++i) Require(page0[i] == 0x55);

        GuestHeapBuffer srcBuf(pageSize + 16);
        std::memset(srcBuf.data(), 0xCC, srcBuf.size());
        RequireGuestFault([&] { __asan_memcpy(page0, srcBuf.data(), pageSize + 16); }, "__asan_memcpy");
        for (std::size_t i = 0; i < pageSize; ++i) Require(page0[i] == 0x55);
    }

    {
        GuestArenaRegion roRegion(pageSize, pageSize);
        void* roPage = mmap(roRegion.data(), pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        Require(roPage == roRegion.data());
        RequireGuestFault([&] { __asan_memmove(roPage, roPage, 32); }, "__asan_memmove");
        RequireGuestFault([&] { __asan_memset(roPage, 0x11, 32); }, "__asan_memset");
    }

    {
        std::FILE* tempFile = std::tmpfile();
        Require(tempFile != nullptr);
        const int fd = fileno(tempFile);
        Require(fd >= 0);
        Require(ftruncate(fd, static_cast<off_t>(pageSize * 2)) == 0);
        GuestArenaRegion mappedRegion(pageSize * 2, pageSize);
        void* mapped = mmap(mappedRegion.data(), pageSize * 2, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
        Require(mapped == mappedRegion.data());
        auto* mappedBytes = static_cast<unsigned char*>(mapped);
        const std::array<unsigned char, 4> sentinel{0xDE, 0xAD, 0xBE, 0xEF};
        std::memcpy(mappedBytes + pageSize - 4, sentinel.data(), sentinel.size());
        Require(ftruncate(fd, static_cast<off_t>(pageSize)) == 0);

        const std::size_t beforeAlloc = __sanitizer_get_current_allocated_bytes();
        void** straddlingSlot = reinterpret_cast<void**>(mappedBytes + pageSize - 4);
        RequireGuestFault([&] { (void)__asan_posix_memalign(straddlingSlot, 64, 64); }, "__asan_posix_memalign");
        Require(__sanitizer_get_current_allocated_bytes() == beforeAlloc);
        Require(std::memcmp(mappedBytes + pageSize - 4, sentinel.data(), sentinel.size()) == 0);

        Require(std::fclose(tempFile) == 0);
    }
#endif
}

void TestDirectInPlaceResizeOomPreservesRegistration() {
#ifndef _WIN32
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    void* gpuBlock = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 128);
    Require(gpuBlock != nullptr);
    std::memset(gpuBlock, 0x5A, 128);

    bool sawFailedResize = false;
    for (int failAt = 1; failAt <= 10; ++failAt) {
        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* resized = nullptr;
        bool threw = false;
        try {
            resized = __asan_realloc(gpuBlock, 64);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        gFailNewCountdown.store(0, std::memory_order_release);
        if (resized == nullptr || threw) {
            sawFailedResize = true;
            GuestAllocations::Mutation mutation;
            const auto range = mutation.Find(gpuBlock);
            Require(range.bytes == 128);
            auto* bytes = static_cast<unsigned char*>(gpuBlock);
            for (std::size_t i = 0; i < 128; ++i) Require(bytes[i] == 0x5A);
        } else {
            Require(resized == gpuBlock);
            Require(__asan_realloc(gpuBlock, 128) == gpuBlock);
            std::memset(gpuBlock, 0x5A, 128);
        }
    }
    Require(sawFailedResize);
    Require(__asan_realloc(gpuBlock, 64) == gpuBlock);
    __asan_free(gpuBlock);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
#endif
}

void TestLargeMovedResizeCacheOomSafety() {
#ifndef _WIN32
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    constexpr std::size_t kInitialSize = 96 * 1024;
    constexpr std::size_t kGrownSize = 192 * 1024;
    for (int failAt = 1; failAt <= 20; ++failAt) {
        void* block = __asan_malloc(kInitialSize);
        Require(block != nullptr);
        std::memset(block, 0x3C, kInitialSize);

        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* moved = nullptr;
        bool threw = false;
        try {
            moved = __asan_realloc(block, kGrownSize);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        gFailNewCountdown.store(0, std::memory_order_release);

        if (moved != nullptr) {
            Require(!threw);
            Require(__sanitizer_get_ownership(moved) == 1);
            Require(__sanitizer_get_allocated_size(moved) == kGrownSize);
            auto* bytes = static_cast<unsigned char*>(moved);
            for (std::size_t i = 0; i < kInitialSize; i += 4096) Require(bytes[i] == 0x3C);
            __asan_free(moved);
        } else {
            Require(__sanitizer_get_ownership(block) == 1);
            Require(__sanitizer_get_allocated_size(block) == kInitialSize);
            auto* bytes = static_cast<unsigned char*>(block);
            for (std::size_t i = 0; i < kInitialSize; i += 4096) Require(bytes[i] == 0x3C);
            __asan_free(block);
        }
        Require(__sanitizer_get_current_allocated_bytes() == baseline);
    }
#endif
}

std::atomic<bool> gThrowInUnmapObserver{false};
std::vector<std::pair<std::uintptr_t, std::size_t>> gObservedUnmaps;

void RecordingUnmapObserver(std::uintptr_t address, std::size_t bytes) {
    if (gThrowInUnmapObserver.load(std::memory_order_acquire)) {
        throw std::bad_alloc();
    }
    gObservedUnmaps.emplace_back(address, bytes);
}

void TestThrowingUnmapObserverConsistency() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    gObservedUnmaps.clear();
    gThrowInUnmapObserver.store(true, std::memory_order_release);
    GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(&RecordingUnmapObserver);
    struct ObserverReset {
        ~ObserverReset() {
            gThrowInUnmapObserver.store(false, std::memory_order_release);
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
        }
    } observerReset;

    void* direct = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 4096);
    Require(direct != nullptr);
    const auto directAddr = reinterpret_cast<std::uintptr_t>(direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 4096);

    void* shrunkThrowing = __asan_realloc(direct, 3072);
    Require(shrunkThrowing == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 3072);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 3072);
    Require(__asan_malloc_usable_size(direct) == 3072);
    Require(gObservedUnmaps.empty());

    void* blockedGrow = __asan_realloc(direct, 4096);
    Require(blockedGrow == nullptr);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 3072);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 3072);
    Require(__asan_malloc_usable_size(direct) == 3072);
    Require(gObservedUnmaps.empty());

    gThrowInUnmapObserver.store(false, std::memory_order_release);
    void* shrunk = __asan_realloc(direct, 2048);
    Require(shrunk == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 2048);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 2048);
    Require(__asan_malloc_usable_size(direct) == 2048);
    Require(gObservedUnmaps.size() == 2);
    Require(gObservedUnmaps[0].first == directAddr + 3072 && gObservedUnmaps[0].second == 1024);
    Require(gObservedUnmaps[1].first == directAddr + 2048 && gObservedUnmaps[1].second == 1024);

    void* moved = __asan_realloc(direct, 32768);
    Require(moved != nullptr && moved != direct);
    const auto movedAddr = reinterpret_cast<std::uintptr_t>(moved);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(moved) == 32768);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(moved) == 32768);
    Require(__asan_malloc_usable_size(moved) == 32768);
    Require(gObservedUnmaps.size() == 3);
    Require(gObservedUnmaps[2].first == directAddr && gObservedUnmaps[2].second == 2048);

    __asan_free(moved);
    Require(gObservedUnmaps.size() == 4);
    Require(gObservedUnmaps[3].first == movedAddr && gObservedUnmaps[3].second == 32768);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestLargeCacheEvictionLeaseRetry() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    constexpr std::size_t kInitialSize = 128 * 1024;

    void* block = __asan_malloc(kInitialSize);
    Require(block != nullptr);
    const auto blockAddr = reinterpret_cast<std::uintptr_t>(block);
    std::uint64_t initialBacking = 0;
    {
        const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(initialRange != nullptr);
        initialBacking = initialRange->backingSerial;
    }

    {
        auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(GuestHeap::GuestHeapDeferFree_nid_no_patch(block));
        Require(__sanitizer_get_ownership(block) == 0);
        Require(__sanitizer_get_current_allocated_bytes() == baseline);

        const auto pinnedRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(pinnedRange != nullptr && pinnedRange->backingSerial == initialBacking);

        void* probe = __asan_malloc(kInitialSize);
        Require(probe != nullptr && probe != block);
        __asan_free(probe);
    }

    void* trigger = __asan_malloc(kInitialSize);
    Require(trigger != nullptr);
    {
        const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(afterDrain == nullptr || afterDrain->backingSerial != initialBacking);
    }
    __asan_free(trigger);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false) == nullptr);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestDirectArenaResetFailureRetry() {
#ifdef __linux__
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    constexpr std::size_t kDirectSize = 128 * 1024;
    void* direct = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, kDirectSize);
    Require(direct != nullptr);

    MallocManagedSize before{};
    before.size = static_cast<std::uint16_t>(sizeof(before));
    before.version = 1;
    Require(ApplicationHeapStatsFast_nid_no_patch(&before) == 0);

    rlimit savedLimit{};
    Require(getrlimit(RLIMIT_AS, &savedLimit) == 0);
    struct RlimitGuard {
        rlimit saved{};
        bool active = false;
        ~RlimitGuard() noexcept {
            if (active) setrlimit(RLIMIT_AS, &saved);
        }
    } limitGuard{savedLimit, false};
    rlimit tightLimit = savedLimit;
    tightLimit.rlim_cur = 1;
    Require(setrlimit(RLIMIT_AS, &tightLimit) == 0);
    limitGuard.active = true;

    __asan_free(direct);

    Require(setrlimit(RLIMIT_AS, &savedLimit) == 0);
    limitGuard.active = false;

    MallocManagedSize duringPending{};
    duringPending.size = static_cast<std::uint16_t>(sizeof(duringPending));
    duringPending.version = 1;
    Require(ApplicationHeapStatsFast_nid_no_patch(&duringPending) == 0);
    Require(duringPending.currentSystemSize == before.currentSystemSize);

    void* trigger = __asan_malloc(64);
    Require(trigger != nullptr);
    __asan_free(trigger);

    MallocManagedSize afterDrain{};
    afterDrain.size = static_cast<std::uint16_t>(sizeof(afterDrain));
    afterDrain.version = 1;
    Require(ApplicationHeapStatsFast_nid_no_patch(&afterDrain) == 0);
    Require(afterDrain.currentSystemSize < before.currentSystemSize);
    Require(before.currentSystemSize - afterDrain.currentSystemSize >= kDirectSize);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
#endif
}

void TestPlainLibcFreeRetiresAsanStateAndPoison() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    void* p = __asan_malloc(64);
    Require(p != nullptr);
    void* shrunk = __asan_realloc(p, 60);
    Require(shrunk == p);
    const auto base = reinterpret_cast<std::uintptr_t>(p);
    Require(__sanitizer_get_ownership(p) == 1);
    Require(__sanitizer_get_allocated_size(p) == 60);
    Require(__asan_address_is_poisoned(reinterpret_cast<const void*>(base + 60)) == 1);
    Require(__asan_address_is_poisoned(reinterpret_cast<const void*>(base + 63)) == 1);

    free_nid_postfix(p);

    Require(__sanitizer_get_ownership(p) == 0);
    Require(__sanitizer_get_allocated_size(p) == 0);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
    Require(__asan_region_is_poisoned(p, 64) == nullptr);

    void* reused = malloc_nid_postfix(64);
    Require(reused != nullptr);
    Require(__asan_memset(reused, 0x5A, 64) == reused);
    auto* bytes = static_cast<unsigned char*>(reused);
    Require(bytes[0] == 0x5A && bytes[60] == 0x5A && bytes[63] == 0x5A);
    free_nid_postfix(reused);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);

    void* p2 = __asan_malloc(64);
    Require(p2 != nullptr);
    void* p2Shrunk = __asan_realloc(p2, 60);
    Require(p2Shrunk == p2);
    void* moved = realloc_nid_postfix(p2, 4096);
    Require(moved != nullptr && moved != p2);
    Require(__sanitizer_get_ownership(p2) == 0);
    Require(__asan_region_is_poisoned(p2, 64) == nullptr);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
    free_nid_postfix(moved);
}

void TestCrossPageReadTrapCopyAndTruncatedWrite() {
#ifdef __linux__
    const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    {
        std::FILE* tmp = std::tmpfile();
        Require(tmp != nullptr);
        const int fd = fileno(tmp);
        Require(fd >= 0);
        Require(ftruncate(fd, static_cast<off_t>(page)) == 0);
        GuestArenaRegion mappedRegion(page * 2, page);
        void* mapped = mmap(mappedRegion.data(), page * 2, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
        Require(mapped == mappedRegion.data());
        auto* bytes = static_cast<unsigned char*>(mapped);
        bytes[page - 1] = 0xA5;
        bytes[page - 4] = 0x5A;
        GuestHeapBuffer srcBuf(16);
        std::memset(srcBuf.data(), 0x33, srcBuf.size());

        RequireGuestFault([&] { __asan_memset(bytes + page - 1, 0x77, 2); }, "__asan_memset");
        Require(bytes[page - 1] == 0xA5);

        RequireGuestFault([&] { __asan_memcpy(bytes + page - 1, srcBuf.data(), 2); }, "__asan_memcpy");
        Require(bytes[page - 1] == 0xA5);

        RequireGuestFault([&] { __asan_memmove(bytes + page - 1, srcBuf.data(), 2); }, "__asan_memmove");
        Require(bytes[page - 1] == 0xA5);

        RequireGuestFault([&] { __sanitizer_unaligned_store64(bytes + page - 4, 0x1122334455667788ULL); }, "__sanitizer_unaligned_store64");
        Require(bytes[page - 4] == 0x5A);
        Require(bytes[page - 1] == 0xA5);

        std::fclose(tmp);
    }

    if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
        GuestArenaRegion rawRegion(page * 2, page);
        void* raw = mmap(rawRegion.data(), page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        Require(raw == rawRegion.data());
        auto* srcBytes = static_cast<unsigned char*>(raw);
        srcBytes[page - 2] = 0x11;
        srcBytes[page - 1] = 0x22;
        srcBytes[page] = 0x33;
        srcBytes[page + 1] = 0x44;
        GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(raw, page * 2);

        static std::atomic<int> resolveCount{0};
        resolveCount.store(0, std::memory_order_relaxed);
        GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix([](std::uintptr_t begin, std::uintptr_t end) {
            resolveCount.fetch_add(1, std::memory_order_relaxed);
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, static_cast<std::size_t>(end - begin));
        });

        const auto rawAddr = reinterpret_cast<std::uintptr_t>(raw);
        Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(rawAddr, page * 2));
        GuestHeapBuffer dstBuf(4);
        Require(__asan_memcpy(dstBuf.data(), srcBytes + page - 2, 4) == dstBuf.data());
        Require(dstBuf[0] == 0x11 && dstBuf[1] == 0x22 && dstBuf[2] == 0x33 && dstBuf[3] == 0x44);
        Require(resolveCount.load(std::memory_order_relaxed) > 0);

        Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(rawAddr, page * 2));
        GuestHeapBuffer dstBuf2(4);
        Require(__asan_memmove(dstBuf2.data(), srcBytes + page - 2, 4) == dstBuf2.data());
        Require(dstBuf2[0] == 0x11 && dstBuf2[1] == 0x22 && dstBuf2[2] == 0x33 && dstBuf2[3] == 0x44);

        GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(rawAddr, page * 2);
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(raw, page * 2);
        GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(nullptr);
    }

    {
        GuestArenaRegion srcRegion(page * 2, page);
        void* srcMapped = mmap(srcRegion.data(), page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        Require(srcMapped == srcRegion.data());
        std::memset(srcMapped, 0x77, page);
        Require(mprotect(static_cast<unsigned char*>(srcMapped) + page, page, PROT_NONE) == 0);
        GuestHeapBuffer dstBuf(page + 64);
        std::memset(dstBuf.data(), 0xA5, dstBuf.size());
        RequireGuestFault([&] { __asan_memcpy(dstBuf.data(), srcMapped, page + 64); }, "__asan_memcpy");
        for (std::size_t i = 0; i < 64; ++i) Require(dstBuf[i] == 0xA5);
        RequireGuestFault([&] { __asan_memmove(dstBuf.data(), srcMapped, page + 64); }, "__asan_memmove");
        for (std::size_t i = 0; i < 64; ++i) Require(dstBuf[i] == 0xA5);
        Require(mprotect(static_cast<unsigned char*>(srcMapped) + page, page, PROT_READ | PROT_WRITE) == 0);
    }
#endif
}

void TestPlainLibcInPlaceResizeSyncsAsanState() {
    const std::size_t baseline = __sanitizer_get_current_allocated_bytes();
    void* ptr = __asan_malloc(140);
    Require(ptr != nullptr);
    Require(__sanitizer_get_allocated_size(ptr) == 140);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 140);

    void* shrunk = realloc_nid_postfix(ptr, 116);
    Require(shrunk == ptr);
    Require(__sanitizer_get_allocated_size(ptr) == 116);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 116);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 100) == 0);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 124) != 0);

    void* grown = realloc_nid_postfix(ptr, 136);
    Require(grown == ptr);
    Require(__sanitizer_get_allocated_size(ptr) == 136);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 136);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 124) == 0);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 138) != 0);

    void* realigned = reallocalign_nid_postfix(ptr, 124, 16);
    Require(realigned == ptr);
    Require(__sanitizer_get_allocated_size(ptr) == 124);
    Require(__sanitizer_get_current_allocated_bytes() == baseline + 124);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 130) != 0);

    free_nid_postfix(ptr);
    Require(__sanitizer_get_ownership(ptr) == 0);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
    Require(__asan_address_is_poisoned(static_cast<unsigned char*>(ptr) + 130) == 0);

    void* interior = __asan_malloc(140);
    Require(interior != nullptr);
    auto* interiorBytes = static_cast<unsigned char*>(interior);
    __asan_poison_memory_region(interiorBytes + 16, 8);
    Require(__asan_address_is_poisoned(interiorBytes + 16) != 0);

    void* sameSize = realloc_nid_postfix(interior, 140);
    Require(sameSize == interior);
    Require(__asan_address_is_poisoned(interiorBytes + 16) != 0);
    Require(__asan_address_is_poisoned(interiorBytes + 8) == 0);

    void* shrunkInterior = realloc_nid_postfix(interior, 116);
    Require(shrunkInterior == interior);
    Require(__asan_address_is_poisoned(interiorBytes + 16) != 0);
    Require(__asan_address_is_poisoned(interiorBytes + 124) != 0);

    void* grownInterior = realloc_nid_postfix(interior, 136);
    Require(grownInterior == interior);
    Require(__asan_address_is_poisoned(interiorBytes + 16) != 0);
    Require(__asan_address_is_poisoned(interiorBytes + 124) == 0);

    free_nid_postfix(interior);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);

#ifndef _WIN32
    void* splitTarget = __asan_malloc(140);
    Require(splitTarget != nullptr);
    auto* splitBytes = static_cast<unsigned char*>(splitTarget);
    Require(realloc_nid_postfix(splitTarget, 116) == splitTarget);
    __asan_poison_memory_region(splitBytes + 100, 40);
    Require(__asan_address_is_poisoned(splitBytes + 100) != 0);
    Require(__asan_address_is_poisoned(splitBytes + 136) != 0);

    bool sawPrepareFailure = false;
    for (int failAt = 1; failAt <= 6; ++failAt) {
        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* grownStep1 = realloc_nid_postfix(splitTarget, 124);
        gFailNewCountdown.store(0, std::memory_order_release);
        if (grownStep1 == nullptr) {
            sawPrepareFailure = true;
            Require(__sanitizer_get_allocated_size(splitTarget) == 116);
            Require(__asan_address_is_poisoned(splitBytes + 116) != 0);
            Require(__asan_address_is_poisoned(splitBytes + 136) != 0);
            continue;
        }
        Require(grownStep1 == splitTarget);
        Require(__sanitizer_get_allocated_size(splitTarget) == 124);
        Require(__asan_address_is_poisoned(splitBytes + 100) != 0);
        Require(__asan_address_is_poisoned(splitBytes + 116) == 0);
        Require(__asan_address_is_poisoned(splitBytes + 136) != 0);
        __asan_poison_memory_region(splitBytes + 100, 40);
        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* grownStep2 = realloc_nid_postfix(splitTarget, 132);
        gFailNewCountdown.store(0, std::memory_order_release);
        if (grownStep2 == nullptr) {
            sawPrepareFailure = true;
            Require(__sanitizer_get_allocated_size(splitTarget) == 124);
            Require(__asan_address_is_poisoned(splitBytes + 124) != 0);
            Require(__asan_address_is_poisoned(splitBytes + 136) != 0);
        } else {
            Require(grownStep2 == splitTarget);
            Require(__sanitizer_get_allocated_size(splitTarget) == 132);
            Require(__asan_address_is_poisoned(splitBytes + 100) != 0);
            Require(__asan_address_is_poisoned(splitBytes + 124) == 0);
            Require(__asan_address_is_poisoned(splitBytes + 136) != 0);
        }
        Require(realloc_nid_postfix(splitTarget, 116) == splitTarget);
        __asan_poison_memory_region(splitBytes + 100, 40);
    }
    Require(sawPrepareFailure);
    free_nid_postfix(splitTarget);
    Require(__sanitizer_get_current_allocated_bytes() == baseline);
#endif
}

void TestOuterPoisonPreservedOnRetirement() {
    void* a = __asan_malloc(64);
    void* b = __asan_malloc(64);
    Require(a != nullptr && b != nullptr);
    const auto aAddr = reinterpret_cast<std::uintptr_t>(a);
    const auto bAddr = reinterpret_cast<std::uintptr_t>(b);
    const auto lo = std::min(aAddr, bAddr) - 32;
    const auto hi = std::max(aAddr, bAddr) + 128;
    __asan_poison_memory_region(reinterpret_cast<void*>(lo), hi - lo);
    free_nid_postfix(a);
    free_nid_postfix(b);
    Require(__asan_address_is_poisoned(reinterpret_cast<void*>(lo)) != 0);
    Require(__asan_address_is_poisoned(reinterpret_cast<void*>(hi - 1)) != 0);
    __asan_unpoison_memory_region(reinterpret_cast<void*>(lo), hi - lo);
}

void TestHostMemoryRejection() {
    GuestHeapBuffer guestBuf(64);
    std::memset(guestBuf.data(), 0x22, guestBuf.size());

    auto verifyRejected = [&](unsigned char* hostPtr, void** hostSlot) {
        std::memset(hostPtr, 0x5A, 64);
        *hostSlot = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234));
        const std::size_t beforeAlloc = __sanitizer_get_current_allocated_bytes();

        RequireGuestFault([&] { __asan_memcpy(hostPtr, guestBuf.data(), 16); }, "__asan_memcpy");
        RequireGuestFault([&] { __asan_memcpy(guestBuf.data(), hostPtr, 16); }, "__asan_memcpy");
        RequireGuestFault([&] { __asan_memmove(hostPtr, guestBuf.data(), 16); }, "__asan_memmove");
        RequireGuestFault([&] { __asan_memmove(guestBuf.data(), hostPtr, 16); }, "__asan_memmove");
        RequireGuestFault([&] { __asan_memset(hostPtr, 0xEE, 16); }, "__asan_memset");
        RequireGuestFault([&] { (void)__sanitizer_unaligned_load16(hostPtr); }, "__sanitizer_unaligned_load16");
        RequireGuestFault([&] { (void)__sanitizer_unaligned_load32(hostPtr); }, "__sanitizer_unaligned_load32");
        RequireGuestFault([&] { (void)__sanitizer_unaligned_load64(hostPtr); }, "__sanitizer_unaligned_load64");
        RequireGuestFault([&] { __sanitizer_unaligned_store16(hostPtr, 0xBEEFu); }, "__sanitizer_unaligned_store16");
        RequireGuestFault([&] { __sanitizer_unaligned_store32(hostPtr, 0x12345678u); }, "__sanitizer_unaligned_store32");
        RequireGuestFault([&] { __sanitizer_unaligned_store64(hostPtr, 0x0123456789ABCDEFull); }, "__sanitizer_unaligned_store64");
        RequireGuestFault([&] { (void)__asan_posix_memalign(hostSlot, 64, 64); }, "__asan_posix_memalign");

        for (std::size_t i = 0; i < 64; ++i) {
            Require(hostPtr[i] == 0x5A);
            Require(guestBuf[i] == 0x22);
        }
        Require(*hostSlot == reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1234)));
        Require(__sanitizer_get_current_allocated_bytes() == beforeAlloc);
    };

    std::array<unsigned char, 64> stackBuf{};
    void* stackSlot = nullptr;
    verifyRejected(stackBuf.data(), &stackSlot);

    auto* heapBuf = static_cast<unsigned char*>(std::malloc(64));
    auto* heapSlot = static_cast<void**>(std::malloc(sizeof(void*)));
    Require(heapBuf != nullptr && heapSlot != nullptr);
    verifyRejected(heapBuf, heapSlot);
    std::free(heapSlot);
    std::free(heapBuf);
}

}

int main() {
#ifndef _WIN32
    setenv("APS5_PIN_WAIT_MS", "20", 1);
    setenv("APS5_HEAP_CACHE_MIB", "0", 1);
#else
    _putenv_s("APS5_PIN_WAIT_MS", "20");
    _putenv_s("APS5_HEAP_CACHE_MIB", "0");
#endif
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestAllocatorAndIntrospection();
    TestMemoryIntrinsics();
    TestUnalignedAccess();
    TestPoisonAndContainers();
    TestConcurrentMovedRealloc();
    TestErrnoPreservationAndUnimplemented();
    TestRepeatedInPlaceResizeTailPoison();
    TestPinnedLeaseRefusal();
    TestMetadataAllocationFailureSafety();
    TestPartialWriteAndStraddlingPosixMemalign();
    TestDirectInPlaceResizeOomPreservesRegistration();
    TestLargeMovedResizeCacheOomSafety();
    TestThrowingUnmapObserverConsistency();
    TestLargeCacheEvictionLeaseRetry();
    TestDirectArenaResetFailureRetry();
    TestPlainLibcFreeRetiresAsanStateAndPoison();
    TestCrossPageReadTrapCopyAndTruncatedWrite();
    TestPlainLibcInPlaceResizeSyncsAsanState();
    TestOuterPoisonPreservedOnRetirement();
    TestHostMemoryRejection();
    return 0;
}
