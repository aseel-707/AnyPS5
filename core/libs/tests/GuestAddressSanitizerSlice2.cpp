#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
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
void RequireGuestFault(const char* exportName, TFunc&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    const std::string expectedPrefix =
        std::string(exportName) + " called with an input the console module faults on";
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string_view message(error.what());
        Require(message.size() >= expectedPrefix.size() &&
                message.substr(0, expectedPrefix.size()) == expectedPrefix);
        threw = true;
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == before);
}

template <typename TFunc>
void RequireNotImplemented(const char* exportName, TFunc&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    const std::string expected = std::string(exportName) + " not implemented";
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        Require(std::string_view(error.what()) == expected);
        threw = true;
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == before + 1);
}

void TestInitAndVersionChecks() {
    errno = EINVAL;
    __asan_init();
    Require(errno == EINVAL);
    __asan_init_v5();
    Require(errno == EINVAL);
    __asan_version_mismatch_check_v6();
    Require(errno == EINVAL);
    __asan_version_mismatch_check_v7();
    Require(errno == EINVAL);
    __asan_version_mismatch_check_v8();
    Require(errno == EINVAL);
}

void TestShadowMapping() {
    std::size_t scale = 0;
    std::size_t offset = 0;
    errno = ENOENT;
    __asan_get_shadow_mapping(&scale, &offset);
    Require(errno == ENOENT);
    Require(scale == 3);
    Require(offset == 0x00007fff8000ULL);

    RequireGuestFault("__asan_get_shadow_mapping", [&]() { __asan_get_shadow_mapping(nullptr, &offset); });
    RequireGuestFault("__asan_get_shadow_mapping", [&]() { __asan_get_shadow_mapping(&scale, nullptr); });
    RequireGuestFault("__asan_get_shadow_mapping", []() { __asan_get_shadow_mapping(nullptr, nullptr); });

#ifndef _WIN32
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* readOnlyPage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnlyPage != MAP_FAILED);
    auto* roPtr = static_cast<std::size_t*>(readOnlyPage);
    std::size_t sentinelScale = 99;
    std::size_t sentinelOffset = 99;
    RequireGuestFault("__asan_get_shadow_mapping", [&]() { __asan_get_shadow_mapping(roPtr, &sentinelOffset); });
    Require(sentinelOffset == 99);
    RequireGuestFault("__asan_get_shadow_mapping", [&]() { __asan_get_shadow_mapping(&sentinelScale, roPtr); });
    Require(sentinelScale == 99);
    Require(munmap(readOnlyPage, static_cast<std::size_t>(pageSize)) == 0);
#endif
}

