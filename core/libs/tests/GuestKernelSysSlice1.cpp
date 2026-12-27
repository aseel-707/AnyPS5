#include "prx/libkernel_sys/include/Api.hpp"
#include "prx/libkernel_sys/include/AdditionalExports.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "ProcessParametersFixture.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestErrno.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#if !defined(_WIN32)
#include <csignal>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

alignas(16) std::array<std::byte, 0x40> g_processParams{};
constexpr std::size_t PageSize = 0x4000;
std::string g_selfExecutable;

struct DirectMemoryQueryInfo {
    std::int64_t start;
    std::int64_t end;
    int memoryType;
};

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "KERNEL SYS SLICE 1: %s\n", message);
        std::abort();
    }
}

#if !defined(_WIN32)
std::string ReadAllAndClose(int fd) {
    std::string output;
    char buffer[256];
    for (;;) {
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n > 0) {
            output.append(buffer, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    ::close(fd);
    return output;
}

int RunFailedResetDirectRemapChild() {
    try {
        constexpr int GuestProtReadWrite = 0x3;
        constexpr int GuestMapFixed = 0x10;
        const std::int64_t totalDmem = static_cast<std::int64_t>(sceKernelGetDirectMemorySize());
        std::int64_t physA = -1;
        std::int64_t physB0 = -1;
        std::int64_t physB1 = -1;
        Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize * 2, PageSize, 0, &physA) == 0,
                "child allocate physA failed");
        Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize, PageSize, 0, &physB0) == 0,
                "child allocate physB0 failed");
        Require(sceKernelAllocateDirectMemory2(physB0 + static_cast<std::int64_t>(PageSize), totalDmem, PageSize, PageSize, 0, &physB1) == 0 &&
                    physB1 == physB0 + static_cast<std::int64_t>(PageSize),
                "child allocate contiguous physB1 failed");
        void* remapTarget = nullptr;
        Require(sceKernelInternalMapDirectMemory(&remapTarget, PageSize * 2, GuestProtReadWrite, 0, physA, PageSize) == 0 &&
                    remapTarget != nullptr,
                "child initial direct map physA failed");
        std::memset(remapTarget, 0x11, PageSize * 2);
        if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
            const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
            Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(
                        reinterpret_cast<std::uintptr_t>(remapTarget), PageSize * 2, ignoreWritten, nullptr),
                    "child initial Collect failed");
        }
        DirectMemoryFailOnRunMapForTest([](std::size_t runIndex) -> bool {
            return runIndex == 1;
        });
        DirectMemoryFailResetForTest([]() -> bool {
            return true;
        });
        void* fixedTarget = remapTarget;
        (void)sceKernelInternalMapDirectMemory(&fixedTarget, PageSize * 2, GuestProtReadWrite, GuestMapFixed, physB0, 0);
        ::_exit(0);
    } catch (...) {
        ::_exit(2);
    }
}
#endif

void CheckMemoryExports() {
    constexpr int GuestProtReadWrite = 0x3;
    constexpr int GuestMapPrivateAnon = 0x1002;
    void* mapped = mmap2_nid_postfix(nullptr, PageSize, GuestProtReadWrite, GuestMapPrivateAnon, -1, 0);
    Require(mapped != reinterpret_cast<void*>(-1) && mapped != nullptr, "mmap2 failed");
    std::memset(mapped, 0x5a, PageSize);
    Require(static_cast<unsigned char*>(mapped)[0] == 0x5a, "mmap2 memory not writable");

    VirtualQueryInfo vqInfo{};
    Require(sceKernelVirtualQueryAll(mapped, 0, &vqInfo, sizeof(vqInfo)) == 0, "sceKernelVirtualQueryAll failed");
    Require(vqInfo.start <= reinterpret_cast<std::uintptr_t>(mapped) && vqInfo.end > reinterpret_cast<std::uintptr_t>(mapped),
            "sceKernelVirtualQueryAll range mismatch");
    Require(sceKernelVirtualQueryAll(mapped, 0, reinterpret_cast<VirtualQueryInfo*>(0x10), sizeof(vqInfo)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelVirtualQueryAll bad pointer did not return EFAULT");
    Require(munmap_nid_postfix(mapped, PageSize) == 0, "munmap after mmap2 failed");

    *__error_nid_postfix() = 0x32;
    Require(sceKernelMlockall(1) == SCE_KERNEL_ERROR_EPERM, "sceKernelMlockall did not return EPERM");
    Require(*__error_nid_postfix() == 0x32, "sceKernelMlockall clobbered errno");

    const std::size_t dmemSize = 64 * 1024;
    const std::int64_t totalDmem = static_cast<std::int64_t>(sceKernelGetDirectMemorySize());
    Require(totalDmem >= static_cast<std::int64_t>(dmemSize * 2), "insufficient direct memory");

    std::int64_t phys1 = -1;
    Require(sceKernelAllocateDirectMemory2(0, totalDmem, dmemSize, dmemSize, 0, &phys1) == 0, "sceKernelAllocateDirectMemory2 failed");
    Require(phys1 >= 0, "sceKernelAllocateDirectMemory2 returned negative offset");
    Require(sceKernelAllocateDirectMemory2(0, totalDmem, dmemSize, dmemSize, 0, reinterpret_cast<int64_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelAllocateDirectMemory2 bad pointer did not return EFAULT");

    std::int64_t phys2 = -1;
    Require(sceKernelAllocateDirectMemoryForMiniApp(0, totalDmem, dmemSize, dmemSize, 0, &phys2) == 0,
            "sceKernelAllocateDirectMemoryForMiniApp failed");
    Require(phys2 >= 0 && phys2 != phys1, "sceKernelAllocateDirectMemoryForMiniApp returned invalid offset");

    DirectMemoryQueryInfo qinfo{};
    Require(sceKernelDirectMemoryQueryForId(0, phys1, 0, &qinfo, sizeof(qinfo)) == 0, "sceKernelDirectMemoryQueryForId pid 0 failed");
    Require(qinfo.start == phys1 && qinfo.end == phys1 + static_cast<std::int64_t>(dmemSize), "DirectMemoryQueryForId range mismatch");
    Require(sceKernelDirectMemoryQueryForId(-1, phys1, 0, &qinfo, sizeof(qinfo)) == 0, "sceKernelDirectMemoryQueryForId pid -1 failed");
    Require(sceKernelDirectMemoryQueryForId(getpid_nid_postfix(), phys1, 0, &qinfo, sizeof(qinfo)) == 0,
            "sceKernelDirectMemoryQueryForId own pid failed");
    Require(sceKernelDirectMemoryQueryForId(getpid_nid_postfix() + 1000, phys1, 0, &qinfo, sizeof(qinfo)) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelDirectMemoryQueryForId invalid pid did not return ESRCH");
    Require(sceKernelDirectMemoryQueryForId(0, phys1, 0, reinterpret_cast<void*>(0x10), sizeof(qinfo)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelDirectMemoryQueryForId bad pointer did not return EFAULT");

    void* dmAddr1 = nullptr;
    Require(sceKernelInternalMapDirectMemory(&dmAddr1, dmemSize, GuestProtReadWrite, 0, phys1, dmemSize) == 0,
            "sceKernelInternalMapDirectMemory failed");
    Require(dmAddr1 != nullptr, "sceKernelInternalMapDirectMemory returned null");
    Require(sceKernelInternalMapDirectMemory(reinterpret_cast<void**>(0x10), dmemSize, GuestProtReadWrite, 0, phys1, dmemSize) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelInternalMapDirectMemory bad pointer did not return EFAULT");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(dmAddr1), dmemSize) == 0, "sceKernelMunmap dmAddr1 failed");

    void* dmAddr2 = nullptr;
    Require(sceKernelInternalMapNamedDirectMemory(&dmAddr2, dmemSize, GuestProtReadWrite, 0, phys2, dmemSize, "slice1_dmem") == 0,
            "sceKernelInternalMapNamedDirectMemory failed");
    Require(dmAddr2 != nullptr, "sceKernelInternalMapNamedDirectMemory returned null");
    Require(sceKernelInternalMapNamedDirectMemory(reinterpret_cast<void**>(0x10), dmemSize, GuestProtReadWrite, 0, phys2, dmemSize, "slice1_dmem_bad") == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelInternalMapNamedDirectMemory bad pointer did not return EFAULT");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(dmAddr2), dmemSize) == 0, "sceKernelMunmap dmAddr2 failed");

    void* dmAddr2NullName = nullptr;
    Require(sceKernelInternalMapNamedDirectMemory(&dmAddr2NullName, dmemSize, GuestProtReadWrite, 0, phys2, dmemSize, nullptr) == SCE_KERNEL_ERROR_EFAULT && dmAddr2NullName != nullptr,
            "sceKernelInternalMapNamedDirectMemory null name did not preserve post-map EFAULT");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(dmAddr2NullName), dmemSize) == 0, "sceKernelMunmap dmAddr2NullName failed");

    Require(sceKernelReleaseDirectMemory(phys1, dmemSize) == 0, "release phys1 failed");
    Require(sceKernelReleaseDirectMemory(phys2, dmemSize) == 0, "release phys2 failed");

    void* fmem1 = nullptr;
    Require(sceKernelMapFlexibleMemoryInternal(&fmem1, PageSize, GuestProtReadWrite, 0) == 0 && fmem1 != nullptr,
            "sceKernelMapFlexibleMemoryInternal failed");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem1), PageSize) == 0, "unmap fmem1 failed");

    void* fmem2 = nullptr;
    Require(sceKernelMapFlexibleMemoryInternal2(&fmem2, PageSize, GuestProtReadWrite, 0) == 0 && fmem2 != nullptr,
            "sceKernelMapFlexibleMemoryInternal2 failed");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem2), PageSize) == 0, "unmap fmem2 failed");

    void* fmem3 = nullptr;
    Require(sceKernelMapNamedFlexibleMemoryInternal2(&fmem3, PageSize, GuestProtReadWrite, 0, "slice1_fmem") == 0 && fmem3 != nullptr,
            "sceKernelMapNamedFlexibleMemoryInternal2 failed");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem3), PageSize) == 0, "unmap fmem3 failed");

    void* fmem4 = nullptr;
    Require(sceKernelMapNamedSystemFlexibleMemory2(&fmem4, PageSize, GuestProtReadWrite, 0, "slice1_sys_fmem") == 0 && fmem4 != nullptr,
            "sceKernelMapNamedSystemFlexibleMemory2 failed");
    Require(sceKernelMapNamedSystemFlexibleMemory2(reinterpret_cast<void**>(0x10), PageSize, GuestProtReadWrite, 0, "x") == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelMapNamedSystemFlexibleMemory2 bad pointer did not return EFAULT");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem4), PageSize) == 0, "unmap fmem4 failed");

    void* fmem4NullName = nullptr;
    Require(sceKernelMapNamedSystemFlexibleMemory2(&fmem4NullName, PageSize, GuestProtReadWrite, 0, nullptr) == SCE_KERNEL_ERROR_EFAULT && fmem4NullName != nullptr,
            "sceKernelMapNamedSystemFlexibleMemory2 null name did not preserve post-map EFAULT");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem4NullName), PageSize) == 0, "unmap fmem4NullName failed");

    void* fmem4LongName = nullptr;
    Require(sceKernelMapNamedSystemFlexibleMemory2(&fmem4LongName, PageSize, GuestProtReadWrite, 0, "01234567890123456789012345678901") == SCE_KERNEL_ERROR_ENAMETOOLONG && fmem4LongName != nullptr,
            "sceKernelMapNamedSystemFlexibleMemory2 overlong name did not preserve post-map ENAMETOOLONG");
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fmem4LongName), PageSize) == 0, "unmap fmem4LongName failed");

    std::uint64_t resident = 0;
    std::uint64_t mappedBytes = 0;
    Require(sceKernelGetResidentFmemCount2(getpid_nid_postfix(), &resident, &mappedBytes) == 0,
            "sceKernelGetResidentFmemCount2 failed");
    Require(sceKernelGetResidentFmemCount2(getpid_nid_postfix(), reinterpret_cast<uint64_t*>(0x10), &mappedBytes) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetResidentFmemCount2 bad pointer did not return EFAULT");

    {
        constexpr int GuestMapFixed = 0x10;
        constexpr int Iterations = 128;
        std::int64_t racePhys = -1;
        Require(sceKernelAllocateDirectMemory2(0, totalDmem, dmemSize, dmemSize, 0, &racePhys) == 0,
                "sceKernelAllocateDirectMemory2 for accounting race failed");

        std::size_t availBefore = 0;
        std::uint64_t residentBefore = 0;
        std::uint64_t mappedBefore = 0;
        Require(sceKernelAvailableFlexibleMemorySize(&availBefore) == 0, "sceKernelAvailableFlexibleMemorySize before race failed");
        Require(sceKernelGetResidentFmemCount2(0, &residentBefore, &mappedBefore) == 0,
                "sceKernelGetResidentFmemCount2 before race failed");

        void* target = nullptr;
        Require(sceKernelMapFlexibleMemoryInternal(&target, dmemSize, GuestProtReadWrite, 0) == 0 && target != nullptr,
                "initial flexible map for direct race failed");

        std::atomic<bool> startFlag{false};
        std::thread flexThread([&] {
            while (!startFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < Iterations; ++i) {
                void* fixed = target;
                Require(sceKernelMapFlexibleMemoryInternal(&fixed, dmemSize, GuestProtReadWrite, GuestMapFixed) == 0 && fixed == target,
                        "concurrent fixed flexible map failed");
            }
        });
        std::thread directThread([&] {
            while (!startFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < Iterations; ++i) {
                void* fixed = target;
                Require(sceKernelInternalMapNamedDirectMemory(&fixed, dmemSize, GuestProtReadWrite, GuestMapFixed, racePhys, dmemSize, "race_dmem") == 0 && fixed == target,
                        "concurrent fixed direct map failed");
            }
        });
        startFlag.store(true, std::memory_order_release);
        flexThread.join();
        directThread.join();

        VirtualQueryInfo finalInfo{};
        Require(sceKernelVirtualQueryAll(target, 0, &finalInfo, sizeof(finalInfo)) == 0,
                "sceKernelVirtualQueryAll after direct race failed");
        std::size_t availAfter = 0;
        std::uint64_t residentAfter = 0;
        std::uint64_t mappedAfter = 0;
        Require(sceKernelAvailableFlexibleMemorySize(&availAfter) == 0, "sceKernelAvailableFlexibleMemorySize after direct race failed");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfter, &mappedAfter) == 0,
                "sceKernelGetResidentFmemCount2 after direct race failed");
        if (finalInfo.is_direct != 0) {
            Require(availAfter == availBefore && mappedAfter == mappedBefore,
                    "direct replacement left inconsistent flexible accounting");
        } else {
            Require(availAfter == availBefore - dmemSize && mappedAfter == mappedBefore + dmemSize / PageSize,
                    "concurrent direct replacement dropped flexible accounting charge");
        }
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(target), dmemSize) == 0, "unmap after direct race failed");
        Require(sceKernelReleaseDirectMemory(racePhys, dmemSize) == 0, "release racePhys failed");

        constexpr int GuestProtRead = 0x1;
        void* sysTarget = nullptr;
        Require(sceKernelMapFlexibleMemoryInternal(&sysTarget, PageSize, GuestProtReadWrite, 0) == 0 && sysTarget != nullptr,
                "initial flexible map for system-flexible race failed");
        std::atomic<bool> startSysFlag{false};
        std::thread flexThread2([&] {
            while (!startSysFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < Iterations; ++i) {
                void* fixed = sysTarget;
                Require(sceKernelMapFlexibleMemoryInternal(&fixed, PageSize, GuestProtReadWrite, GuestMapFixed) == 0 && fixed == sysTarget,
                        "concurrent fixed flexible map 2 failed");
            }
        });
        std::thread sysFlexThread([&] {
            while (!startSysFlag.load(std::memory_order_acquire)) {}
            for (int i = 0; i < Iterations; ++i) {
                void* fixed = sysTarget;
                Require(sceKernelMapNamedSystemFlexibleMemory2(&fixed, PageSize, GuestProtRead, GuestMapFixed, "race_sys") == 0 && fixed == sysTarget,
                        "concurrent fixed system-flexible map failed");
            }
        });
        startSysFlag.store(true, std::memory_order_release);
        flexThread2.join();
        sysFlexThread.join();

        VirtualQueryInfo sysFinalInfo{};
        Require(sceKernelVirtualQueryAll(sysTarget, 0, &sysFinalInfo, sizeof(sysFinalInfo)) == 0,
                "sceKernelVirtualQueryAll after sys race failed");
        std::size_t availAfterSys = 0;
        std::uint64_t residentAfterSys = 0;
        std::uint64_t mappedAfterSys = 0;
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0, "sceKernelAvailableFlexibleMemorySize after sys race failed");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0,
                "sceKernelGetResidentFmemCount2 after sys race failed");
        if (sysFinalInfo.protection == GuestProtRead) {
            Require(availAfterSys == availBefore && mappedAfterSys == mappedBefore,
                    "system-flexible replacement left inconsistent flexible accounting");
        } else {
            Require(sysFinalInfo.protection == GuestProtReadWrite,
                    "unexpected final protection after system-flexible race");
            Require(availAfterSys == availBefore - PageSize && mappedAfterSys == mappedBefore + 1,
                    "concurrent system-flexible replacement dropped flexible accounting charge");
        }
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(sysTarget), PageSize) == 0, "unmap after sys race failed");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                "flexible accounting did not return to baseline after unmap");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                "resident fmem count did not return to baseline after unmap");

        std::int64_t failPhys = -1;
        Require(sceKernelAllocateDirectMemory2(0, totalDmem, dmemSize * 2, dmemSize, 0, &failPhys) == 0,
                "sceKernelAllocateDirectMemory2 for placement failure test failed");
        void* preserved = nullptr;
        Require(sceKernelMapFlexibleMemoryInternal(&preserved, dmemSize, GuestProtReadWrite, 0) == 0 && preserved != nullptr,
                "initial flexible map for placement failure test failed");
        std::memset(preserved, 0x5a, dmemSize);
        std::size_t availPreserved = 0;
        std::uint64_t residentPreserved = 0;
        std::uint64_t mappedPreserved = 0;
        Require(sceKernelAvailableFlexibleMemorySize(&availPreserved) == 0 && availPreserved == availBefore - dmemSize,
                "flexible availability before failed fixed replacement mismatch");
        Require(sceKernelGetResidentFmemCount2(0, &residentPreserved, &mappedPreserved) == 0 &&
                    mappedPreserved == mappedBefore + dmemSize / PageSize,
                "resident fmem count before failed fixed replacement mismatch");

        bool threwInvalidFlagDirect = false;
        try {
            void* fixed = preserved;
            sceKernelInternalMapNamedDirectMemory(&fixed, dmemSize * 2, GuestProtReadWrite, GuestMapFixed | 0x400, failPhys, dmemSize, "fail_flag_dmem");
        } catch (const std::invalid_argument&) {
            threwInvalidFlagDirect = true;
        }
        Require(threwInvalidFlagDirect, "direct fixed map with unsupported flag did not throw invalid_argument");
        Require(static_cast<unsigned char*>(preserved)[0] == 0x5a, "direct fixed map invalid flag destroyed overlapping flexible mapping");

        bool threwUnalignedSysFlex = false;
        try {
            void* fixed = static_cast<unsigned char*>(preserved) + 0x100;
            sceKernelMapNamedSystemFlexibleMemory2(&fixed, dmemSize * 2, GuestProtReadWrite, GuestMapFixed, "fail_align_sys");
        } catch (const std::invalid_argument&) {
            threwUnalignedSysFlex = true;
        }
        Require(threwUnalignedSysFlex, "system-flexible fixed map with unaligned address did not throw invalid_argument");
        Require(static_cast<unsigned char*>(preserved)[0] == 0x5a, "system-flexible fixed map unaligned address destroyed overlapping flexible mapping");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availPreserved,
                "failed pre-unmap validation changed flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedPreserved,
                "failed pre-unmap validation changed resident fmem count");

        static std::atomic<bool> failNextOverlap{false};
        const auto failOnce = []() -> bool { return failNextOverlap.exchange(false, std::memory_order_acq_rel); };
        DirectMemoryFailAfterOverlapUnmapForTest(failOnce);
        failNextOverlap.store(true, std::memory_order_release);
        bool threwPostUnmapDirect = false;
        try {
            void* fixed = preserved;
            sceKernelInternalMapNamedDirectMemory(&fixed, dmemSize * 2, GuestProtReadWrite, GuestMapFixed, failPhys, dmemSize, "fail_post_dmem");
        } catch (const std::system_error&) {
            threwPostUnmapDirect = true;
        }
        DirectMemoryFailAfterOverlapUnmapForTest(nullptr);
        Require(!failNextOverlap.load(std::memory_order_acquire), "injected direct placement failure hook did not fire");
        Require(threwPostUnmapDirect, "injected direct placement failure did not throw system_error");
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        Require(static_cast<unsigned char*>(preserved)[0] == 0x5a,
                "failed fixed direct replacement destroyed overlapping flexible mapping contents");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availPreserved,
                "failed fixed direct replacement altered flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedPreserved,
                "failed fixed direct replacement altered resident fmem count");
        {
            static std::atomic<bool> observerInvoked{false};
            static std::atomic<std::uintptr_t> observerAddr{0};
            observerInvoked.store(false, std::memory_order_release);
            observerAddr.store(reinterpret_cast<std::uintptr_t>(preserved), std::memory_order_release);
            const auto unmapObserver = [](std::uintptr_t addr, std::size_t bytes) {
                if (addr == observerAddr.load(std::memory_order_acquire)) {
                    (void)DirectMemoryAliased_nid_postfix(addr, bytes);
                    observerInvoked.store(true, std::memory_order_release);
                }
            };
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(unmapObserver);
            void* retryFixed = preserved;
            const int retryResult = sceKernelInternalMapNamedDirectMemory(&retryFixed, dmemSize * 2, GuestProtReadWrite, GuestMapFixed, failPhys, dmemSize, "retry_dmem");
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
            Require(retryResult == 0 && retryFixed == preserved,
                    "retry fixed direct replacement after rolled-back failure failed");
            Require(observerInvoked.load(std::memory_order_acquire),
                    "unmap observer was not invoked during partial-overlap direct replacement");
            Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                    "retry fixed direct replacement did not release replaced flexible accounting");
            Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                    "retry fixed direct replacement did not release replaced resident fmem count");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(preserved), dmemSize * 2) == 0,
                    "unmap after retry fixed direct replacement failed");
        }
