#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libSceAddressSanitizer/src/Readability.hpp"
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
#include <thread>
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
    __asan_loadN_noabort(1, std::size_t{1} << 48);
    RequireGuestFault("__asan_loadN", []() { __asan_loadN(1, std::size_t{1} << 48); });
    Require(mprotect(reinterpret_cast<void*>(blockedAddr), kPage, PROT_READ | PROT_WRITE) == 0);

    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, kPage);

    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trappedAddr, kPage));
    Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(blockedAddr, kPage));
    __asan_loadN(trappedAddr, 2 * kPage);
    std::atomic<bool> toggleStarted{false};
    std::atomic<bool> stopToggle{false};
    std::thread toggleThread([&]() {
        toggleStarted.store(true, std::memory_order_release);
        while (!stopToggle.load(std::memory_order_acquire)) {
            GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, kPage);
            GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trappedAddr, kPage);
        }
    });
    while (!toggleStarted.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    for (int i = 0; i < 200; ++i) {
        __asan_loadN(trappedAddr, 2 * kPage);
    }
    stopToggle.store(true, std::memory_order_release);
    toggleThread.join();
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, kPage);
    __asan_loadN(trappedAddr, 2 * kPage);
    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(blockedAddr, kPage);
    __asan_loadN(trappedAddr, 2 * kPage);
#ifdef __APPLE__
    Require(GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(reinterpret_cast<void*>(blockedAddr), kPage, PROT_NONE) == 0);
    if (GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(blockedAddr, kPage)) {
        RequireGuestFault("__asan_load1", [&]() { __asan_load1(blockedAddr); });
        __asan_load1_noabort(blockedAddr);
        GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(blockedAddr, kPage);
    }
    Require(GuestWriteWatch::GuestWriteWatchProtect_nid_postfix(reinterpret_cast<void*>(blockedAddr), kPage, PROT_READ | PROT_WRITE) == 0);
#endif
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

void VerifyFullPoisonSetter(
    const char* exportName,
    void (APS5_VABI* setter)(std::uintptr_t, std::size_t),
    std::size_t scale,
    std::size_t offset) {
    alignas(32) std::array<unsigned char, 128> appBuffer{};
    const auto appBase = reinterpret_cast<std::uintptr_t>(appBuffer.data());
    const std::uintptr_t shadowAddr = (appBase >> scale) + offset;

    errno = EIO;
    setter(shadowAddr, 0);
    Require(errno == EIO);
    __asan_loadN(appBase, appBuffer.size());
    __asan_storeN(appBase, appBuffer.size());

    setter(shadowAddr, 4);
    Require(errno == EIO);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(appBase); });
    RequireGuestFault("__asan_store1", [&]() { __asan_store1(appBase + 31); });
    RequireGuestFault("__asan_loadN", [&]() { __asan_loadN(appBase + 24, 16); });
    __asan_load1_noabort(appBase);
    __asan_store1_noabort(appBase + 31);
    __asan_load1(appBase + 32);
    __asan_store8(appBase + 32);

    __asan_set_shadow_00(shadowAddr, 4);
    Require(errno == EIO);
    __asan_loadN(appBase, appBuffer.size());
    __asan_storeN(appBase, appBuffer.size());

    RequireGuestFault(exportName, [&]() { setter(0, 16); });
    RequireGuestFault(exportName, [&]() { setter(offset - 1, 1); });
    RequireGuestFault(exportName, [&]() { setter(offset + (UINTPTR_MAX >> scale), 1); });
    RequireGuestFault(exportName, [&]() { setter(UINTPTR_MAX - 4, 16); });
}

