#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition) {
    if (!condition) std::abort();
}

template <typename TFunc>
void RequireThrows(TFunc&& fn) {
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error&) {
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
    Require(__asan_address_is_poisoned(shrunk) == 1);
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

    void* pm = nullptr;
    Require(__asan_posix_memalign(nullptr, 64, 64) == EINVAL);
    Require(__asan_posix_memalign(&pm, 3, 64) == EINVAL);
    Require(pm == nullptr);
    Require(__asan_posix_memalign(&pm, 128, 80) == 0);
    Require(pm != nullptr);
    Require((reinterpret_cast<std::uintptr_t>(pm) % 128) == 0);
    Require(__sanitizer_get_allocated_size(pm) == 80);
    __asan_free(pm);

    Require(__sanitizer_get_current_allocated_bytes() == baseline);
}

void TestMemoryIntrinsics() {
    std::array<unsigned char, 8192> src{};
    std::array<unsigned char, 8192> dst{};
    for (std::size_t i = 0; i < src.size(); ++i) {
        src[i] = static_cast<unsigned char>((i * 13 + 7) & 0xFF);
    }

    Require(__asan_memcpy(dst.data(), src.data(), 0) == dst.data());
    Require(__asan_memcpy(dst.data(), src.data(), src.size()) == dst.data());
    Require(std::memcmp(dst.data(), src.data(), src.size()) == 0);

    Require(__asan_memset(dst.data(), 0xA5, 0) == dst.data());
    Require(__asan_memset(dst.data(), 0xA5, dst.size()) == dst.data());
    for (unsigned char b : dst) Require(b == 0xA5);

    std::array<unsigned char, 64> overlap{};
    for (std::size_t i = 0; i < overlap.size(); ++i) overlap[i] = static_cast<unsigned char>(i);
    Require(__asan_memmove(overlap.data() + 8, overlap.data(), 32) == overlap.data() + 8);
    for (std::size_t i = 0; i < 32; ++i) Require(overlap[i + 8] == static_cast<unsigned char>(i));
    Require(__asan_memmove(overlap.data(), overlap.data() + 8, 32) == overlap.data());
    for (std::size_t i = 0; i < 32; ++i) Require(overlap[i] == static_cast<unsigned char>(i));
    Require(__asan_memmove(overlap.data(), overlap.data(), 32) == overlap.data());

    RequireThrows([&] { __asan_memcpy(nullptr, src.data(), 4); });
    RequireThrows([&] { __asan_memcpy(dst.data(), nullptr, 4); });
    RequireThrows([&] { __asan_memmove(nullptr, src.data(), 4); });
    RequireThrows([&] { __asan_memset(nullptr, 0, 4); });

    __asan_poison_memory_region(dst.data() + 10, 4);
    RequireThrows([&] { __asan_memcpy(dst.data(), src.data(), 32); });
    RequireThrows([&] { __asan_memmove(src.data(), dst.data(), 32); });
    RequireThrows([&] { __asan_memset(dst.data(), 0, 32); });
    __asan_unpoison_memory_region(dst.data() + 10, 4);
    Require(__asan_memset(dst.data(), 0x11, 32) == dst.data());
}

void TestUnalignedAccess() {
    std::array<unsigned char, 32> buffer{};
    __sanitizer_unaligned_store16(buffer.data() + 1, 0xBEEFu);
    Require(__sanitizer_unaligned_load16(buffer.data() + 1) == 0xBEEFu);

    __sanitizer_unaligned_store32(buffer.data() + 3, 0x12345678u);
    Require(__sanitizer_unaligned_load32(buffer.data() + 3) == 0x12345678u);

    __sanitizer_unaligned_store64(buffer.data() + 5, 0x0123456789ABCDEFull);
    Require(__sanitizer_unaligned_load64(buffer.data() + 5) == 0x0123456789ABCDEFull);

    RequireThrows([] { (void)__sanitizer_unaligned_load16(nullptr); });
    RequireThrows([] { (void)__sanitizer_unaligned_load32(nullptr); });
    RequireThrows([] { (void)__sanitizer_unaligned_load64(nullptr); });
    RequireThrows([] { __sanitizer_unaligned_store16(nullptr, 1); });
    RequireThrows([] { __sanitizer_unaligned_store32(nullptr, 1); });
    RequireThrows([] { __sanitizer_unaligned_store64(nullptr, 1); });

#ifndef _WIN32
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* guardPage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(guardPage != MAP_FAILED);
    RequireThrows([&] { (void)__sanitizer_unaligned_load16(guardPage); });
    RequireThrows([&] { __sanitizer_unaligned_store32(guardPage, 7); });
    RequireThrows([&] { (void)__asan_posix_memalign(static_cast<void**>(guardPage), 64, 64); });
    Require(munmap(guardPage, static_cast<std::size_t>(pageSize)) == 0);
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

    RequireThrows([&] { __sanitizer_annotate_contiguous_container(base + 10, base, base, base); });
    RequireThrows([&] { __sanitizer_annotate_contiguous_container(base, base + 10, base + 20, base + 5); });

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
    RequireThrows([&] {
        __sanitizer_annotate_double_ended_contiguous_container(base, base + 64, base + 32, base + 16, base + 16, base + 32);
    });
}

void TestErrnoPreservationAndUnimplemented() {
    errno = EAGAIN;
    std::array<unsigned char, 16> data{};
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

    RequireThrows([] { (void)__asan_init(); });
    RequireThrows([] { (void)__sanitizer_get_unmapped_bytes(); });
}

} // namespace

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestAllocatorAndIntrospection();
    TestMemoryIntrinsics();
    TestUnalignedAccess();
    TestPoisonAndContainers();
    TestErrnoPreservationAndUnimplemented();
    return 0;
}