void TestLoadAndStoreValidAndInvalid() {
    alignas(32) std::array<unsigned char, 128> rwBuffer{};
    const auto base = reinterpret_cast<std::uintptr_t>(rwBuffer.data());

    errno = EAGAIN;
    __asan_load1(base);
    __asan_load2(base);
    __asan_load4(base);
    __asan_load8(base);
    __asan_load16(base);
    __asan_loadN(base, rwBuffer.size());
    __asan_loadN(0, 0);
    __asan_load1_noabort(base);
    __asan_load2_noabort(base);
    __asan_load4_noabort(base);
    __asan_load8_noabort(base);
    __asan_load16_noabort(base);
    __asan_loadN_noabort(base, rwBuffer.size());
    __asan_loadN_noabort(0, 0);
    Require(errno == EAGAIN);

    __asan_store1(base);
    __asan_store2(base);
    __asan_store4(base);
    __asan_store8(base);
    __asan_store16(base);
    __asan_storeN(base, rwBuffer.size());
    __asan_storeN(0, 0);
    __asan_store1_noabort(base);
    __asan_store2_noabort(base);
    __asan_store4_noabort(base);
    __asan_store8_noabort(base);
    __asan_store16_noabort(base);
    __asan_storeN_noabort(base, rwBuffer.size());
    __asan_storeN_noabort(0, 0);
    Require(errno == EAGAIN);

    RequireGuestFault("__asan_load1", []() { __asan_load1(0); });
    RequireGuestFault("__asan_load2", []() { __asan_load2(0); });
    RequireGuestFault("__asan_load4", []() { __asan_load4(0); });
    RequireGuestFault("__asan_load8", []() { __asan_load8(0); });
    RequireGuestFault("__asan_load16", []() { __asan_load16(0); });
    RequireGuestFault("__asan_loadN", []() { __asan_loadN(0, 4); });
    RequireGuestFault("__asan_loadN", []() { __asan_loadN(UINTPTR_MAX - 2, 8); });

    RequireGuestFault("__asan_store1", []() { __asan_store1(0); });
    RequireGuestFault("__asan_store2", []() { __asan_store2(0); });
    RequireGuestFault("__asan_store4", []() { __asan_store4(0); });
    RequireGuestFault("__asan_store8", []() { __asan_store8(0); });
    RequireGuestFault("__asan_store16", []() { __asan_store16(0); });
    RequireGuestFault("__asan_storeN", []() { __asan_storeN(0, 4); });
    RequireGuestFault("__asan_storeN", []() { __asan_storeN(UINTPTR_MAX - 2, 8); });

    errno = EBADF;
    __asan_load1_noabort(0);
    __asan_load2_noabort(0);
    __asan_load4_noabort(0);
    __asan_load8_noabort(0);
    __asan_load16_noabort(0);
    __asan_loadN_noabort(0, 4);
    __asan_loadN_noabort(UINTPTR_MAX - 2, 8);
    __asan_store1_noabort(0);
    __asan_store2_noabort(0);
    __asan_store4_noabort(0);
    __asan_store8_noabort(0);
    __asan_store16_noabort(0);
    __asan_storeN_noabort(0, 4);
    __asan_storeN_noabort(UINTPTR_MAX - 2, 8);
    Require(errno == EBADF);

#ifndef _WIN32
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* readOnlyPage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnlyPage != MAP_FAILED);
    const auto roAddr = reinterpret_cast<std::uintptr_t>(readOnlyPage);

    __asan_load1(roAddr);
    __asan_load2(roAddr);
    __asan_load4(roAddr);
    __asan_load8(roAddr);
    __asan_load16(roAddr);
    __asan_loadN(roAddr, 64);

    RequireGuestFault("__asan_store1", [&]() { __asan_store1(roAddr); });
    RequireGuestFault("__asan_store2", [&]() { __asan_store2(roAddr); });
    RequireGuestFault("__asan_store4", [&]() { __asan_store4(roAddr); });
    RequireGuestFault("__asan_store8", [&]() { __asan_store8(roAddr); });
    RequireGuestFault("__asan_store16", [&]() { __asan_store16(roAddr); });
    RequireGuestFault("__asan_storeN", [&]() { __asan_storeN(roAddr, 64); });

    __asan_store1_noabort(roAddr);
    __asan_store2_noabort(roAddr);
    __asan_store4_noabort(roAddr);
    __asan_store8_noabort(roAddr);
    __asan_store16_noabort(roAddr);
    __asan_storeN_noabort(roAddr, 64);

    Require(munmap(readOnlyPage, static_cast<std::size_t>(pageSize)) == 0);

    void* nonePage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(nonePage != MAP_FAILED);
    const auto noneAddr = reinterpret_cast<std::uintptr_t>(nonePage);

    RequireGuestFault("__asan_load1", [&]() { __asan_load1(noneAddr); });
    RequireGuestFault("__asan_load16", [&]() { __asan_load16(noneAddr); });
    RequireGuestFault("__asan_store1", [&]() { __asan_store1(noneAddr); });
    RequireGuestFault("__asan_store16", [&]() { __asan_store16(noneAddr); });
    __asan_load1_noabort(noneAddr);
    __asan_store1_noabort(noneAddr);

    Require(munmap(nonePage, static_cast<std::size_t>(pageSize)) == 0);
#endif
}

#ifndef _WIN32
std::atomic<unsigned> gReadTrapResolved{0};

void ResolveAsanReadTrap(std::uintptr_t begin, std::uintptr_t end) {
    std::memset(reinterpret_cast<void*>(begin), 0x5A, end - begin);
    gReadTrapResolved.fetch_add(1, std::memory_order_acq_rel);
}