void VerifyPartialPoisonSetter(
    const char* exportName,
    void (APS5_VABI* setter)(std::uintptr_t, std::size_t),
    std::size_t addressableBytes,
    std::size_t scale,
    std::size_t offset) {
    alignas(32) std::array<unsigned char, 64> appBuffer{};
    const auto appBase = reinterpret_cast<std::uintptr_t>(appBuffer.data());
    const std::uintptr_t shadowAddr = (appBase >> scale) + offset;

    errno = EIO;
    setter(shadowAddr, 2);
    Require(errno == EIO);
    for (std::size_t g = 0; g < 2; ++g) {
        const std::uintptr_t granule = appBase + (g << scale);
        __asan_loadN(granule, addressableBytes);
        __asan_storeN(granule, addressableBytes);
        RequireGuestFault("__asan_load1", [&]() { __asan_load1(granule + addressableBytes); });
        RequireGuestFault("__asan_store1", [&]() { __asan_store1(granule + 7); });
        RequireGuestFault("__asan_loadN", [&]() { __asan_loadN(granule, addressableBytes + 1); });
    }
    __asan_load8(appBase + 16);

    __asan_set_shadow_00(shadowAddr, 2);
    Require(errno == EIO);
    __asan_loadN(appBase, 32);
    __asan_storeN(appBase, 32);

    setter(shadowAddr, 1);
    setter(shadowAddr + 2, 1);
    setter(shadowAddr + 1, 1);
    for (std::size_t g = 0; g < 3; ++g) {
        const std::uintptr_t granule = appBase + (g << scale);
        __asan_loadN(granule, addressableBytes);
        RequireGuestFault("__asan_load1", [&]() { __asan_load1(granule + addressableBytes); });
    }
    __asan_set_shadow_00(shadowAddr, 3);
    __asan_loadN(appBase, 24);

    RequireGuestFault(exportName, [&]() { setter(0, 1); });
    RequireGuestFault(exportName, [&]() { setter(offset - 1, 1); });
    RequireGuestFault(exportName, [&]() { setter(offset + (UINTPTR_MAX >> scale), 1); });

    constexpr std::size_t kLargeGranules = 70000;
    std::vector<unsigned char> largeBuffer(kLargeGranules << scale, 0);
    const auto largeRaw = reinterpret_cast<std::uintptr_t>(largeBuffer.data());
    const std::uintptr_t largeAligned = (largeRaw + 7) & ~std::uintptr_t{7};
    const std::size_t alignedGranules = (largeBuffer.size() - static_cast<std::size_t>(largeAligned - largeRaw)) >> scale;
    const std::uintptr_t largeShadow = (largeAligned >> scale) + offset;
    setter(largeShadow, kLargeGranules);
    __asan_loadN(largeAligned, addressableBytes);
    __asan_storeN(largeAligned, addressableBytes);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(largeAligned + addressableBytes); });
    const std::uintptr_t lastGranule = largeAligned + ((alignedGranules - 1) << scale);
    __asan_loadN(lastGranule, addressableBytes);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(lastGranule + addressableBytes); });
    __asan_allocas_unpoison(largeAligned + 5, largeAligned + 12);
    __asan_loadN(largeAligned + 5, 7);
    if (addressableBytes < 5) {
        RequireGuestFault("__asan_load1", [&]() { __asan_load1(largeAligned + addressableBytes); });
    }
    if (addressableBytes <= 4) {
        RequireGuestFault("__asan_load1", [&]() { __asan_load1(largeAligned + 12); });
    }
    __asan_set_shadow_00(largeShadow, kLargeGranules);
    __asan_loadN(largeAligned, alignedGranules << scale);
}