#else
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                "post-unmap direct placement failure left removed flexible range charged");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                "post-unmap direct placement failure left removed flexible range in resident count");
#endif

        void* preservedSys = nullptr;
        Require(sceKernelMapFlexibleMemoryInternal(&preservedSys, PageSize, GuestProtReadWrite, 0) == 0 && preservedSys != nullptr,
                "initial flexible map for system-flexible failure test failed");
        std::memset(preservedSys, 0x6b, PageSize);
        DirectMemoryFailAfterOverlapUnmapForTest(failOnce);
        failNextOverlap.store(true, std::memory_order_release);
        bool threwPostUnmapSysFlex = false;
        try {
            void* fixed = preservedSys;
            sceKernelMapNamedSystemFlexibleMemory2(&fixed, PageSize * 2, GuestProtReadWrite, GuestMapFixed, "fail_post_sys");
        } catch (const std::system_error&) {
            threwPostUnmapSysFlex = true;
        }
        DirectMemoryFailAfterOverlapUnmapForTest(nullptr);
        Require(!failNextOverlap.load(std::memory_order_acquire), "injected system-flexible placement failure hook did not fire");
        Require(threwPostUnmapSysFlex, "injected system-flexible placement failure did not throw system_error");
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
        Require(static_cast<unsigned char*>(preservedSys)[0] == 0x6b,
                "failed fixed system-flexible replacement destroyed overlapping flexible mapping contents");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore - PageSize,
                "failed fixed system-flexible replacement altered flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore + 1,
                "failed fixed system-flexible replacement altered resident fmem count");
        {
            void* retrySys = preservedSys;
            Require(sceKernelMapNamedSystemFlexibleMemory2(&retrySys, PageSize * 2, GuestProtReadWrite, GuestMapFixed, "retry_sys") == 0 &&
                        retrySys == preservedSys,
                    "retry fixed system-flexible replacement after rolled-back failure failed");
            Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                    "retry fixed system-flexible replacement did not release replaced flexible accounting");
            Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                    "retry fixed system-flexible replacement did not release replaced resident fmem count");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(preservedSys), PageSize * 2) == 0,
                    "unmap after retry fixed system-flexible replacement failed");
        }