void TestLoadWithArmedReadTrap() {
    if (!GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
        return;
    }
    Require(GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(&ResolveAsanReadTrap));

    const long hostPageSize = sysconf(_SC_PAGESIZE);
    Require(hostPageSize > 0);
    const auto kPage = static_cast<std::size_t>(hostPageSize);
    const std::size_t kRegionBytes = 4 * kPage;

    void* mapped = mmap(nullptr, kRegionBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapped != MAP_FAILED);
    auto* base = static_cast<std::uint8_t*>(mapped);
    std::memset(base, 0x22, kRegionBytes);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(base, kRegionBytes);
    Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(reinterpret_cast<std::uintptr_t>(base), kRegionBytes));

    const auto baseAddr = reinterpret_cast<std::uintptr_t>(base);
    const auto trappedAddr = baseAddr + kPage;
    const auto blockedAddr = baseAddr + 2 * kPage;

    __asan_load1(trappedAddr);
    __asan_load2(trappedAddr);
    __asan_load4(trappedAddr);
    __asan_load8(trappedAddr);
    __asan_load16(trappedAddr);
    __asan_loadN(trappedAddr, kPage);
    __asan_loadN(baseAddr, kRegionBytes);

    gReadTrapResolved.store(0, std::memory_order_release);
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trappedAddr, kPage));
    Require(!GuestReadable_nid_no_patch(reinterpret_cast<const void*>(trappedAddr), 1));

    errno = EXDEV;
    __asan_load1(trappedAddr);
    __asan_load2(trappedAddr);
    __asan_load4(trappedAddr);
    __asan_load8(trappedAddr);
    __asan_load16(trappedAddr);
    __asan_loadN(trappedAddr, kPage);
    __asan_loadN(trappedAddr - 8, 16);
    __asan_loadN(baseAddr, kRegionBytes);
    Require(errno == EXDEV);
    Require(gReadTrapResolved.load(std::memory_order_acquire) == 0);

    Require(mprotect(reinterpret_cast<void*>(blockedAddr), kPage, PROT_NONE) == 0);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(blockedAddr); });
    RequireGuestFault("__asan_loadN", [&]() { __asan_loadN(trappedAddr, kPage + 16); });
    Require(mprotect(reinterpret_cast<void*>(blockedAddr), kPage, PROT_READ | PROT_WRITE) == 0);

    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, kPage);
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(base, kRegionBytes);
    Require(munmap(mapped, kRegionBytes) == 0);
}
#endif

void TestAllocaPoisonAndUnpoison() {
    alignas(32) std::array<unsigned char, 256> frame{};
    const auto frameBase = reinterpret_cast<std::uintptr_t>(frame.data());
    const auto payloadAddr = frameBase + 32;
    const std::size_t payloadSize = 40;

    errno = EPERM;
    __asan_alloca_poison(payloadAddr, payloadSize);
    Require(errno == EPERM);

    RequireGuestFault("__asan_load1", [&]() { __asan_load1(frameBase); });
    RequireGuestFault("__asan_store1", [&]() { __asan_store1(frameBase + 31); });
    __asan_load1_noabort(frameBase);
    __asan_store1_noabort(frameBase + 31);

    __asan_load1(payloadAddr);
    __asan_load8(payloadAddr);
    __asan_store8(payloadAddr + 32);
    __asan_loadN(payloadAddr, payloadSize);
    __asan_storeN(payloadAddr, payloadSize);

    RequireGuestFault("__asan_load1", [&]() { __asan_load1(payloadAddr + payloadSize); });
    RequireGuestFault("__asan_store1", [&]() { __asan_store1(payloadAddr + payloadSize); });
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(frameBase + 127); });
    RequireGuestFault("__asan_loadN", [&]() { __asan_loadN(payloadAddr + 32, 16); });
    __asan_load1(frameBase + 128);

    __asan_allocas_unpoison(0, frameBase + 128);
    __asan_allocas_unpoison(frameBase + 128, frameBase);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(frameBase); });

    __asan_allocas_unpoison(frameBase, frameBase + 128);
    Require(errno == EPERM);

    __asan_load1(frameBase);
    __asan_store1(frameBase + 31);
    __asan_load1(payloadAddr + payloadSize);
    __asan_store1(frameBase + 127);
    __asan_loadN(frameBase, 128);

    RequireGuestFault("__asan_alloca_poison", []() { __asan_alloca_poison(0, 16); });
    RequireGuestFault("__asan_alloca_poison", []() { __asan_alloca_poison(16, 16); });
    RequireGuestFault("__asan_alloca_poison", []() { __asan_alloca_poison(UINTPTR_MAX - 16, 32); });
}