void TestSetShadowFunctions() {
    std::size_t scale = 0;
    std::size_t offset = 0;
    __asan_get_shadow_mapping(&scale, &offset);

    VerifyPartialPoisonSetter("__asan_set_shadow_01", &__asan_set_shadow_01, 1, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_02", &__asan_set_shadow_02, 2, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_03", &__asan_set_shadow_03, 3, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_04", &__asan_set_shadow_04, 4, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_05", &__asan_set_shadow_05, 5, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_06", &__asan_set_shadow_06, 6, scale, offset);
    VerifyPartialPoisonSetter("__asan_set_shadow_07", &__asan_set_shadow_07, 7, scale, offset);

    VerifyFullPoisonSetter("__asan_set_shadow_f1", &__asan_set_shadow_f1, scale, offset);
    VerifyFullPoisonSetter("__asan_set_shadow_f2", &__asan_set_shadow_f2, scale, offset);
    VerifyFullPoisonSetter("__asan_set_shadow_f3", &__asan_set_shadow_f3, scale, offset);
    VerifyFullPoisonSetter("__asan_set_shadow_f5", &__asan_set_shadow_f5, scale, offset);
    VerifyFullPoisonSetter("__asan_set_shadow_f8", &__asan_set_shadow_f8, scale, offset);

    alignas(32) std::array<unsigned char, 128> frame{};
    const auto frameBase = reinterpret_cast<std::uintptr_t>(frame.data());
    __asan_alloca_poison(frameBase + 32, 32);
    RequireGuestFault("__asan_load1", [&]() { __asan_load1(frameBase); });
    __asan_set_shadow_00((frameBase >> scale) + offset, frame.size() >> scale);
    __asan_loadN(frameBase, frame.size());
    RequireGuestFault("__asan_set_shadow_00", [&]() { __asan_set_shadow_00(0, 1); });
    RequireGuestFault("__asan_set_shadow_00", [&]() { __asan_set_shadow_00(offset - 1, 1); });
}

void TestReadTrapProtEndAndGapTransitions() {
    constexpr std::uintptr_t kPage = 4096;
    constexpr std::uintptr_t kPage1 = 0x100000;
    constexpr std::uintptr_t kPage2 = kPage1 + kPage;
    constexpr int kReadBit = 1;

    {
        bool page1Trapped = true;
        bool page2Trapped = true;
        auto isReadable = [&](std::uintptr_t begin, std::size_t bytes) {
            const std::uintptr_t end = begin + bytes;
            if (page1Trapped && begin < kPage2 && end > kPage1) return false;
            if (page2Trapped && begin < kPage2 + kPage && end > kPage2) return false;
            return begin >= kPage1 && end <= kPage2 + kPage;
        };
        auto enumTraps = [&](std::uintptr_t, std::size_t, void (*trapped)(void*, std::uintptr_t, std::uintptr_t), void* context) {
            trapped(context, kPage1, kPage2 + kPage);
            page1Trapped = false;
        };
        auto queryProt = [&](std::uintptr_t cursor, std::uintptr_t limit, std::uintptr_t* runEnd) -> int {
            if (cursor < kPage2) {
                *runEnd = std::min(limit, kPage2);
                return page1Trapped ? kReadBit : -1;
            }
            *runEnd = std::min(limit, kPage2 + kPage);
            return page2Trapped ? kReadBit : -1;
        };
        Require(asan_detail::IsGuestRangeReadableWithOps(
            kPage1, 2 * kPage, true, kReadBit, isReadable, enumTraps, queryProt));
    }

    {
        bool page1Trapped = true;
        bool page2Trapped = false;
        auto isReadable = [&](std::uintptr_t begin, std::size_t bytes) {
            const std::uintptr_t end = begin + bytes;
            if (page1Trapped && begin < kPage2 && end > kPage1) return false;
            if (page2Trapped && begin < kPage2 + kPage && end > kPage2) return false;
            return begin >= kPage1 && end <= kPage2 + kPage;
        };
        auto enumTraps = [&](std::uintptr_t, std::size_t, void (*trapped)(void*, std::uintptr_t, std::uintptr_t), void* context) {
            trapped(context, kPage1, kPage2);
            page2Trapped = true;
        };
        auto queryProt = [&](std::uintptr_t cursor, std::uintptr_t limit, std::uintptr_t* runEnd) -> int {
            if (cursor < kPage2) {
                *runEnd = std::min(limit, kPage2);
                return page1Trapped ? kReadBit : -1;
            }
            *runEnd = std::min(limit, kPage2 + kPage);
            return page2Trapped ? kReadBit : -1;
        };
        Require(asan_detail::IsGuestRangeReadableWithOps(
            kPage1, 2 * kPage, true, kReadBit, isReadable, enumTraps, queryProt));
    }

    {
        bool page1Trapped = true;
        auto isReadable = [&](std::uintptr_t begin, std::size_t bytes) {
            const std::uintptr_t end = begin + bytes;
            if (page1Trapped && begin < kPage2 && end > kPage1) return false;
            return begin >= kPage1 && end <= kPage2;
        };
        auto enumTraps = [&](std::uintptr_t, std::size_t, void (*)(void*, std::uintptr_t, std::uintptr_t), void*) {
            page1Trapped = false;
        };
        auto queryProt = [&](std::uintptr_t, std::uintptr_t limit, std::uintptr_t* runEnd) -> int {
            *runEnd = limit;
            return -1;
        };
        Require(asan_detail::IsGuestRangeReadableWithOps(
            kPage1, kPage, true, kReadBit, isReadable, enumTraps, queryProt));
    }

    {
        auto isReadable = [&](std::uintptr_t, std::size_t) { return false; };
        auto enumTraps = [&](std::uintptr_t, std::size_t, void (*trapped)(void*, std::uintptr_t, std::uintptr_t), void* context) {
            trapped(context, kPage1, kPage2);
        };
        auto queryProt = [&](std::uintptr_t, std::uintptr_t limit, std::uintptr_t* runEnd) -> int {
            *runEnd = limit;
            return 0;
        };
        Require(!asan_detail::IsGuestRangeReadableWithOps(
            kPage1, kPage, true, kReadBit, isReadable, enumTraps, queryProt));
    }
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
    TestReadTrapProtEndAndGapTransitions();
    TestUnimplementedExportsStillThrow();
    return 0;
}