#else
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                "post-unmap system-flexible placement failure left removed flexible range charged");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                "post-unmap system-flexible placement failure left removed flexible range in resident count");
#endif

        void* splitBase = nullptr;
        Require(sceKernelMapFlexibleMemoryInternal(&splitBase, PageSize * 3, GuestProtReadWrite, 0) == 0 && splitBase != nullptr,
                "initial 3-page flexible map for split accounting test failed");
        auto* splitBytes = static_cast<unsigned char*>(splitBase);
        std::memset(splitBytes, 0x33, PageSize * 3);
        void* midFixed = splitBytes + PageSize;
        Require(sceKernelMapNamedSystemFlexibleMemory2(&midFixed, PageSize, GuestProtReadWrite, GuestMapFixed, "split_mid") == 0 &&
                    midFixed == splitBytes + PageSize,
                "interior fixed system-flexible split failed");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore - PageSize * 2,
                "interior fixed system-flexible split left wrong flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore + 2,
                "interior fixed system-flexible split left wrong resident fmem count");
        Require(splitBytes[0] == 0x33 && splitBytes[PageSize * 2] == 0x33,
                "interior split clobbered surviving flexible prefix or suffix");

        void* tailFixed = splitBytes + PageSize * 2;
        Require(sceKernelMapNamedSystemFlexibleMemory2(&tailFixed, PageSize * 2, GuestProtReadWrite, GuestMapFixed, "split_tail") == 0 &&
                    tailFixed == splitBytes + PageSize * 2,
                "trailing-gap fixed system-flexible replacement failed");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore - PageSize,
                "trailing-gap fixed system-flexible replacement left wrong flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore + 1,
                "trailing-gap fixed system-flexible replacement left wrong resident fmem count");
        Require(splitBytes[0] == 0x33, "trailing-gap replacement clobbered surviving prefix");
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(splitBase), PageSize * 4) == 0,
                "unmap after split accounting test failed");
        Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                "split accounting test did not restore flexible availability");
        Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                "split accounting test did not restore resident fmem count");
        Require(sceKernelReleaseDirectMemory(failPhys, dmemSize * 2) == 0, "release failPhys failed");
        {
            void* serialMapped = nullptr;
            MapReceipt receipt{};
            Require(DoMapAnon(&serialMapped, PageSize, GuestProtReadWrite, 0, PageSize, false, false, &receipt) == 0 && serialMapped != nullptr,
                    "DoMapAnon for serial rollback test failed");
            Require(!receipt.wasFixed && receipt.mappingSerial != 0, "DoMapAnon did not record non-fixed mapping serial");
            std::memset(serialMapped, 0x22, PageSize);
            void* replaced = serialMapped;
            Require(sceKernelMapNamedSystemFlexibleMemory2(&replaced, PageSize, GuestProtReadWrite, GuestMapFixed, "serial_replace") == 0 &&
                        replaced == serialMapped,
                    "fixed replacement over serial-tracked mapping failed");
            std::memset(replaced, 0x99, PageSize);
            Require(!DoMunmapIfSerial(serialMapped, PageSize, receipt.mappingSerial),
                    "DoMunmapIfSerial unmapped a concurrent replacement with a newer serial");
            Require(static_cast<unsigned char*>(replaced)[0] == 0x99,
                    "DoMunmapIfSerial clobbered concurrent replacement contents");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(replaced), PageSize) == 0,
                    "unmap after serial rollback test failed");
            void* partialBase = nullptr;
            MapReceipt partialReceipt{};
            Require(DoMapAnon(&partialBase, PageSize * 2, GuestProtReadWrite, 0, PageSize, false, false, &partialReceipt) == 0 &&
                        partialBase != nullptr && partialReceipt.mappingSerial != 0,
                    "DoMapAnon for partial serial rollback test failed");
            auto* partialBytes = static_cast<unsigned char*>(partialBase);
            std::memset(partialBytes, 0x55, PageSize * 2);
            void* partialReplaced = partialBase;
            Require(sceKernelMapFlexibleMemoryInternal(&partialReplaced, PageSize, GuestProtReadWrite, GuestMapFixed) == 0 &&
                        partialReplaced == partialBase,
                    "fixed replacement of first page for partial serial rollback test failed");
            std::memset(partialReplaced, 0xaa, PageSize);
            std::vector<std::pair<std::uintptr_t, std::size_t>> unmappedPieces;
            Require(DoMunmapIfSerial(partialBase, PageSize * 2, partialReceipt.mappingSerial, &unmappedPieces),
                    "DoMunmapIfSerial did not reclaim surviving page after partial replacement");
            Require(unmappedPieces.size() == 1 &&
                        unmappedPieces[0].first == reinterpret_cast<std::uintptr_t>(partialBytes + PageSize) &&
                        unmappedPieces[0].second == PageSize,
                    "DoMunmapIfSerial reported unexpected unmapped pieces after partial replacement");
            Require(partialBytes[0] == 0xaa,
                    "DoMunmapIfSerial clobbered concurrently replaced first page");
            Require(!DoMunmapIfSerial(partialBase, PageSize * 2, partialReceipt.mappingSerial),
                    "second DoMunmapIfSerial unexpectedly matched already-unmapped range");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(partialReplaced), PageSize) == 0,
                    "unmap of surviving replaced page failed");
            {
                void* mprotectSerialBase = nullptr;
                Require(sceKernelMapFlexibleMemoryInternal(&mprotectSerialBase, PageSize * 3, GuestProtReadWrite, 0) == 0 &&
                            mprotectSerialBase != nullptr,
                        "initial 3-page flexible map for mprotect serial-preservation test failed");
                auto* mprotectBytes = static_cast<unsigned char*>(mprotectSerialBase);
                std::memset(mprotectBytes, 0x11, PageSize);
                std::memset(mprotectBytes + PageSize, 0x22, PageSize);
                std::memset(mprotectBytes + PageSize * 2, 0x33, PageSize);
                const auto mp0 = reinterpret_cast<std::uintptr_t>(mprotectBytes);
                const auto mp1 = mp0 + PageSize;
                const auto mp2 = mp0 + PageSize * 2;
                const auto mp3 = mp0 + PageSize * 3;
                std::uint64_t originalSerial = 0;
                {
                    const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(mp0, false);
                    Require(initialRange != nullptr && initialRange->mappingSerial != 0,
                            "lookup for 3-page flexible mapping serial failed");
                    originalSerial = initialRange->mappingSerial;
                }
                Require(sceKernelMprotect(mprotectBytes, PageSize, GuestProtRead) == 0,
                        "mprotect on first page for serial-preservation test failed");
                Require(sceKernelMprotect(mprotectBytes + PageSize * 2, PageSize, GuestProtRead) == 0,
                        "mprotect on third page for serial-preservation test failed");
                {
                    const auto r0 = GuestAllocations::GuestAllocationsLookup_nid_postfix(mp0, false);
                    const auto r1 = GuestAllocations::GuestAllocationsLookup_nid_postfix(mp1, false);
                    const auto r2 = GuestAllocations::GuestAllocationsLookup_nid_postfix(mp2, false);
                    Require(r0 != nullptr && r0->mappingSerial == originalSerial &&
                                r1 != nullptr && r1->mappingSerial == originalSerial &&
                                r2 != nullptr && r2->mappingSerial == originalSerial,
                            "mprotect unexpectedly changed mappingSerial on protected slices");
                }
                std::vector<std::pair<std::uintptr_t, std::size_t>> mprotectReported;
                {
                    auto accountingGuard = FlexibleAccountingLock();
                    Require(DoMunmapIfSerial(mprotectSerialBase, PageSize * 3, originalSerial, &mprotectReported),
                            "DoMunmapIfSerial failed on mprotect-split pages");
                }
                Require(mprotectReported.size() == 3 &&
                            mprotectReported[0].first == mp0 && mprotectReported[0].second == PageSize &&
                            mprotectReported[1].first == mp1 && mprotectReported[1].second == PageSize &&
                            mprotectReported[2].first == mp2 && mprotectReported[2].second == PageSize,
                        "DoMunmapIfSerial did not unmap all mprotect-split pieces");
                Require(!GuestRangeMapped(mp0, mp3),
                        "multi-piece serial-unmap left mprotect-split pages registered");
                Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                        "multi-piece serial-unmap did not restore flexible availability");
                Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 &&
                            mappedAfterSys == mappedBefore,
                        "multi-piece serial-unmap did not restore resident fmem count");
            }
            {
                void* splitSerialBase = nullptr;
                Require(sceKernelMapFlexibleMemoryInternal(&splitSerialBase, PageSize * 3, GuestProtReadWrite, 0) == 0 &&
                            splitSerialBase != nullptr,
                        "initial 3-page flexible map for partial-range cleanup failure test failed");
                auto* splitBytes = static_cast<unsigned char*>(splitSerialBase);
                std::memset(splitBytes, 0x11, PageSize);
                std::memset(splitBytes + PageSize, 0x22, PageSize);
                std::memset(splitBytes + PageSize * 2, 0x33, PageSize);
                const auto p0 = reinterpret_cast<std::uintptr_t>(splitBytes);
                const auto p1 = p0 + PageSize;
                const auto p2 = p0 + PageSize * 2;
                const auto p3 = p0 + PageSize * 3;
                std::uint64_t originalSerial = 0;
                {
                    const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(p0, false);
                    Require(initialRange != nullptr && initialRange->mappingSerial != 0,
                            "lookup for 3-page flexible mapping serial failed");
                    originalSerial = initialRange->mappingSerial;
                }
                void* replaceFirst = splitBytes;
                Require(sceKernelMapFlexibleMemoryInternal(&replaceFirst, PageSize, GuestProtReadWrite, GuestMapFixed) == 0 &&
                            replaceFirst == splitBytes,
                        "fixed replacement on first page for partial-range cleanup failure test failed");
                std::memset(splitBytes, 0x11, PageSize);
                void* replaceThird = splitBytes + PageSize * 2;
                Require(sceKernelMapFlexibleMemoryInternal(&replaceThird, PageSize, GuestProtReadWrite, GuestMapFixed) == 0 &&
                            replaceThird == splitBytes + PageSize * 2,
                        "fixed replacement on third page for partial-range cleanup failure test failed");
                std::memset(splitBytes + PageSize * 2, 0x33, PageSize);
                std::vector<std::pair<std::uintptr_t, std::size_t>> reportedPieces;
                {
                    auto accountingGuard = FlexibleAccountingLock();
                    Require(DoMunmapIfSerial(splitSerialBase, PageSize * 3, originalSerial, &reportedPieces),
                            "DoMunmapIfSerial failed on interior fragment");
                }
                Require(reportedPieces.size() == 1 && reportedPieces[0].first == p1 && reportedPieces[0].second == PageSize,
                        "serial-unmap did not report unmapped interior fragment");
                Require(GuestRangeMapped(p0, p1) && !GuestRangeMapped(p1, p2) && GuestRangeMapped(p2, p3),
                        "serial-unmap left inconsistent registry state");
                Require(splitBytes[0] == 0x11 && splitBytes[PageSize * 2] == 0x33,
                        "serial-unmap clobbered surviving pages");
                if (GuestArena::GuestArenaAvailable_nid_postfix()) {
                    std::uintptr_t usedStart = 0;
                    std::uintptr_t usedEnd = 0;
                    Require(GuestArena::GuestArenaNextUsed_nid_no_patch(p0, &usedStart, &usedEnd) &&
                                usedStart <= p0 && usedEnd == p1,
                            "serial-unmap did not split arena prefix");
                    Require(!GuestArena::GuestArenaNextUsed_nid_no_patch(p1, &usedStart, &usedEnd) || usedStart >= p2,
                            "serial-unmap left unmapped interior fragment marked used in arena");
                    Require(GuestArena::GuestArenaNextUsed_nid_no_patch(p2, &usedStart, &usedEnd) &&
                                usedStart == p2 && usedEnd >= p3,
                            "serial-unmap dropped arena suffix");
                }
                Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 &&
                            availAfterSys == availBefore - PageSize * 2,
                        "serial-unmap left unmapped fragment charged in flexible availability");
                Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 &&
                            mappedAfterSys == mappedBefore + 2,
                        "serial-unmap left unmapped fragment in resident fmem count");
                Require(sceKernelMunmap(p0, PageSize) == 0, "unmap surviving prefix page failed");
                Require(sceKernelMunmap(p2, PageSize) == 0, "unmap surviving suffix page failed");
                Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                        "partial-range cleanup failure test did not restore flexible availability");
                Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 &&
                            mappedAfterSys == mappedBefore,
                        "partial-range cleanup failure test did not restore resident fmem count");
            }
            {
                void* leaseTarget = nullptr;
                Require(sceKernelMapFlexibleMemoryInternal(&leaseTarget, PageSize * 2, GuestProtReadWrite, 0) == 0 &&
                            leaseTarget != nullptr,
                        "initial 2-page flexible map for re-leased serial-unmap test failed");
                auto* leaseBytes = static_cast<unsigned char*>(leaseTarget);
                std::memset(leaseBytes, 0x41, PageSize);
                std::memset(leaseBytes + PageSize, 0x42, PageSize);
                const auto lp0 = reinterpret_cast<std::uintptr_t>(leaseBytes);
                const auto lp1 = lp0 + PageSize;
                const auto lp2 = lp0 + PageSize * 2;
                std::uint64_t leaseSerial = 0;
                {
                    const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(lp0, false);
                    Require(initialRange != nullptr && initialRange->mappingSerial != 0,
                            "lookup for re-leased serial-unmap test failed");
                    leaseSerial = initialRange->mappingSerial;
                }
                Require(sceKernelMprotect(leaseBytes, PageSize, GuestProtRead) == 0,
                        "mprotect split for re-leased serial-unmap test failed");
                static std::uintptr_t s_piece0Addr = 0;
                static std::uintptr_t s_piece1Addr = 0;
                static std::uint64_t s_pieceSerial = 0;
                static std::weak_ptr<const GuestAllocations::Range> s_weakPiece0;
                static GuestAllocations::Lease s_leasePiece0;
                static GuestAllocations::Lease s_leasePiece1;
                static std::atomic<bool> s_waitedPiece1{false};
                static std::atomic<bool> s_waitedPiece0{false};
                static std::atomic<bool> s_piece0StillMapped{false};
                s_piece0Addr = lp0;
                s_piece1Addr = lp1;
                s_pieceSerial = leaseSerial;
                s_waitedPiece1.store(false, std::memory_order_release);
                s_waitedPiece0.store(false, std::memory_order_release);
                s_piece0StillMapped.store(false, std::memory_order_release);
                {
                    const auto range0 = GuestAllocations::GuestAllocationsLookup_nid_postfix(lp0, false);
                    const auto range1 = GuestAllocations::GuestAllocationsLookup_nid_postfix(lp1, false);
                    Require(range0 != nullptr && range1 != nullptr,
                            "lookup of split pieces for re-leased serial-unmap test failed");
                    s_weakPiece0 = range0;
                    GuestAllocations::Mapped map1;
                    map1.push_back(range1);
                    s_leasePiece1 = GuestAllocations::GuestAllocationsAcquireMapped_nid_no_patch(map1);
                }
                GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix([](std::uintptr_t addr, std::size_t) -> bool {
                    if (addr == s_piece1Addr && !s_waitedPiece1.exchange(true, std::memory_order_acq_rel)) {
                        GuestAllocations::Mapped map0;
                        map0.push_back(s_weakPiece0);
                        s_leasePiece0 = GuestAllocations::GuestAllocationsAcquireMapped_nid_no_patch(map0);
                        s_leasePiece1.clear();
                        return true;
                    }
                    if (addr == s_piece0Addr && !s_waitedPiece0.exchange(true, std::memory_order_acq_rel)) {
                        const auto live0 = GuestAllocations::GuestAllocationsLookup_nid_postfix(s_piece0Addr, false);
                        s_piece0StillMapped.store(live0 != nullptr && live0->mappingSerial == s_pieceSerial, std::memory_order_release);
                        s_leasePiece0.clear();
                        return true;
                    }
                    s_leasePiece0.clear();
                    s_leasePiece1.clear();
                    return true;
                });
                std::vector<std::pair<std::uintptr_t, std::size_t>> leaseReported;
                bool leaseUnmapped = false;
                {
                    auto accountingGuard = FlexibleAccountingLock();
                    leaseUnmapped = DoMunmapIfSerial(leaseTarget, PageSize * 2, leaseSerial, &leaseReported);
                }
                GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
                s_leasePiece0.clear();
                s_leasePiece1.clear();
                s_weakPiece0.reset();
                Require(leaseUnmapped, "DoMunmapIfSerial failed in re-leased piece test");
                Require(s_waitedPiece1.load(std::memory_order_acquire),
                        "PrepareUnmapIfSerial did not wait for initially pinned piece 1");
                Require(s_waitedPiece0.load(std::memory_order_acquire),
                        "PrepareUnmapIfSerial did not re-check and wait for piece 0 re-leased during piece 1 wait");
                Require(s_piece0StillMapped.load(std::memory_order_acquire),
                        "piece 0 was unmapped before its re-acquired lease was released");
                Require(leaseReported.size() == 2 &&
                            leaseReported[0].first == lp0 && leaseReported[0].second == PageSize &&
                            leaseReported[1].first == lp1 && leaseReported[1].second == PageSize,
                        "DoMunmapIfSerial reported unexpected pieces after re-leased piece wait");
                Require(!GuestRangeMapped(lp0, lp2),
                        "re-leased serial-unmap test left pages registered");
                Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                        "re-leased serial-unmap test did not restore flexible availability");
                Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 &&
                            mappedAfterSys == mappedBefore,
                        "re-leased serial-unmap test did not restore resident fmem count");
            }
            {
#ifdef _WIN32
                void* outsideBase = VirtualAlloc(nullptr, PageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
                Require(outsideBase != nullptr, "VirtualAlloc for outside-arena sibling release test failed");
#else
                void* outsideRaw = ::mmap(nullptr, PageSize * 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                Require(outsideRaw != MAP_FAILED && outsideRaw != nullptr,
                        "mmap for outside-arena sibling release test failed");
                const auto rawAddr = reinterpret_cast<std::uintptr_t>(outsideRaw);
                const auto alignedAddr = (rawAddr + PageSize - 1) & ~(PageSize - 1);
                if (alignedAddr > rawAddr) {
                    Require(::munmap(outsideRaw, alignedAddr - rawAddr) == 0,
                            "unmap prefix for outside-arena sibling release test failed");
                }
                const auto rawEnd = rawAddr + PageSize * 3;
                const auto alignedEnd = alignedAddr + PageSize * 2;
                if (rawEnd > alignedEnd) {
                    Require(::munmap(reinterpret_cast<void*>(alignedEnd), rawEnd - alignedEnd) == 0,
                            "unmap suffix for outside-arena sibling release test failed");
                }
                void* outsideBase = reinterpret_cast<void*>(alignedAddr);
                Require(!GuestArena::GuestArenaContains_nid_postfix(outsideBase, PageSize * 2),
                        "mmap for outside-arena sibling release test unexpectedly landed inside GuestArena");
#endif
                auto* outsideBytes = static_cast<unsigned char*>(outsideBase);
                std::memset(outsideBytes, 0x61, PageSize);
                std::memset(outsideBytes + PageSize, 0x62, PageSize);
                const auto op0 = reinterpret_cast<std::uintptr_t>(outsideBytes);
                const auto op1 = op0 + PageSize;
                const auto op2 = op0 + PageSize * 2;
                {
                    GuestAllocations::Mutation mutation;
                    mutation.Add(outsideBase, PageSize * 2, true, true, false);
                }
                std::uint64_t outsideSerial = 0;
                {
                    const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(op0, false);
                    Require(initialRange != nullptr && initialRange->mappingSerial != 0,
                            "lookup for outside-arena sibling release test failed");
                    outsideSerial = initialRange->mappingSerial;
                }
                Require(sceKernelMprotect(outsideBytes, PageSize, GuestProtRead) == 0,
                        "mprotect split for outside-arena sibling release test failed");
#if !defined(_WIN32)
                int serialErrPipe[2]{-1, -1};
                Require(::pipe(serialErrPipe) == 0, "pipe for serial-unmap cleanup-abort test failed");
                std::fflush(stdout);
                std::fflush(stderr);
                const pid_t serialAbortPid = ::fork();
                Require(serialAbortPid >= 0, "fork for serial-unmap cleanup-abort test failed");
                if (serialAbortPid == 0) {
                    ::close(serialErrPipe[0]);
                    (void)::dup2(serialErrPipe[1], STDERR_FILENO);
                    ::close(serialErrPipe[1]);
                    DirectMemoryFailBeforeSerialUnmapForTest([]() -> bool { return true; });
                    std::vector<std::pair<std::uintptr_t, std::size_t>> childReported;
                    (void)DoMunmapIfSerial(outsideBase, PageSize * 2, outsideSerial, &childReported);
                    ::_exit(0);
                }
                ::close(serialErrPipe[1]);
                const std::string serialAbortErr = ReadAllAndClose(serialErrPipe[0]);
                int serialAbortStatus = 0;
                Require(::waitpid(serialAbortPid, &serialAbortStatus, 0) == serialAbortPid,
                        "waitpid for serial-unmap cleanup-abort test failed");
                Require(WIFSIGNALED(serialAbortStatus) && WTERMSIG(serialAbortStatus) == SIGABRT,
                        "native serial-unmap failure did not abort the process");
                Require(serialAbortErr.find("DoMunmapIfSerial native reset/unmap") != std::string::npos &&
                            serialAbortErr.find("injected native serial unmap failure") != std::string::npos,
                        "native serial-unmap abort did not emit expected cleanup-failure diagnostic");
#endif
                static std::atomic<int> s_outsideReleaseCount{0};
                static std::atomic<void*> s_lastReleasedOutsideAlloc{nullptr};
                s_outsideReleaseCount.store(0, std::memory_order_release);
                s_lastReleasedOutsideAlloc.store(nullptr, std::memory_order_release);
                DirectMemoryObserveSerialReleaseForTest([](void* allocation) {
                    s_lastReleasedOutsideAlloc.store(allocation, std::memory_order_release);
                    s_outsideReleaseCount.fetch_add(1, std::memory_order_acq_rel);
                });
                std::vector<std::pair<std::uintptr_t, std::size_t>> outsideReported;
                Require(DoMunmapIfSerial(outsideBase, PageSize * 2, outsideSerial, &outsideReported),
                        "DoMunmapIfSerial for outside-arena split range failed");
                DirectMemoryObserveSerialReleaseForTest(nullptr);
                Require(outsideReported.size() == 2 &&
                            outsideReported[0].first == op0 && outsideReported[0].second == PageSize &&
                            outsideReported[1].first == op1 && outsideReported[1].second == PageSize,
                        "outside-arena DoMunmapIfSerial did not report both split pieces");
                Require(!GuestRangeMapped(op0, op2),
                        "outside-arena DoMunmapIfSerial left pages registered");
                Require(s_outsideReleaseCount.load(std::memory_order_acquire) == 1 &&
                            s_lastReleasedOutsideAlloc.load(std::memory_order_acquire) == outsideBase,
                        "outside-arena allocation was not released once after all sibling pieces unmapped");
#ifdef _WIN32
                MEMORY_BASIC_INFORMATION mbiAfter{};
                Require(VirtualQuery(outsideBase, &mbiAfter, sizeof(mbiAfter)) == sizeof(mbiAfter) &&
                            mbiAfter.State == MEM_FREE,
                        "Windows outside-arena allocation was not MEM_FREE after all sibling pieces unmapped");
#endif
            }
#if defined(__linux__)
            {
                void* gpuFlexBase = nullptr;
                Require(sceKernelMapFlexibleMemoryInternal(&gpuFlexBase, PageSize, GuestProtReadWrite | 0x30, 0) == 0 &&
                            gpuFlexBase != nullptr,
                        "GPU-visible flexible map for failed direct-remap preparation test failed");
                auto* gpuFlexBytes = static_cast<unsigned char*>(gpuFlexBase);
                std::memset(gpuFlexBytes, 0x7e, PageSize);
                void* fixedDirect = gpuFlexBase;
                const int failedDirect = sceKernelMapDirectMemory(&fixedDirect, PageSize, GuestProtReadWrite, GuestMapFixed, 0, 0);
                Require(failedDirect != 0,
                        "direct remap over flexible page with unallocated physical offset unexpectedly succeeded");
                Require(gpuFlexBytes[0] == 0x7e && gpuFlexBytes[PageSize - 1] == 0x7e,
                        "failed direct-remap preparation punched or clobbered existing Linux flexible backing");
                Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpuFlexBase), PageSize) == 0,
                        "unmap after failed direct-remap preparation test failed");
            }