void VerifyShadowSetter(const char* exportName, void (APS5_VABI* setter)(std::uintptr_t, std::size_t), unsigned char expected) {
    std::vector<unsigned char> buffer(5000, static_cast<unsigned char>(expected ^ 0xAA));
    const auto addr = reinterpret_cast<std::uintptr_t>(buffer.data());

    errno = EIO;
    setter(addr, 0);
    Require(errno == EIO);
    Require(buffer[0] == static_cast<unsigned char>(expected ^ 0xAA));

    setter(addr, buffer.size());
    Require(errno == EIO);
    for (unsigned char byte : buffer) {
        Require(byte == expected);
    }

    RequireGuestFault(exportName, [&]() { setter(0, 16); });
    RequireGuestFault(exportName, [&]() { setter(UINTPTR_MAX - 4, 16); });
}

void TestSetShadowFunctions() {
    VerifyShadowSetter("__asan_set_shadow_00", &__asan_set_shadow_00, 0x00);
    VerifyShadowSetter("__asan_set_shadow_01", &__asan_set_shadow_01, 0x01);
    VerifyShadowSetter("__asan_set_shadow_02", &__asan_set_shadow_02, 0x02);
    VerifyShadowSetter("__asan_set_shadow_03", &__asan_set_shadow_03, 0x03);
    VerifyShadowSetter("__asan_set_shadow_04", &__asan_set_shadow_04, 0x04);
    VerifyShadowSetter("__asan_set_shadow_05", &__asan_set_shadow_05, 0x05);
    VerifyShadowSetter("__asan_set_shadow_06", &__asan_set_shadow_06, 0x06);
    VerifyShadowSetter("__asan_set_shadow_07", &__asan_set_shadow_07, 0x07);
    VerifyShadowSetter("__asan_set_shadow_f1", &__asan_set_shadow_f1, 0xf1);
    VerifyShadowSetter("__asan_set_shadow_f2", &__asan_set_shadow_f2, 0xf2);
    VerifyShadowSetter("__asan_set_shadow_f3", &__asan_set_shadow_f3, 0xf3);
    VerifyShadowSetter("__asan_set_shadow_f5", &__asan_set_shadow_f5, 0xf5);
    VerifyShadowSetter("__asan_set_shadow_f8", &__asan_set_shadow_f8, 0xf8);

#ifndef _WIN32
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* readOnlyPage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(readOnlyPage != MAP_FAILED);
    const auto roAddr = reinterpret_cast<std::uintptr_t>(readOnlyPage);
    RequireGuestFault("__asan_set_shadow_f1", [&]() { __asan_set_shadow_f1(roAddr, 16); });
    RequireGuestFault("__asan_set_shadow_00", [&]() { __asan_set_shadow_00(roAddr, 64); });
    Require(munmap(readOnlyPage, static_cast<std::size_t>(pageSize)) == 0);
#endif
}

void TestUnimplementedExportsStillThrow() {
    RequireNotImplemented("__asan_malloc", []() { (void)__asan_malloc(); });
    RequireNotImplemented("__asan_handle_no_return", []() { (void)__asan_handle_no_return(); });
    RequireNotImplemented("__asan_stack_malloc_0", []() { (void)__asan_stack_malloc_0(); });
    RequireNotImplemented("__ubsan_handle_add_overflow", []() { (void)__ubsan_handle_add_overflow(); });
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestInitAndVersionChecks();
    TestShadowMapping();
    TestLoadAndStoreValidAndInvalid();
#ifndef _WIN32
    TestLoadWithArmedReadTrap();
#endif
    TestAllocaPoisonAndUnpoison();
    TestSetShadowFunctions();
    TestUnimplementedExportsStillThrow();
    return 0;
}