#endif
        }
#if defined(__linux__) || defined(__APPLE__)
        {
            void* trappedTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&trappedTarget, PageSize, GuestProtReadWrite, 0) == 0 && trappedTarget != nullptr,
                    "initial flexible map for read-trap replacement test failed");
            std::memset(trappedTarget, 0x5c, PageSize);
            static std::atomic<int> readTrapResolved{0};
            readTrapResolved.store(0, std::memory_order_release);
            const auto resolveTrap = [](std::uintptr_t begin, std::uintptr_t end) {
                readTrapResolved.fetch_add(1, std::memory_order_acq_rel);
                GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin, end - begin);
            };
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix() &&
                GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(resolveTrap)) {
                Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(reinterpret_cast<std::uintptr_t>(trappedTarget), PageSize),
                        "failed to arm read trap on flexible mapping before fixed replacement");
                void* fixedRo = trappedTarget;
                Require(sceKernelMapNamedSystemFlexibleMemory2(&fixedRo, PageSize, GuestProtRead, GuestMapFixed, "read_trap_ro") == 0 &&
                            fixedRo == trappedTarget,
                        "fixed read-only replacement over read-trapped mapping failed");
                Require(static_cast<unsigned char*>(fixedRo)[0] == 0,
                        "fixed read-only replacement over read-trapped mapping did not zero page");
                Require(readTrapResolved.load(std::memory_order_acquire) == 0,
                        "fixed read-only replacement over read-trapped mapping triggered stale read trap");
                Require(!GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(reinterpret_cast<std::uintptr_t>(fixedRo), PageSize),
                        "fixed read-only replacement over read-trapped mapping stayed writable in write-watch state");
#ifdef __APPLE__
                mach_vm_address_t regionAddr = reinterpret_cast<std::uintptr_t>(fixedRo);
                mach_vm_size_t regionSize = 0;
                vm_region_basic_info_data_64_t regionInfo{};
                mach_msg_type_number_t regionCount = VM_REGION_BASIC_INFO_COUNT_64;
                mach_port_t regionObject = MACH_PORT_NULL;
                Require(mach_vm_region(mach_task_self(), &regionAddr, &regionSize, VM_REGION_BASIC_INFO_64,
                                       reinterpret_cast<vm_region_info_t>(&regionInfo), &regionCount, &regionObject) == KERN_SUCCESS &&
                            regionAddr <= reinterpret_cast<std::uintptr_t>(fixedRo) &&
                            regionAddr + regionSize >= reinterpret_cast<std::uintptr_t>(fixedRo) + PageSize &&
                            (regionInfo.protection & (VM_PROT_READ | VM_PROT_WRITE)) == VM_PROT_READ,
                        "fixed read-only replacement over read-trapped mapping did not preserve PROT_READ on macOS");
#elif defined(__linux__)
                const auto targetAddr = reinterpret_cast<std::uintptr_t>(fixedRo);
                std::ifstream maps("/proc/self/maps");
                std::string line;
                bool foundReadOnly = false;
                while (std::getline(maps, line)) {
                    unsigned long long start = 0;
                    unsigned long long end = 0;
                    char perms[8]{};
                    if (std::sscanf(line.c_str(), "%llx-%llx %7s", &start, &end, perms) == 3 &&
                        start <= targetAddr && end >= targetAddr + PageSize) {
                        foundReadOnly = perms[0] == 'r' && perms[1] == '-';
                        break;
                    }
                }
                Require(foundReadOnly, "fixed read-only replacement over read-trapped mapping did not preserve PROT_READ on Linux");
#endif
                GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(nullptr);
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(trappedTarget), PageSize) == 0,
                    "unmap after read-trap replacement test failed");
        }
#if defined(__linux__) || defined(__APPLE__)
        {
            std::int64_t partialPhysA = -1;
            std::int64_t partialPhysB = -1;
            Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize, PageSize, 0, &partialPhysA) == 0 && partialPhysA >= 0,
                    "sceKernelAllocateDirectMemory2 A for partial run failure test failed");
            Require(sceKernelAllocateDirectMemory2(partialPhysA + static_cast<std::int64_t>(PageSize), totalDmem, PageSize, PageSize, 0, &partialPhysB) == 0 &&
                        partialPhysB == partialPhysA + static_cast<std::int64_t>(PageSize),
                    "sceKernelAllocateDirectMemory2 adjacent B for partial run failure test failed");
            void* partialTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&partialTarget, PageSize * 2, GuestProtReadWrite, 0) == 0 && partialTarget != nullptr,
                    "initial 2-page flexible map for partial run failure test failed");
            auto* partialBytes = static_cast<unsigned char*>(partialTarget);
            std::memset(partialBytes, 0x5e, PageSize * 2);
            const auto partialStart = reinterpret_cast<std::uintptr_t>(partialTarget);
            const auto partialEnd = partialStart + PageSize * 2;
            const bool watchAvail = GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix();
            if (watchAvail) {
                const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(partialStart, PageSize * 2, ignoreWritten, nullptr),
                        "initial Collect to arm pages for partial run failure test failed");
            }
            static std::atomic<bool> partialRunHookFired{false};
            static std::uintptr_t partialFaultAddr = 0;
            static std::atomic<bool> partialFaultStarted{false};
            static std::atomic<bool> partialFaultFinished{false};
            static std::atomic<bool> partialFaultResult{true};
            static std::thread partialFaultThread;
            partialRunHookFired.store(false, std::memory_order_release);
            partialFaultAddr = partialStart;
            partialFaultStarted.store(false, std::memory_order_release);
            partialFaultFinished.store(false, std::memory_order_release);
            partialFaultResult.store(true, std::memory_order_release);
            DirectMemoryFailOnRunMapForTest([](std::size_t runIndex) -> bool {
                if (runIndex != 1) return false;
                partialRunHookFired.store(true, std::memory_order_release);
#ifdef __APPLE__
                if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                    partialFaultThread = std::thread([] {
                        partialFaultStarted.store(true, std::memory_order_release);
                        const bool handled = GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(partialFaultAddr);
                        partialFaultResult.store(handled, std::memory_order_release);
                        partialFaultFinished.store(true, std::memory_order_release);
                    });
                    while (!partialFaultStarted.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    Require(!partialFaultFinished.load(std::memory_order_acquire),
                            "HandleFault ran while partial AddMapping transition guard was held on macOS");
                }
#endif
                return true;
            });
            bool threwPartialRun = false;
            try {
                void* fixedPartial = partialTarget;
                sceKernelInternalMapNamedDirectMemory(&fixedPartial, PageSize * 2, GuestProtReadWrite, GuestMapFixed, partialPhysA, PageSize, "partial_fail_dmem");
            } catch (const std::system_error&) {
                threwPartialRun = true;
            }
            DirectMemoryFailOnRunMapForTest(nullptr);
            if (partialFaultThread.joinable()) partialFaultThread.join();
            Require(partialRunHookFired.load(std::memory_order_acquire),
                    "partial run map failure hook did not fire on second physical run");
            Require(threwPartialRun, "partial run map failure did not throw system_error");
            Require(!GuestRangeMapped(partialStart, partialEnd),
                    "partial run map failure left replaced range registered");
            Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(partialStart, false) == nullptr &&
                        GuestAllocations::GuestAllocationsLookup_nid_postfix(partialStart + PageSize, false) == nullptr,
                    "partial run map failure left one of the pages registered");
            if (watchAvail) {
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(partialStart, PageSize * 2),
                        "partial run map failure left stale write-watch coverage");
#ifdef __APPLE__
                Require(partialFaultFinished.load(std::memory_order_acquire),
                        "waiting HandleFault did not finish after partial run recovery on macOS");
                Require(!partialFaultResult.load(std::memory_order_acquire),
                        "waiting HandleFault applied stale protection during partial run recovery on macOS");
                for (std::size_t pageIndex = 0; pageIndex < 2; ++pageIndex) {
                    const std::uintptr_t pageAddr = partialStart + pageIndex * PageSize;
                    mach_vm_address_t regionAddr = pageAddr;
                    mach_vm_size_t regionSize = 0;
                    vm_region_basic_info_data_64_t regionInfo{};
                    mach_msg_type_number_t regionCount = VM_REGION_BASIC_INFO_COUNT_64;
                    mach_port_t regionObject = MACH_PORT_NULL;
                    Require(mach_vm_region(mach_task_self(), &regionAddr, &regionSize, VM_REGION_BASIC_INFO_64,
                                           reinterpret_cast<vm_region_info_t>(&regionInfo), &regionCount, &regionObject) == KERN_SUCCESS &&
                                regionAddr <= pageAddr && regionAddr + regionSize >= pageAddr + PageSize &&
                                regionInfo.protection == VM_PROT_NONE,
                            "partial run recovery did not keep replaced page PROT_NONE on macOS");
                }
#endif
            }
            Require(sceKernelAvailableFlexibleMemorySize(&availAfterSys) == 0 && availAfterSys == availBefore,
                    "partial run map failure did not restore flexible availability");
            Require(sceKernelGetResidentFmemCount2(0, &residentAfterSys, &mappedAfterSys) == 0 && mappedAfterSys == mappedBefore,
                    "partial run map failure did not restore resident fmem count");
            Require(sceKernelReleaseDirectMemory(partialPhysA, PageSize) == 0, "release partialPhysA failed");
            Require(sceKernelReleaseDirectMemory(partialPhysB, PageSize) == 0, "release partialPhysB failed");
        }
#endif
#ifdef __APPLE__
        {
            void* collectTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&collectTarget, PageSize, GuestProtReadWrite, 0) == 0 && collectTarget != nullptr,
                    "initial flexible map for macOS concurrent collect replacement test failed");
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                auto* bytes = static_cast<unsigned char*>(collectTarget);
                bytes[0] = 0x3a;
                void* replaceGuard = GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch();
                Require(replaceGuard != nullptr, "GuestWriteWatchBeginReplace returned null on macOS");
                std::atomic<bool> collectorStarted{false};
                std::atomic<bool> collectorFinished{false};
                std::atomic<bool> collectorResult{true};
                std::thread collector([&] {
                    collectorStarted.store(true, std::memory_order_release);
                    const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                    const bool ok = GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(
                        reinterpret_cast<std::uintptr_t>(collectTarget), PageSize, ignoreWritten, nullptr);
                    collectorResult.store(ok, std::memory_order_release);
                    collectorFinished.store(true, std::memory_order_release);
                });
                while (!collectorStarted.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                Require(!collectorFinished.load(std::memory_order_acquire),
                        "Watch::Collect ran while replace transition guard was held on macOS");
                Require(::mmap(collectTarget, PageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == collectTarget,
                        "fixed anonymous mmap during macOS concurrent collect test failed");
                GuestWriteWatch::GuestWriteWatchDiscardReplacing_nid_no_patch(replaceGuard, collectTarget, PageSize, PROT_READ | PROT_WRITE);
                GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(replaceGuard);
                collector.join();
                Require(collectorFinished.load(std::memory_order_acquire),
                        "collector did not finish after replace transition guard release on macOS");
                Require(!collectorResult.load(std::memory_order_acquire),
                        "collector unexpectedly reported coverage after DiscardReplacing on macOS");
                GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(collectTarget, PageSize);
                mach_vm_address_t regionAddr = reinterpret_cast<std::uintptr_t>(collectTarget);
                mach_vm_size_t regionSize = 0;
                vm_region_basic_info_data_64_t regionInfo{};
                mach_msg_type_number_t regionCount = VM_REGION_BASIC_INFO_COUNT_64;
                mach_port_t regionObject = MACH_PORT_NULL;
                Require(mach_vm_region(mach_task_self(), &regionAddr, &regionSize, VM_REGION_BASIC_INFO_64,
                                       reinterpret_cast<vm_region_info_t>(&regionInfo), &regionCount, &regionObject) == KERN_SUCCESS &&
                            regionAddr <= reinterpret_cast<std::uintptr_t>(collectTarget) &&
                            regionAddr + regionSize >= reinterpret_cast<std::uintptr_t>(collectTarget) + PageSize &&
                            (regionInfo.protection & (VM_PROT_READ | VM_PROT_WRITE)) == (VM_PROT_READ | VM_PROT_WRITE),
                        "concurrent Collect left fixed replacement read-only on macOS");
                bytes[0] = 0x6b;
                Require(bytes[0] == 0x6b, "write to replaced page failed after concurrent Collect on macOS");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(collectTarget), PageSize) == 0,
                    "unmap after macOS concurrent collect replacement test failed");
        }
        {
            void* faultTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&faultTarget, PageSize, GuestProtReadWrite, 0) == 0 && faultTarget != nullptr,
                    "initial flexible map for macOS discarded-fault transition test failed");
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                auto* bytes = static_cast<unsigned char*>(faultTarget);
                bytes[0] = 0x5c;
                const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(
                            reinterpret_cast<std::uintptr_t>(faultTarget), PageSize, ignoreWritten, nullptr),
                        "initial Collect to arm page for macOS discarded-fault test failed");
                Require(::mmap(faultTarget, PageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == faultTarget,
                        "fixed RW mmap for macOS discarded-fault test failed");
                Require(GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(faultTarget, PageSize, PROT_READ | PROT_WRITE),
                        "GuestWriteWatchDiscard for macOS discarded-fault test failed");
                Require(GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(faultTarget)),
                        "HandleFault did not treat discarded writable page as in transition on macOS");
                GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(faultTarget, PageSize);
                Require(::mmap(faultTarget, PageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == faultTarget,
                        "fixed RO mmap for macOS discarded-fault test failed");
                Require(GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(faultTarget, PageSize, PROT_READ),
                        "GuestWriteWatchDiscard RO for macOS discarded-fault test failed");
                Require(!GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(faultTarget)),
                        "HandleFault unexpectedly accepted write fault on discarded read-only page on macOS");
                GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(faultTarget, PageSize);
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(faultTarget), PageSize) == 0,
                    "unmap after macOS discarded-fault transition test failed");
        }
        {
            {
                std::ofstream out("app0/slice1_discard_evict.bin", std::ios::binary | std::ios::trunc);
                std::vector<char> payload(PageSize, static_cast<char>(0x42));
                out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            }
            const int evictFd = sceKernelOpen("/app0/slice1_discard_evict.bin", 0, 0);
            Require(evictFd >= 0, "sceKernelOpen for macOS discard-eviction test failed");
            void* fileTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&fileTarget, PageSize, GuestProtReadWrite, 0) == 0 && fileTarget != nullptr,
                    "initial flexible map for macOS discard-eviction test failed");
            constexpr std::size_t EvictPages = 70;
            void* otherTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&otherTarget, PageSize * EvictPages * 2, GuestProtReadWrite, 0) == 0 && otherTarget != nullptr,
                    "second flexible map for macOS discard-eviction test failed");
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                static_cast<unsigned char*>(fileTarget)[0] = 0x21;
                const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(
                            reinterpret_cast<std::uintptr_t>(fileTarget), PageSize, ignoreWritten, nullptr),
                        "initial Collect for macOS discard-eviction test failed");
                constexpr int GuestMapPrivateFixed = 0x12;
                void* fileMapped = mmap2_nid_postfix(fileTarget, PageSize, GuestProtReadWrite, GuestMapPrivateFixed, evictFd, 0);
                Require(fileMapped == fileTarget, "fixed file overlap replacement for macOS discard-eviction test failed");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(reinterpret_cast<std::uintptr_t>(fileTarget), PageSize),
                        "fixed file overlap replacement stayed registered in write watch on macOS");
                auto* otherBytes = static_cast<unsigned char*>(otherTarget);
                for (std::size_t i = 0; i < EvictPages; ++i) {
                    void* page = otherBytes + (i * 2) * PageSize;
                    Require(GuestWriteWatch::GuestWriteWatchDiscard_nid_no_patch(page, PageSize, PROT_READ | PROT_WRITE),
                            "subsequent Discard in macOS discard-eviction test failed");
                }
                Require(GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(fileTarget)),
                        "HandleFault rejected delayed write fault on file-overlap replacement after 70 later discards on macOS");
                Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fileTarget), PageSize) == 0,
                        "unmap fileTarget in macOS discard-eviction test failed");
                fileTarget = nullptr;
                Require(!GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(fileMapped)),
                        "HandleFault accepted write fault after unmapping file-overlap replacement on macOS");
            }
            if (fileTarget != nullptr) {
                Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fileTarget), PageSize) == 0,
                        "unmap fileTarget cleanup in macOS discard-eviction test failed");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(otherTarget), PageSize * EvictPages * 2) == 0,
                    "unmap otherTarget in macOS discard-eviction test failed");
            Require(sceKernelClose(evictFd) == 0, "sceKernelClose in macOS discard-eviction test failed");
        }
        {
            std::int64_t aliasPhys = -1;
            Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize, PageSize, 0, &aliasPhys) == 0,
                    "allocate aliasPhys for macOS aliased-replacement delayed-fault test failed");
            void* aliasExisting = nullptr;
            Require(sceKernelInternalMapDirectMemory(&aliasExisting, PageSize, GuestProtReadWrite, 0, aliasPhys, PageSize) == 0 &&
                        aliasExisting != nullptr,
                    "initial direct map for macOS aliased-replacement delayed-fault test failed");
            void* aliasTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&aliasTarget, PageSize, GuestProtReadWrite, 0) == 0 &&
                        aliasTarget != nullptr,
                    "initial flexible map for macOS aliased-replacement delayed-fault test failed");
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                static_cast<unsigned char*>(aliasTarget)[0] = 0x37;
                const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(
                            reinterpret_cast<std::uintptr_t>(aliasTarget), PageSize, ignoreWritten, nullptr),
                        "initial Collect for macOS aliased-replacement delayed-fault test failed");
                void* fixedAlias = aliasTarget;
                Require(sceKernelInternalMapDirectMemory(&fixedAlias, PageSize, GuestProtReadWrite, GuestMapFixed, aliasPhys, PageSize) == 0 &&
                            fixedAlias == aliasTarget,
                        "fixed aliased direct replacement for macOS delayed-fault test failed");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(reinterpret_cast<std::uintptr_t>(aliasTarget), PageSize),
                        "aliased fixed direct replacement stayed registered in write watch on macOS");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(reinterpret_cast<std::uintptr_t>(aliasExisting), PageSize),
                        "existing aliased direct mapping stayed registered in write watch on macOS");
                Require(GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(aliasTarget)),
                        "HandleFault rejected delayed write fault on aliased writable fixed direct replacement on macOS");
                void* fixedAliasRo = aliasTarget;
                Require(sceKernelInternalMapDirectMemory(&fixedAliasRo, PageSize, GuestProtRead, GuestMapFixed, aliasPhys, PageSize) == 0 &&
                            fixedAliasRo == aliasTarget,
                        "fixed aliased read-only direct replacement for macOS delayed-fault test failed");
                Require(!GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(aliasTarget)),
                        "HandleFault accepted delayed write fault on aliased read-only fixed direct replacement on macOS");
                Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(aliasTarget), PageSize) == 0,
                        "unmap aliasTarget in macOS aliased-replacement delayed-fault test failed");
                aliasTarget = nullptr;
                Require(!GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(reinterpret_cast<std::uintptr_t>(fixedAlias)),
                        "HandleFault accepted write fault after unmapping aliased fixed direct replacement on macOS");
            }
            if (aliasTarget != nullptr) {
                Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(aliasTarget), PageSize) == 0,
                        "unmap aliasTarget cleanup in macOS aliased-replacement delayed-fault test failed");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(aliasExisting), PageSize) == 0,
                    "unmap aliasExisting in macOS aliased-replacement delayed-fault test failed");
            Require(sceKernelReleaseDirectMemory(aliasPhys, PageSize) == 0,
                    "release aliasPhys in macOS aliased-replacement delayed-fault test failed");
        }
#endif
        {
            std::int64_t physA = -1;
            std::int64_t physB0 = -1;
            std::int64_t physB1 = -1;
            Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize * 2, PageSize, 0, &physA) == 0,
                    "allocate physA for failed-reset direct-remap test failed");
            Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize, PageSize, 0, &physB0) == 0,
                    "allocate physB0 for failed-reset direct-remap test failed");
            Require(sceKernelAllocateDirectMemory2(physB0 + static_cast<std::int64_t>(PageSize), totalDmem, PageSize, PageSize, 0, &physB1) == 0,
                    "allocate physB1 for failed-reset direct-remap test failed");
            Require(physB1 == physB0 + static_cast<std::int64_t>(PageSize),
                    "physB0 and physB1 were not contiguous for failed-reset direct-remap test");

            void* aliasB0 = nullptr;
            Require(sceKernelInternalMapDirectMemory(&aliasB0, PageSize, GuestProtReadWrite, 0, physB0, PageSize) == 0 && aliasB0 != nullptr,
                    "alias map physB0 for failed-reset direct-remap test failed");
            std::memset(aliasB0, 0x33, PageSize);
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(aliasB0), PageSize) == 0,
                    "unmap aliasB0 for failed-reset direct-remap test failed");

            void* remapTarget = nullptr;
            Require(sceKernelInternalMapDirectMemory(&remapTarget, PageSize * 2, GuestProtReadWrite, 0, physA, PageSize) == 0 && remapTarget != nullptr,
                    "initial direct map physA for failed-reset direct-remap test failed");
            auto* remapBytes = static_cast<unsigned char*>(remapTarget);
            std::memset(remapBytes, 0x11, PageSize);
            std::memset(remapBytes + PageSize, 0x22, PageSize);
            const auto targetAddr = reinterpret_cast<std::uintptr_t>(remapTarget);

            const bool watchAvailable = GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix();
            if (watchAvailable) {
                const auto ignoreWritten = [](void*, std::uintptr_t, std::uintptr_t) {};
                Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(targetAddr, PageSize * 2, ignoreWritten, nullptr),
                        "initial Collect for failed-reset direct-remap test failed");
            }

#if !defined(_WIN32)
            int resetErrPipe[2]{-1, -1};
            Require(::pipe(resetErrPipe) == 0, "pipe for failed-reset direct-remap abort test failed");
            std::fflush(stdout);
            std::fflush(stderr);
            const pid_t resetAbortPid = ::fork();
            Require(resetAbortPid >= 0, "fork for failed-reset direct-remap abort test failed");
            if (resetAbortPid == 0) {
                ::close(resetErrPipe[0]);
                (void)::dup2(resetErrPipe[1], STDERR_FILENO);
                ::close(resetErrPipe[1]);
                ::execl(g_selfExecutable.c_str(), g_selfExecutable.c_str(), "--reset-abort-child", static_cast<char*>(nullptr));
                ::_exit(127);
            }
            ::close(resetErrPipe[1]);
            const std::string resetAbortErr = ReadAllAndClose(resetErrPipe[0]);
            int resetAbortStatus = 0;
            Require(::waitpid(resetAbortPid, &resetAbortStatus, 0) == resetAbortPid,
                    "waitpid for failed-reset direct-remap abort test failed");
            Require(WIFSIGNALED(resetAbortStatus) && WTERMSIG(resetAbortStatus) == SIGABRT,
                    "partial direct remap with failed reset did not abort the process");
            Require(resetAbortErr.find("RemapFixedIntoRegistered direct rollback reset") != std::string::npos &&
                        resetAbortErr.find("injected reset failure") != std::string::npos,
                    "partial direct remap abort did not emit expected cleanup-failure diagnostic");
#endif
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(remapTarget), PageSize * 2) == 0,
                    "unmap remapTarget after failed-reset direct-remap test failed");
            Require(sceKernelReleaseDirectMemory(physA, PageSize * 2) == 0,
                    "release physA after failed-reset direct-remap test failed");
            Require(sceKernelReleaseDirectMemory(physB0, PageSize) == 0, "release physB0 failed");
            Require(sceKernelReleaseDirectMemory(physB1, PageSize) == 0, "release physB1 failed");
        }
        {
            void* watchSplitBase = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&watchSplitBase, PageSize * 3, GuestProtReadWrite, 0) == 0 && watchSplitBase != nullptr,
                    "map 3-page flexible range for prepared write-watch discard test failed");
            auto* watchSplitBytes = static_cast<unsigned char*>(watchSplitBase);
            const auto watchSplitAddr = reinterpret_cast<std::uintptr_t>(watchSplitBase);
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(watchSplitAddr, PageSize * 3),
                        "3-page flexible range not covered by write watch");
                void* preparedDiscard = GuestWriteWatch::GuestWriteWatchPrepareDiscard_nid_no_patch(watchSplitBytes + PageSize, PageSize);
                void* replaceGuard = GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch();
                Require(GuestWriteWatch::GuestWriteWatchCommitDiscard_nid_no_patch(
                            preparedDiscard, replaceGuard, watchSplitBytes + PageSize, PageSize, PROT_NONE),
                        "GuestWriteWatchCommitDiscard failed on interior page");
                GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(replaceGuard);
                GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscard_nid_no_patch(preparedDiscard);
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(watchSplitAddr, PageSize),
                        "prepared interior discard dropped watch on prefix page");
                Require(!GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(watchSplitAddr + PageSize, PageSize),
                        "prepared interior discard left watch active on middle page");
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(watchSplitAddr + PageSize * 2, PageSize),
                        "prepared interior discard dropped watch on suffix page");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(watchSplitBase), PageSize * 3) == 0,
                    "unmap 3-page flexible range for prepared write-watch discard test failed");
        }
        {
            void* batchBase = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&batchBase, PageSize * 5, GuestProtReadWrite, 0) == 0 && batchBase != nullptr,
                    "map 5-page flexible range for batch prepared write-watch discard test failed");
            auto* batchBytes = static_cast<unsigned char*>(batchBase);
            const auto batchAddr = reinterpret_cast<std::uintptr_t>(batchBase);
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(batchAddr, PageSize * 5),
                        "5-page flexible range not covered by write watch");
                const std::array<std::uintptr_t, 2> starts{batchAddr + PageSize, batchAddr + PageSize * 3};
                const std::array<std::uintptr_t, 2> ends{batchAddr + PageSize * 2, batchAddr + PageSize * 4};
                void* preparedBatch = GuestWriteWatch::GuestWriteWatchPrepareDiscardRanges_nid_no_patch(
                    starts.data(), ends.data(), starts.size(), true);
                void* replaceGuard = GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch();
                Require(GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
                            preparedBatch, replaceGuard, batchBytes + PageSize, PageSize, PROT_NONE),
                        "batch commit discard failed on first interior page");
                Require(GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
                            preparedBatch, replaceGuard, batchBytes + PageSize * 3, PageSize, PROT_NONE),
                        "batch commit discard failed on second interior page");
                GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(replaceGuard);
                GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscardRanges_nid_no_patch(preparedBatch);
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(batchAddr, PageSize),
                        "batch interior discard dropped watch on page 0");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(batchAddr + PageSize, PageSize),
                        "batch interior discard left watch active on page 1");
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(batchAddr + PageSize * 2, PageSize),
                        "batch interior discard dropped watch on page 2");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(batchAddr + PageSize * 3, PageSize),
                        "batch interior discard left watch active on page 3");
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(batchAddr + PageSize * 4, PageSize),
                        "batch interior discard dropped watch on page 4");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(batchBase), PageSize * 5) == 0,
                    "unmap 5-page flexible range for batch prepared write-watch discard test failed");

            void* contiguousBase = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&contiguousBase, PageSize * 4, GuestProtReadWrite, 0) == 0 && contiguousBase != nullptr,
                    "map 4-page flexible range for contiguous batch prepared discard test failed");
            auto* contiguousBytes = static_cast<unsigned char*>(contiguousBase);
            const auto contiguousAddr = reinterpret_cast<std::uintptr_t>(contiguousBase);
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                std::array<std::uintptr_t, 4> starts{};
                std::array<std::uintptr_t, 4> ends{};
                for (std::size_t i = 0; i < 4; ++i) {
                    starts[i] = contiguousAddr + i * PageSize;
                    ends[i] = starts[i] + PageSize;
                }
                void* preparedBatch = GuestWriteWatch::GuestWriteWatchPrepareDiscardRanges_nid_no_patch(
                    starts.data(), ends.data(), starts.size(), true);
                void* replaceGuard = GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch();
                for (std::size_t i = 0; i < 4; ++i) {
                    Require(GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
                                preparedBatch, replaceGuard, contiguousBytes + i * PageSize, PageSize, PROT_NONE),
                            "contiguous batch commit discard failed on split page");
                }
                GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(replaceGuard);
                GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscardRanges_nid_no_patch(preparedBatch);
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(contiguousAddr, PageSize * 4),
                        "contiguous batch commit discard left watch active");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(contiguousBase), PageSize * 4) == 0,
                    "unmap 4-page flexible range for contiguous batch prepared discard test failed");

            void* sevenBase = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&sevenBase, PageSize * 7, GuestProtReadWrite, 0) == 0 && sevenBase != nullptr,
                    "map 7-page flexible range for concurrent-unwatch batch prepared discard test failed");
            auto* sevenBytes = static_cast<unsigned char*>(sevenBase);
            const auto sevenAddr = reinterpret_cast<std::uintptr_t>(sevenBase);
            if (GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(sevenAddr, PageSize * 7),
                        "7-page flexible range not covered by write watch");
                const std::array<std::uintptr_t, 2> starts{sevenAddr + PageSize, sevenAddr + PageSize * 4};
                const std::array<std::uintptr_t, 2> ends{sevenAddr + PageSize * 2, sevenAddr + PageSize * 5};
                void* preparedBatch = GuestWriteWatch::GuestWriteWatchPrepareDiscardRanges_nid_no_patch(
                    starts.data(), ends.data(), starts.size(), true);
                Require(GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(sevenBytes, PageSize),
                        "unregister first page before 7-page batch commit failed");
                void* replaceGuard = GuestWriteWatch::GuestWriteWatchBeginReplace_nid_no_patch();
                Require(GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
                            preparedBatch, replaceGuard, sevenBytes + PageSize, PageSize, PROT_NONE),
                        "7-page batch commit discard failed on first cut");
                Require(GuestWriteWatch::GuestWriteWatchCommitDiscardRange_nid_no_patch(
                            preparedBatch, replaceGuard, sevenBytes + PageSize * 4, PageSize, PROT_NONE),
                        "7-page batch commit discard failed on second cut");
                GuestWriteWatch::GuestWriteWatchEndReplace_nid_no_patch(replaceGuard);
                GuestWriteWatch::GuestWriteWatchDestroyPreparedDiscardRanges_nid_no_patch(preparedBatch);
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(sevenAddr, PageSize * 2),
                        "7-page batch discard left watch active on unwatched or first-cut pages");
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(sevenAddr + PageSize * 2, PageSize * 2),
                        "7-page batch discard dropped watch on pages 2-3");
                Require(!GuestWriteWatch::GuestWriteWatchOverlaps_nid_postfix(sevenAddr + PageSize * 4, PageSize),
                        "7-page batch discard left watch active on page 4");
                Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(sevenAddr + PageSize * 5, PageSize * 2),
                        "7-page batch discard dropped watch on pages 5-6");
            }
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(sevenBase), PageSize * 7) == 0,
                    "unmap 7-page flexible range for concurrent-unwatch batch prepared discard test failed");
        }
        {
            void* targetPage = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&targetPage, PageSize, GuestProtReadWrite, 0) == 0 && targetPage != nullptr,
                    "map target page for read-only slot MAP_FIXED test failed");
            std::memset(targetPage, 0x4a, PageSize);
            void* slotPage = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&slotPage, PageSize, GuestProtReadWrite, 0) == 0 && slotPage != nullptr,
                    "map slot page for read-only slot MAP_FIXED test failed");
            *static_cast<void**>(slotPage) = targetPage;
            Require(sceKernelMprotect(slotPage, PageSize, GuestProtRead) == 0,
                    "mprotect read-only on slot page failed");
            std::size_t availBeforeSlot = 0;
            Require(sceKernelAvailableFlexibleMemorySize(&availBeforeSlot) == 0,
                    "available flexible memory before read-only slot test failed");
            Require(sceKernelMapNamedSystemFlexibleMemory2(static_cast<void**>(slotPage), PageSize, GuestProtReadWrite, GuestMapFixed, "ro_slot_fixed") ==
                        SCE_KERNEL_ERROR_EFAULT,
                    "MAP_FIXED flexible replacement with read-only addr slot did not return EFAULT");
            Require(static_cast<unsigned char*>(targetPage)[0] == 0x4a &&
                        static_cast<unsigned char*>(targetPage)[PageSize - 1] == 0x4a,
                    "MAP_FIXED flexible replacement with read-only addr slot displaced existing mapping");
            std::size_t availAfterSlot = 0;
            Require(sceKernelAvailableFlexibleMemorySize(&availAfterSlot) == 0 && availAfterSlot == availBeforeSlot,
                    "MAP_FIXED flexible replacement with read-only addr slot leaked flexible accounting");
            Require(sceKernelInternalMapDirectMemory(static_cast<void**>(slotPage), PageSize, GuestProtReadWrite, GuestMapFixed, phys1, PageSize) ==
                        SCE_KERNEL_ERROR_EFAULT,
                    "MAP_FIXED direct replacement with read-only addr slot did not return EFAULT");
            Require(static_cast<unsigned char*>(targetPage)[0] == 0x4a &&
                        static_cast<unsigned char*>(targetPage)[PageSize - 1] == 0x4a,
                    "MAP_FIXED direct replacement with read-only addr slot displaced existing mapping");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(slotPage), PageSize) == 0,
                    "unmap slotPage failed");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(targetPage), PageSize) == 0,
                    "unmap targetPage failed");

            void* selfSlotPage = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&selfSlotPage, PageSize, GuestProtReadWrite, 0) == 0 && selfSlotPage != nullptr,
                    "map selfSlotPage for self-overlapping PROT_READ MAP_FIXED test failed");
            *static_cast<void**>(selfSlotPage) = selfSlotPage;
            Require(sceKernelMapNamedSystemFlexibleMemory2(static_cast<void**>(selfSlotPage), PageSize, GuestProtRead, GuestMapFixed, "self_slot_ro") == 0,
                    "MAP_FIXED PROT_READ replacement over its own addr slot failed");
            Require(static_cast<unsigned char*>(selfSlotPage)[0] == 0,
                    "MAP_FIXED PROT_READ replacement over its own addr slot did not zero page");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(selfSlotPage), PageSize) == 0,
                    "unmap selfSlotPage failed");
        }
#endif
#ifdef _WIN32
        {
            void* winGapTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&winGapTarget, PageSize * 3, GuestProtReadWrite, 0) == 0 && winGapTarget != nullptr,
                    "initial 3-page map for Windows 2-gap-page rollback test failed");
            auto* winGapBytes = static_cast<unsigned char*>(winGapTarget);
            std::memset(winGapBytes, 0x3a, PageSize);
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(winGapBytes + PageSize), PageSize * 2) == 0,
                    "unmap trailing 2 gap pages for Windows rollback test failed");
            static std::atomic<int> commitAttempts{0};
            commitAttempts.store(0, std::memory_order_release);
            const auto failOnSecondPage = []() -> bool {
                return commitAttempts.fetch_add(1, std::memory_order_acq_rel) == 1;
            };
            DirectMemoryFailAfterOverlapUnmapForTest(failOnSecondPage);
            bool threwSecondGap = false;
            try {
                void* fixedGap = winGapTarget;
                sceKernelMapNamedSystemFlexibleMemory2(&fixedGap, PageSize * 3, GuestProtReadWrite, GuestMapFixed, "win_gap_fail");
            } catch (const std::system_error&) {
                threwSecondGap = true;
            }
            DirectMemoryFailAfterOverlapUnmapForTest(nullptr);
            Require(threwSecondGap, "Windows 2nd-gap-page commit failure did not throw system_error");
            Require(commitAttempts.load(std::memory_order_acquire) == 2,
                    "Windows 2nd-gap-page commit hook did not fire on the 2nd gap page");
            Require(winGapBytes[0] == 0x3a, "Windows 2nd-gap-page failure clobbered original page");
            MEMORY_BASIC_INFORMATION gapInfo1{};
            Require(VirtualQuery(winGapBytes + PageSize, &gapInfo1, sizeof(gapInfo1)) == sizeof(gapInfo1) &&
                        gapInfo1.State == MEM_RESERVE && gapInfo1.RegionSize >= PageSize,
                    "Windows 2nd-gap-page failure left the 1st gap page committed");
            MEMORY_BASIC_INFORMATION gapInfo2{};
            Require(VirtualQuery(winGapBytes + PageSize * 2, &gapInfo2, sizeof(gapInfo2)) == sizeof(gapInfo2) &&
                        gapInfo2.State == MEM_RESERVE && gapInfo2.RegionSize >= PageSize,
                    "Windows 2nd-gap-page failure left the 2nd gap page committed");
            void* retryGap = winGapTarget;
            Require(sceKernelMapNamedSystemFlexibleMemory2(&retryGap, PageSize * 3, GuestProtReadWrite, GuestMapFixed, "win_gap_retry") == 0 &&
                        retryGap == winGapTarget,
                    "Windows 2-gap-page retry after rollback failed");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(retryGap), PageSize * 3) == 0,
                    "unmap after Windows 2-gap-page rollback test failed");
        }
        {
            {
                std::ofstream out("app0/slice1_priv_mmap.bin", std::ios::binary | std::ios::trunc);
                std::vector<char> payload(PageSize * 3, static_cast<char>(0x7c));
                out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
            }
            const int fd = sceKernelOpen("/app0/slice1_priv_mmap.bin", 0, 0);
            Require(fd >= 0, "sceKernelOpen for Windows private-file replacement test failed");
            void* privTarget = nullptr;
            Require(sceKernelMapFlexibleMemoryInternal(&privTarget, PageSize * 3, GuestProtReadWrite, 0) == 0 && privTarget != nullptr,
                    "initial flexible map for Windows private-file test failed");
            auto* privBytes = static_cast<unsigned char*>(privTarget);
            std::memset(privBytes, 0x4d, PageSize);
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(privBytes + PageSize), PageSize * 2) == 0,
                    "unmap trailing 2 gap pages for Windows private-file test failed");
            static std::atomic<bool> privHookFired{false};
            privHookFired.store(false, std::memory_order_release);
            const auto failPrivOnce = []() -> bool {
                return !privHookFired.exchange(true, std::memory_order_acq_rel);
            };
            DirectMemoryFailAfterOverlapUnmapForTest(failPrivOnce);
            constexpr int GuestMapPrivateFixed = 0x12;
            void* failedMap = mmap2_nid_postfix(privTarget, PageSize * 3, GuestProtReadWrite, GuestMapPrivateFixed, fd, 0);
            DirectMemoryFailAfterOverlapUnmapForTest(nullptr);
            Require(privHookFired.load(std::memory_order_acquire), "Windows private-file failure hook did not fire");
            Require(failedMap == reinterpret_cast<void*>(-1), "Windows private-file mmap2 did not fail on injected error");
            Require(privBytes[0] == 0x4d, "Windows private-file mmap2 failure clobbered original contents");
            VirtualQueryInfo privInfo{};
            Require(sceKernelVirtualQueryAll(privTarget, 0, &privInfo, sizeof(privInfo)) == 0 &&
                        privInfo.start == reinterpret_cast<std::uintptr_t>(privTarget),
                    "Windows private-file mmap2 failure broke original VirtualQueryAll");
            void* retryPriv = mmap2_nid_postfix(privTarget, PageSize * 3, GuestProtReadWrite, GuestMapPrivateFixed, fd, 0);
            Require(retryPriv == privTarget, "Windows private-file mmap2 retry after rolled-back failure failed");
            Require(static_cast<unsigned char*>(retryPriv)[0] == 0x7c && static_cast<unsigned char*>(retryPriv)[PageSize * 2] == 0x7c,
                    "Windows private-file mmap2 retry did not map file contents");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(retryPriv), PageSize * 3) == 0,
                    "unmap after Windows private-file mmap2 test failed");
            constexpr int GuestProtReadOnly = 0x1;
            constexpr int GuestMapPrivate = 0x2;
            void* roPriv = mmap2_nid_postfix(nullptr, PageSize * 2, GuestProtReadOnly, GuestMapPrivate, fd, 0);
            Require(roPriv != reinterpret_cast<void*>(-1) && roPriv != nullptr,
                    "Windows multi-page PROT_READ private-file mmap2 failed");
            Require(static_cast<unsigned char*>(roPriv)[0] == 0x7c && static_cast<unsigned char*>(roPriv)[PageSize] == 0x7c,
                    "Windows multi-page PROT_READ private-file mmap2 did not map file contents");
            Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(roPriv), PageSize * 2) == 0,
                    "unmap after Windows multi-page PROT_READ private-file mmap2 failed");
            Require(sceKernelClose(fd) == 0, "sceKernelClose for Windows private-file test failed");
        }
#endif
        if (GuestArena::GuestArenaAvailable_nid_postfix()) {
            void* exact = GuestArena::GuestArenaAllocate_nid_postfix(PageSize, PageSize);
            Require(exact != nullptr, "GuestArenaAllocate for exact release test failed");
            const auto exactAddr = reinterpret_cast<std::uintptr_t>(exact);
            std::uintptr_t usedStart = 0;
            std::uintptr_t usedEnd = 0;
            Require(GuestArena::GuestArenaNextUsed_nid_no_patch(exactAddr, &usedStart, &usedEnd) &&
                        usedStart == exactAddr && usedEnd == exactAddr + PageSize,
                    "GuestArenaNextUsed did not report freshly allocated exact range");
            Require(GuestArena::GuestArenaReleaseExact_nid_no_patch(exact, PageSize),
                    "GuestArenaReleaseExact failed on freshly allocated exact range");
            Require(!GuestArena::GuestArenaReleaseExact_nid_no_patch(exact, PageSize),
                    "second GuestArenaReleaseExact unexpectedly succeeded");
        }
        {
            constexpr std::size_t RunPages = 64;
            std::vector<std::int64_t> runPhys(RunPages, -1);
            for (std::size_t i = 0; i < RunPages; ++i) {
                Require(sceKernelAllocateDirectMemory2(0, totalDmem, PageSize, PageSize, 0, &runPhys[i]) == 0,
                        "sceKernelAllocateDirectMemory2 for coinciding serial-unmap test failed");
            }
            void* directBase = nullptr;
            MapReceipt directReceipt{};
            Require(DoMapDirect(&directBase, PageSize * RunPages, GuestProtReadWrite, 0, runPhys[0], PageSize, KeepMemoryType, true, &directReceipt) == 0 &&
                        directBase != nullptr && directReceipt.mappingSerial != 0,
                    "DoMapDirect for coinciding serial-unmap test failed");
            auto* directBytes = static_cast<unsigned char*>(directBase);
            for (std::size_t i = 0; i < RunPages; i += 2) {
                Require(sceKernelMprotect(directBytes + i * PageSize, PageSize, GuestProtRead) == 0,
                        "mprotect alternating page for coinciding serial-unmap test failed");
            }
            std::vector<std::pair<std::uintptr_t, std::size_t>> directUnmapped;
            Require(DoMunmapIfSerial(directBase, PageSize * RunPages, directReceipt.mappingSerial, &directUnmapped),
                    "DoMunmapIfSerial failed on alternating mprotect direct mapping");
            Require(directUnmapped.size() == RunPages,
                    "DoMunmapIfSerial did not reclaim all alternating mprotect direct pieces");
            for (std::size_t i = 0; i < RunPages; ++i) {
                Require(sceKernelReleaseDirectMemory(runPhys[i], PageSize) == 0,
                        "release direct memory after coinciding serial-unmap test failed");
            }
        }
        {
            void* notifyBase = nullptr;
            MapReceipt notifyReceipt{};
            Require(DoMapAnon(&notifyBase, PageSize * 3, GuestProtReadWrite, 0, PageSize, false, false, &notifyReceipt) == 0 &&
                        notifyBase != nullptr && notifyReceipt.mappingSerial != 0,
                    "DoMapAnon for observer-exception resilience test failed");
            auto* notifyBytes = static_cast<unsigned char*>(notifyBase);
            Require(sceKernelMprotect(notifyBytes, PageSize, GuestProtRead) == 0,
                    "mprotect piece 0 for observer-exception resilience test failed");
            Require(sceKernelMprotect(notifyBytes + PageSize * 2, PageSize, GuestProtRead) == 0,
                    "mprotect piece 2 for observer-exception resilience test failed");
            static std::atomic<std::size_t> s_notifyCount{0};
            static std::uintptr_t s_notifyStart = 0;
            static std::uintptr_t s_notifyEnd = 0;
            s_notifyCount.store(0, std::memory_order_release);
            s_notifyStart = reinterpret_cast<std::uintptr_t>(notifyBytes);
            s_notifyEnd = s_notifyStart + PageSize * 3;
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix([](std::uintptr_t addr, std::size_t) {
                if (addr >= s_notifyStart && addr < s_notifyEnd) {
                    const std::size_t seen = s_notifyCount.fetch_add(1, std::memory_order_acq_rel);
                    if (seen == 0) throw std::bad_alloc();
                }
            });
            std::vector<std::pair<std::uintptr_t, std::size_t>> notifyUnmapped;
            const bool unmappedAll = DoMunmapIfSerial(notifyBase, PageSize * 3, notifyReceipt.mappingSerial, &notifyUnmapped);
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
            Require(unmappedAll && notifyUnmapped.size() == 3,
                    "DoMunmapIfSerial failed during observer-exception resilience test");
            Require(s_notifyCount.load(std::memory_order_acquire) == 3,
                    "throwing unmap observer skipped notifications for later committed pieces");
        }
    }

    int cpuTotal = 0;
    int cpuAvail = 0;
    int gpuTotal = 0;
    int gpuAvail = 0;
    Require(get_page_table_stats_nid_postfix(&cpuTotal, &cpuAvail, &gpuTotal, &gpuAvail) == 0,
            "get_page_table_stats failed");
    Require(cpuTotal > 0 && gpuTotal > 0 && cpuAvail <= cpuTotal && gpuAvail <= gpuTotal,
            "get_page_table_stats returned invalid values");
    *__error_nid_postfix() = 0;
    Require(get_page_table_stats_nid_postfix(reinterpret_cast<int*>(0x10), &cpuAvail, &gpuTotal, &gpuAvail) == -1 &&
            *__error_nid_postfix() == 14,
            "get_page_table_stats bad pointer did not set EFAULT");
}

void CheckModuleExports() {
    std::vector<KernelModule> handles(256, -1);
    std::size_t actual = 0;
    Require(__sys_dl_get_list_nid_postfix(handles.data(), handles.size(), &actual) == 0 && actual > 0,
            "__sys_dl_get_list failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_list_nid_postfix(nullptr, 0, &actual) == -1 && *__error_nid_postfix() == 14,
            "__sys_dl_get_list null pointer did not set EFAULT");

    const KernelModule exeHandle = sceKernelGetExecutableModuleHandle();

    std::vector<KernelModule> libdbgHandles(256, -1);
    std::size_t libdbgActual = 0;
    Require(__sys_dynlib_get_list_for_libdbg_nid_postfix(libdbgHandles.data(), libdbgHandles.size(), &libdbgActual) == 0 &&
            libdbgActual == actual,
            "__sys_dynlib_get_list_for_libdbg mismatch");
    bool foundExeInLibdbg = false;
    for (std::size_t i = 0; i < libdbgActual; ++i) {
        if (libdbgHandles[i] == exeHandle) {
            foundExeInLibdbg = true;
            break;
        }
    }
    Require(foundExeInLibdbg, "__sys_dynlib_get_list_for_libdbg did not include executable handle");

    std::vector<KernelModule> modListHandles(256, -1);
    std::size_t modListActual = 0;
    Require(get_module_info_list_nid_postfix(modListHandles.data(), modListHandles.size(), &modListActual) == 0 &&
            modListActual == actual,
            "get_module_info_list mismatch");

    std::vector<KernelModule> list2Handles(256, -1);
    std::size_t list2Actual = 0;
    Require(__sys_dynlib_get_list2_nid_postfix(list2Handles.data(), list2Handles.size(), &list2Actual) == 0 &&
            list2Actual <= actual,
            "__sys_dynlib_get_list2 failed");

    ModuleInfo info{};
    info.st_size = sizeof(info);
    Require(__sys_dl_get_info_nid_postfix(exeHandle, &info) == 0 && info.segment_count > 0,
            "__sys_dl_get_info failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_info_nid_postfix(exeHandle, reinterpret_cast<ModuleInfo*>(0x10)) == -1 && *__error_nid_postfix() == 14,
            "__sys_dl_get_info bad pointer did not set EFAULT");

    ModuleInfo info2{};
    info2.st_size = sizeof(info2);
    Require(__sys_dl_get_info_2_nid_postfix(exeHandle, &info2) == 0 &&
            info2.segment_count > 0 && info2.segments[0].address == info.segments[0].address,
            "__sys_dl_get_info_2 failed for executable handle");
    *__error_nid_postfix() = 0;
    Require(__sys_dl_get_info_2_nid_postfix(-1, &info2) == -1 && *__error_nid_postfix() == 3,
            "__sys_dl_get_info_2 invalid handle did not set ESRCH");

    ModuleInfo dynInfo2{};
    dynInfo2.st_size = sizeof(dynInfo2);
    Require(__sys_dynlib_get_info2_nid_postfix(exeHandle, &dynInfo2) == 0 &&
            dynInfo2.segment_count > 0 && dynInfo2.segments[0].address == info.segments[0].address,
            "__sys_dynlib_get_info2 failed for executable handle");
    *__error_nid_postfix() = 0;
    Require(__sys_dynlib_get_info2_nid_postfix(-1, &dynInfo2) == -1 && *__error_nid_postfix() == 3,
            "__sys_dynlib_get_info2 invalid handle did not set ESRCH");

    ModuleInfoEx infoEx{};
    infoEx.st_size = sizeof(infoEx);
    Require(__sys_dynlib_get_info_for_libdbg_nid_postfix(exeHandle, &infoEx) == 0 && infoEx.id == exeHandle,
            "__sys_dynlib_get_info_for_libdbg failed");
    *__error_nid_postfix() = 0;
    Require(__sys_dynlib_get_info_for_libdbg_nid_postfix(-1, &infoEx) == -1 && *__error_nid_postfix() == 3,
            "__sys_dynlib_get_info_for_libdbg invalid handle did not set ESRCH");

    const std::uint64_t firstAddr = sceKernelGetFirstImageAddr();
    Require(firstAddr != 0 && firstAddr == info.segments[0].address, "sceKernelGetFirstImageAddr mismatch");

    int loadRes = -1;
    Require(sceKernelLoadStartModuleInternalForMono(nullptr, 0, nullptr, 0, nullptr, &loadRes) ==
            static_cast<KernelModule>(SCE_KERNEL_ERROR_EFAULT),
            "sceKernelLoadStartModuleInternalForMono null path did not return EFAULT");
    Require(sceKernelLoadStartModuleInternalForMono("/system/common/lib/nonexistent_mono.sprx", 0, nullptr, 0, nullptr, &loadRes) ==
            static_cast<KernelModule>(SCE_KERNEL_ERROR_ENOENT),
            "sceKernelLoadStartModuleInternalForMono nonexistent path did not return ENOENT");
}

void CheckProcessAndSystemExports() {
    std::int32_t sdkVer = 0;
    Require(get_sdk_compiled_version_nid_postfix(&sdkVer) == 0 && sdkVer == 0x07008001,
            "get_sdk_compiled_version failed");
    *__error_nid_postfix() = 0;
    Require(get_sdk_compiled_version_nid_postfix(nullptr) == -1 && *__error_nid_postfix() == 22,
            "get_sdk_compiled_version null did not set EINVAL");
    *__error_nid_postfix() = 0;
    Require(get_sdk_compiled_version_nid_postfix(reinterpret_cast<std::int32_t*>(0x10)) == -1 && *__error_nid_postfix() == 14,
            "get_sdk_compiled_version bad pointer did not set EFAULT");

    SceKernelSystemSwVersion swVer{};
    Require(sceKernelGetPs4SystemSwVersion(&swVer) == 0 && swVer.version != 0,
            "sceKernelGetPs4SystemSwVersion failed");
    Require(sceKernelGetPs4SystemSwVersion(reinterpret_cast<SceKernelSystemSwVersion*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetPs4SystemSwVersion bad pointer did not return EFAULT");

    std::array<std::uint8_t, 0x58> appInfo1{};
    std::array<std::uint8_t, 0x58> appInfo2{};
    Require(sceKernelGetAppInfo2(getpid_nid_postfix(), appInfo1.data()) == 0, "sceKernelGetAppInfo2 failed");
    Require(sceKernelGetAppInfoByAppId(1, appInfo2.data()) == 0, "sceKernelGetAppInfoByAppId(1) failed");
    Require(appInfo1 == appInfo2, "sceKernelGetAppInfoByAppId mismatch with sceKernelGetAppInfo2");
    Require(sceKernelGetAppInfoByAppId(0, appInfo2.data()) == 0, "sceKernelGetAppInfoByAppId(0) failed");
    Require(sceKernelGetAppInfoByAppId(99, appInfo2.data()) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetAppInfoByAppId invalid appId did not return ESRCH");
    Require(sceKernelGetAppInfoByAppId(1, reinterpret_cast<void*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetAppInfoByAppId bad pointer did not return EFAULT");

    std::uint32_t category = 0;
    Require(sceKernelGetAppCategoryTypeByAppId(1, &category) == 0 && category == 7u,
            "sceKernelGetAppCategoryTypeByAppId(1) failed");
    category = 0;
    Require(sceKernelGetAppCategoryTypeByAppId(0, &category) == 0 && category == 7u,
            "sceKernelGetAppCategoryTypeByAppId(0) failed");
    Require(sceKernelGetAppCategoryTypeByAppId(1, nullptr) == SCE_KERNEL_ERROR_EINVAL,
            "sceKernelGetAppCategoryTypeByAppId null did not return EINVAL");
    Require(sceKernelGetAppCategoryTypeByAppId(42, &category) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetAppCategoryTypeByAppId invalid appId did not return ESRCH");
    Require(sceKernelGetAppCategoryTypeByAppId(1, reinterpret_cast<std::uint32_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetAppCategoryTypeByAppId bad pointer did not return EFAULT");

    errno = 0x51;
    std::size_t sbLen = 0;
    char sbBuf[64]{};
    Require(sceKernelSandboxPath(nullptr, nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelSandboxPath null len did not return EINVAL");
    Require(sceKernelSandboxPath(sbBuf, reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSandboxPath bad len pointer did not return EFAULT");
    Require(sceKernelSandboxPath(sbBuf, &sbLen) == SCE_KERNEL_ERROR_ENOMEM && sbLen >= 2,
            "sceKernelSandboxPath zero capacity did not return ENOMEM");
    const std::size_t requiredLen = sbLen;
    Require(sceKernelSandboxPath(reinterpret_cast<char*>(0x10), &sbLen) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSandboxPath bad buf pointer did not return EFAULT");
    sbLen = sizeof(sbBuf);
    Require(sceKernelSandboxPath(sbBuf, &sbLen) == 0 && sbLen == requiredLen && sbBuf[0] == '/',
            "sceKernelSandboxPath failed");
    Require(errno == 0x51, "sceKernelSandboxPath clobbered errno");

    errno = 0x52;
    char procName[32]{};
    Require(sceKernelGetProcessName(0, nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelGetProcessName null did not return EINVAL");
    Require(sceKernelGetProcessName(getpid_nid_postfix() + 999, procName) == SCE_KERNEL_ERROR_ESRCH,
            "sceKernelGetProcessName invalid pid did not return ESRCH");
    Require(sceKernelGetProcessName(0, reinterpret_cast<char*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelGetProcessName bad pointer did not return EFAULT");
    Require(sceKernelGetProcessName(0, procName) == 0 && std::strcmp(procName, "eboot.bin") == 0,
            "sceKernelGetProcessName default name mismatch");

    Require(sceKernelSetProcessName(nullptr) == SCE_KERNEL_ERROR_EINVAL, "sceKernelSetProcessName null did not return EINVAL");
    Require(sceKernelSetProcessName(reinterpret_cast<const char*>(0x10)) == SCE_KERNEL_ERROR_EFAULT,
            "sceKernelSetProcessName bad pointer did not return EFAULT");
    const std::string tooLong(40, 'a');
    Require(sceKernelSetProcessName(tooLong.c_str()) == SCE_KERNEL_ERROR_ENAMETOOLONG,
            "sceKernelSetProcessName too long did not return ENAMETOOLONG");
    Require(sceKernelSetProcessName("slice1_proc") == 0, "sceKernelSetProcessName failed");
    std::memset(procName, 0, sizeof(procName));
    Require(sceKernelGetProcessName(getpid_nid_postfix(), procName) == 0 && std::strcmp(procName, "slice1_proc") == 0,
            "sceKernelGetProcessName after set mismatch");
    Require(errno == 0x52, "process name functions clobbered errno");

    Require(sceKernelInternalHeapPrintBacktraceWithModuleInfo() == 0,
            "sceKernelInternalHeapPrintBacktraceWithModuleInfo failed");
    Require(sceKernelGetSanitizerMallocReplace() == sceKernelGetSanitizerMallocReplaceExternal(),
            "sceKernelGetSanitizerMallocReplace mismatch");
    Require(sceKernelGetSanitizerNewReplace() == sceKernelGetSanitizerNewReplaceExternal(),
            "sceKernelGetSanitizerNewReplace mismatch");

    const int kq = __sys_kqueueex_nid_postfix("slice1_kq", 0);
    Require(kq >= 0, "__sys_kqueueex failed");
    Require(close_nid_postfix(kq) == 0, "close after __sys_kqueueex failed");
    const int kqNull = __sys_kqueueex_nid_postfix(nullptr, 0);
    Require(kqNull >= 0, "__sys_kqueueex null name flags=0 failed");
    Require(close_nid_postfix(kqNull) == 0, "close after __sys_kqueueex(null, 0) failed");
    bool kqFlagsThrew = false;
    try {
        __sys_kqueueex_nid_postfix(nullptr, 1);
    } catch (const std::runtime_error& err) {
        kqFlagsThrew = std::string(err.what()).find("__sys_kqueueex: non-zero flags") != std::string::npos;
    }
    Require(kqFlagsThrew, "__sys_kqueueex non-zero flags did not throw expected NotImplemented diagnostic");
    *__error_nid_postfix() = 0;
    Require(__sys_kqueueex_nid_postfix(reinterpret_cast<const char*>(0x10), 0) == -1 && *__error_nid_postfix() == 14,
            "__sys_kqueueex bad name pointer did not set EFAULT");

    PthreadMutex mutex{};
    Require(pthread_mutex_init_for_mono_nid_postfix(&mutex, nullptr) == 0, "pthread_mutex_init_for_mono failed");
    Require(pthread_mutex_lock_nid_postfix(&mutex) == 0, "lock mono mutex failed");
    Require(pthread_mutex_unlock_nid_postfix(&mutex) == 0, "unlock mono mutex failed");
    Require(pthread_mutex_destroy_nid_postfix(&mutex) == 0, "destroy mono mutex failed");

    const Pthread self = pthread_self_nid_postfix();
    KernelSchedParam param{};
    int policy = 0;
    Require(pthread_getschedparam_nid_postfix(self, &policy, &param) == 0,
            "pthread_getschedparam failed");
    const int originalPrio = param.sched_priority;
    const int updatedPrio = originalPrio == 700 ? 701 : 700;
    Require(pthread_setschedother_np_nid_postfix(self, updatedPrio) == 0,
            "pthread_setschedother_np failed");
    KernelSchedParam verified{};
    int verifiedPolicy = 0;
    Require(pthread_getschedparam_nid_postfix(self, &verifiedPolicy, &verified) == 0 && verified.sched_priority == updatedPrio,
            "pthread_setschedother_np did not apply priority");
    Require(pthread_setschedother_np_nid_postfix(self, originalPrio) == 0,
            "pthread_setschedother_np restore failed");
    Require(pthread_setschedother_np_nid_postfix(nullptr, originalPrio) == 22,
            "pthread_setschedother_np null thread did not return EINVAL");
    Require(pthread_setschedother_np_nid_postfix(self, 100) == 22,
            "pthread_setschedother_np invalid priority did not return EINVAL");

    sceKernelSetGPI(0x12345678u);
    Require(sceKernelGetGPO() == 0x12345678u, "sceKernelGetGPO/sceKernelSetGPI roundtrip failed");
    sceKernelSetGPI(0u);
    Require(sceKernelGetGPO() == 0u, "sceKernelGetGPO reset failed");
}

}

#if defined(__linux__)
void CheckFixedRemapInSystemReserved() {
    constexpr std::size_t StepBytes = 1u << 20;
    constexpr std::size_t RegionBytes = 2 * StepBytes;
    const auto failed = reinterpret_cast<void*>(~std::uintptr_t{0});
    void* base = nullptr;
    for (std::uintptr_t candidate = 0x900000000ull + GuestArena::GuestAddressOffset; candidate < 0xE00000000ull + GuestArena::GuestAddressOffset; candidate += 0x10000000ull) {
        void* const target = reinterpret_cast<void*>(candidate);
        void* const mapped = ::mmap(target, RegionBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (mapped == target) {
            base = mapped;
            break;
        }
        if (mapped != MAP_FAILED) {
            ::munmap(mapped, RegionBytes);
        }
    }
    Require(base != nullptr, "failed to map probe range inside system reserved region");
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(base, RegionBytes, true, true, false, false);
    }
    auto* const bytes = static_cast<unsigned char*>(base);
    bytes[RegionBytes - 1] = 0x5Au;

    void* const replaced = mmap_nid_postfix(base, StepBytes, 3, 0x1012, -1, 0);
    Require(replaced == base && bytes[RegionBytes - 1] == 0x5Au,
            "MAP_FIXED anonymous remap over registered system-reserved range failed");
    Require(mmap_nid_postfix(bytes + StepBytes, RegionBytes, 3, 0x1012, -1, 0) == failed,
            "MAP_FIXED anonymous remap extending into unmapped system-reserved range should fail");

    std::int64_t physical = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, 4 * StepBytes, 0, 0, &physical) == 0,
            "sceKernelAllocateDirectMemory failed for system-reserved remap test");
    void* directReplaced = base;
    Require(sceKernelMapDirectMemory(&directReplaced, StepBytes, 3, 0x10, physical, 0) == 0 && directReplaced == base,
            "MAP_FIXED direct remap over registered system-reserved range failed");
    void* directPast = bytes + StepBytes;
    Require(sceKernelMapDirectMemory(&directPast, RegionBytes, 3, 0x10, physical, 0) == SCE_KERNEL_ERROR_ENOMEM,
            "MAP_FIXED direct remap extending into unmapped system-reserved range should return ENOMEM");

    Require(munmap_nid_postfix(base, RegionBytes) == 0,
            "munmap failed after system-reserved fixed remap test");
    Require(sceKernelReleaseDirectMemory(physical, 4 * StepBytes) == 0,
            "sceKernelReleaseDirectMemory failed after system-reserved fixed remap test");
}
#endif

int main(int argc, char** argv) {
    if (argc > 0 && argv[0] != nullptr) {
        g_selfExecutable = std::filesystem::absolute(argv[0]).string();
    }
    const std::uint64_t size = g_processParams.size();
    const std::uint32_t magic = 0x4942524f;
    const std::uint32_t ps4SdkVersion = 0x07008001;
    const std::uint32_t ps5SdkVersion = 0x0a008001;
    std::memcpy(g_processParams.data(), &size, sizeof(size));
    std::memcpy(g_processParams.data() + 8, &magic, sizeof(magic));
    std::memcpy(g_processParams.data() + 0x10, &ps4SdkVersion, sizeof(ps4SdkVersion));
    std::memcpy(g_processParams.data() + 0x14, &ps5SdkVersion, sizeof(ps5SdkVersion));
    Require(ProcessParametersFixture::Install(g_processParams.data(), g_processParams.size()),
            "process parameters were not installed");
#if !defined(_WIN32)
    if (argc > 1 && std::strcmp(argv[1], "--reset-abort-child") == 0) {
        return RunFailedResetDirectRemapChild();
    }
#endif

    const auto original = std::filesystem::current_path();
    const auto directory = original / ("kernel-sys-slice1-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(directory), "test directory could not be created");
    std::filesystem::current_path(directory);
    std::filesystem::create_directories("app0/sce_sys");
    {
        std::ofstream param("app0/sce_sys/param.json", std::ios::binary);
        param << R"({"titleId":"PPSA00001","applicationCategoryType":7,"localizedParameters":{"en-US":{"titleName":"Slice1"}}})";
        Require(static_cast<bool>(param), "param.json could not be written");
    }

    CheckMemoryExports();
    CheckModuleExports();
    CheckProcessAndSystemExports();
#if defined(__linux__)
    CheckFixedRemapInSystemReserved();
#endif

    std::filesystem::current_path(original);
    std::filesystem::remove_all(directory);
    std::puts("KERNEL SYS SLICE 1 tests passed");
    return 0;
}
