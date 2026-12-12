#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#include "prx/libc/include/GuestArena.hpp"
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::size_t PageSize() {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return static_cast<std::size_t>(info.dwPageSize);
#else
    return static_cast<std::size_t>(::getpagesize());
#endif
}

struct MappedPages {
    std::uint8_t* base{nullptr};
    std::size_t size{0};

    explicit MappedPages(std::size_t pageCount) : size(pageCount * PageSize()) {
#ifdef _WIN32
        void* pointer = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Require(pointer != nullptr, "VirtualAlloc failed");
        base = static_cast<std::uint8_t*>(pointer);
#else
        void* pointer = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(pointer != MAP_FAILED, "mmap failed");
        base = static_cast<std::uint8_t*>(pointer);
#endif
        std::memset(base, 0x5a, size);
    }

    ~MappedPages() {
        if (base == nullptr) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        ::munmap(base, size);
#endif
    }

    void ProtectPage(std::size_t pageIndex, bool readable, bool writable) {
        const std::size_t page = PageSize();
        std::uint8_t* target = base + pageIndex * page;
#ifdef _WIN32
        DWORD protection = PAGE_NOACCESS;
        if (readable && writable) {
            protection = PAGE_READWRITE;
        } else if (readable) {
            protection = PAGE_READONLY;
        }
        DWORD oldProtection = 0;
        Require(VirtualProtect(target, page, protection, &oldProtection) != 0, "VirtualProtect failed");
#else
        int protection = PROT_NONE;
        if (readable) protection |= PROT_READ;
        if (writable) protection |= PROT_WRITE;
        Require(::mprotect(target, page, protection) == 0, "mprotect failed");
#endif
    }

    std::uintptr_t PageAddress(std::size_t pageIndex) const {
        return reinterpret_cast<std::uintptr_t>(base + pageIndex * PageSize());
    }
};

template <typename Fn>
void ExpectGuestFault(Fn&& fn, const char* expectedFuncName) {
    const std::uint64_t notImplementedBefore = NotImplementedCalls_nid_no_patch();
    errno = 73;
    bool faulted = false;
    std::string message;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        faulted = true;
        message = error.what();
    }
    Require(faulted, "expected GuestFault_nid_no_patch throw");
    Require(errno == 73, "GuestFault path clobbered errno");
    Require(NotImplementedCalls_nid_no_patch() == notImplementedBefore, "fault path must not call NotImplemented_nid_no_patch");
    Require(std::string_view(message).find("called with an input the console module faults on") != std::string_view::npos, "diagnostic did not identify GuestFault_nid_no_patch");
    Require(std::string_view(message).find(expectedFuncName) != std::string_view::npos, "diagnostic did not include entry point name");
}

template <typename Fn>
void ExpectNotImplemented(Fn&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw, "expected NotImplemented_nid_no_patch throw");
    Require(NotImplementedCalls_nid_no_patch() == before + 1, "untouched export did not increment NotImplementedCalls_nid_no_patch");
}

void CheckReportState(std::uint64_t expectedSequence, std::uintptr_t expectedAddr, std::size_t expectedSize, std::uint32_t expectedExp, bool expectedWrite, bool expectedExperimental, bool expectedAborted, const char* expectedEntryPoint, const char* expectedDescription) {
    AsanSlice3Report_nid_no_patch report{};
    Require(AsanSlice3LastReport_nid_no_patch(&report), "expected recorded Slice 3 report");
    Require(report.sequence == expectedSequence, "unexpected report sequence");
    Require(report.address == expectedAddr, "unexpected report address");
    Require(report.accessSize == expectedSize, "unexpected report access size");
    Require(report.exp == expectedExp, "unexpected report exp value");
    Require(report.isWrite == expectedWrite, "unexpected report isWrite flag");
    Require(report.isExperimental == expectedExperimental, "unexpected report isExperimental flag");
    Require(report.aborted == expectedAborted, "unexpected report aborted flag");
    Require(std::string_view(report.entryPoint) == expectedEntryPoint, "unexpected report entryPoint");
    Require(std::string_view(report.description) == expectedDescription, "unexpected report description");
}

void CheckNoReportRecorded() {
    AsanSlice3Report_nid_no_patch report{};
    Require(!AsanSlice3LastReport_nid_no_patch(&report), "unexpected report recorded on valid access");
}

void TestExperimentalValidAndZeroSize() {
    MappedPages pages(2);
    const std::uintptr_t rw = pages.PageAddress(0);
    AsanSlice3ResetReport_nid_no_patch();
    errno = 41;

    __asan_exp_load1(rw, 1);
    __asan_exp_load2(rw, 2);
    __asan_exp_load4(rw, 3);
    __asan_exp_load8(rw, 4);
    __asan_exp_load16(rw, 5);
    __asan_exp_loadN(rw, 64, 6);
    __asan_exp_load1_noabort(rw, 7);
    __asan_exp_load2_noabort(rw, 8);
    __asan_exp_load4_noabort(rw, 9);
    __asan_exp_load8_noabort(rw, 10);
    __asan_exp_load16_noabort(rw, 11);
    __asan_exp_loadN_noabort(rw, 64, 12);

    __asan_exp_store1(rw, 13);
    __asan_exp_store2(rw, 14);
    __asan_exp_store4(rw, 15);
    __asan_exp_store8(rw, 16);
    __asan_exp_store16(rw, 17);
    __asan_exp_storeN(rw, 64, 18);
    __asan_exp_store1_noabort(rw, 19);
    __asan_exp_store2_noabort(rw, 20);
    __asan_exp_store4_noabort(rw, 21);
    __asan_exp_store8_noabort(rw, 22);
    __asan_exp_store16_noabort(rw, 23);
    __asan_exp_storeN_noabort(rw, 64, 24);

    __asan_exp_loadN(0, 0, 25);
    __asan_exp_loadN_noabort(0, 0, 26);
    __asan_exp_storeN(0, 0, 27);
    __asan_exp_storeN_noabort(0, 0, 28);

    Require(errno == 41, "valid __asan_exp_* access clobbered errno");
    CheckNoReportRecorded();
}

void TestExperimentalReadOnlyPage() {
    MappedPages pages(1);
    pages.ProtectPage(0, true, false);
    const std::uintptr_t ro = pages.PageAddress(0);
    AsanSlice3ResetReport_nid_no_patch();
    errno = 52;

    __asan_exp_load1(ro, 1);
    __asan_exp_load2(ro, 2);
    __asan_exp_load4(ro, 3);
    __asan_exp_load8(ro, 4);
    __asan_exp_load16(ro, 5);
    __asan_exp_loadN(ro, 32, 6);
    __asan_exp_load1_noabort(ro, 7);
    __asan_exp_load2_noabort(ro, 8);
    __asan_exp_load4_noabort(ro, 9);
    __asan_exp_load8_noabort(ro, 10);
    __asan_exp_load16_noabort(ro, 11);
    __asan_exp_loadN_noabort(ro, 32, 12);
    Require(errno == 52, "read-only __asan_exp_load* clobbered errno");
    CheckNoReportRecorded();

    std::uint64_t seq = 0;
    ExpectGuestFault([&] { __asan_exp_store1(ro, 101); }, "__asan_exp_store1");
    CheckReportState(++seq, ro, 1, 101, true, true, true, "__asan_exp_store1", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_store2(ro, 102); }, "__asan_exp_store2");
    CheckReportState(++seq, ro, 2, 102, true, true, true, "__asan_exp_store2", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_store4(ro, 104); }, "__asan_exp_store4");
    CheckReportState(++seq, ro, 4, 104, true, true, true, "__asan_exp_store4", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_store8(ro, 108); }, "__asan_exp_store8");
    CheckReportState(++seq, ro, 8, 108, true, true, true, "__asan_exp_store8", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_store16(ro, 116); }, "__asan_exp_store16");
    CheckReportState(++seq, ro, 16, 116, true, true, true, "__asan_exp_store16", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_storeN(ro, 24, 124); }, "__asan_exp_storeN");
    CheckReportState(++seq, ro, 24, 124, true, true, true, "__asan_exp_storeN", "invalid-write");

    errno = 53;
    __asan_exp_store1_noabort(ro, 201);
    Require(errno == 53, "__asan_exp_store1_noabort clobbered errno");
    CheckReportState(++seq, ro, 1, 201, true, true, false, "__asan_exp_store1_noabort", "invalid-write");

    __asan_exp_store2_noabort(ro, 202);
    CheckReportState(++seq, ro, 2, 202, true, true, false, "__asan_exp_store2_noabort", "invalid-write");

    __asan_exp_store4_noabort(ro, 204);
    CheckReportState(++seq, ro, 4, 204, true, true, false, "__asan_exp_store4_noabort", "invalid-write");

    __asan_exp_store8_noabort(ro, 208);
    CheckReportState(++seq, ro, 8, 208, true, true, false, "__asan_exp_store8_noabort", "invalid-write");

    __asan_exp_store16_noabort(ro, 216);
    CheckReportState(++seq, ro, 16, 216, true, true, false, "__asan_exp_store16_noabort", "invalid-write");

    __asan_exp_storeN_noabort(ro, 24, 224);
    CheckReportState(++seq, ro, 24, 224, true, true, false, "__asan_exp_storeN_noabort", "invalid-write");
    Require(errno == 53, "__asan_exp_store*_noabort clobbered errno");
}

void TestExperimentalInaccessibleAndBoundary() {
    MappedPages pages(2);
    pages.ProtectPage(1, false, false);
    const std::uintptr_t inaccessible = pages.PageAddress(1);
    const std::uintptr_t straddle = pages.PageAddress(1) - 4;
    const std::uintptr_t wrapAddr = std::numeric_limits<std::uintptr_t>::max() - 3;

    AsanSlice3ResetReport_nid_no_patch();
    std::uint64_t seq = 0;

    ExpectGuestFault([&] { __asan_exp_load1(inaccessible, 301); }, "__asan_exp_load1");
    CheckReportState(++seq, inaccessible, 1, 301, false, true, true, "__asan_exp_load1", "invalid-read");

    ExpectGuestFault([&] { __asan_exp_load2(inaccessible, 302); }, "__asan_exp_load2");
    CheckReportState(++seq, inaccessible, 2, 302, false, true, true, "__asan_exp_load2", "invalid-read");

    ExpectGuestFault([&] { __asan_exp_load4(inaccessible, 304); }, "__asan_exp_load4");
    CheckReportState(++seq, inaccessible, 4, 304, false, true, true, "__asan_exp_load4", "invalid-read");

    ExpectGuestFault([&] { __asan_exp_load8(straddle, 308); }, "__asan_exp_load8");
    CheckReportState(++seq, straddle, 8, 308, false, true, true, "__asan_exp_load8", "invalid-read");

    ExpectGuestFault([&] { __asan_exp_load16(0, 316); }, "__asan_exp_load16");
    CheckReportState(++seq, 0, 16, 316, false, true, true, "__asan_exp_load16", "invalid-read");

    ExpectGuestFault([&] { __asan_exp_loadN(wrapAddr, 8, 324); }, "__asan_exp_loadN");
    CheckReportState(++seq, wrapAddr, 8, 324, false, true, true, "__asan_exp_loadN", "invalid-read");

    errno = 64;
    __asan_exp_load1_noabort(inaccessible, 401);
    CheckReportState(++seq, inaccessible, 1, 401, false, true, false, "__asan_exp_load1_noabort", "invalid-read");

    __asan_exp_load2_noabort(inaccessible, 402);
    CheckReportState(++seq, inaccessible, 2, 402, false, true, false, "__asan_exp_load2_noabort", "invalid-read");

    __asan_exp_load4_noabort(inaccessible, 404);
    CheckReportState(++seq, inaccessible, 4, 404, false, true, false, "__asan_exp_load4_noabort", "invalid-read");

    __asan_exp_load8_noabort(straddle, 408);
    CheckReportState(++seq, straddle, 8, 408, false, true, false, "__asan_exp_load8_noabort", "invalid-read");

    __asan_exp_load16_noabort(0, 416);
    CheckReportState(++seq, 0, 16, 416, false, true, false, "__asan_exp_load16_noabort", "invalid-read");

    __asan_exp_loadN_noabort(wrapAddr, 8, 424);
    CheckReportState(++seq, wrapAddr, 8, 424, false, true, false, "__asan_exp_loadN_noabort", "invalid-read");
    Require(errno == 64, "__asan_exp_load*_noabort clobbered errno");

    ExpectGuestFault([&] { __asan_exp_store8(straddle, 508); }, "__asan_exp_store8");
    CheckReportState(++seq, straddle, 8, 508, true, true, true, "__asan_exp_store8", "invalid-write");

    ExpectGuestFault([&] { __asan_exp_storeN(wrapAddr, 8, 524); }, "__asan_exp_storeN");
    CheckReportState(++seq, wrapAddr, 8, 524, true, true, true, "__asan_exp_storeN", "invalid-write");

    constexpr std::size_t HugeOneTiB = std::size_t{1} << 40;
    constexpr std::size_t HugeSixtyFourGiB = std::size_t{1} << 36;
    const auto hugeStart = std::chrono::steady_clock::now();
    __asan_exp_loadN_noabort(inaccessible, HugeOneTiB, 525);
    CheckReportState(++seq, inaccessible, HugeOneTiB, 525, false, true, false, "__asan_exp_loadN_noabort", "invalid-read");
    ExpectGuestFault([&] { __asan_exp_loadN(inaccessible, HugeSixtyFourGiB, 526); }, "__asan_exp_loadN");
    CheckReportState(++seq, inaccessible, HugeSixtyFourGiB, 526, false, true, true, "__asan_exp_loadN", "invalid-read");
    const auto hugeElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - hugeStart).count();
    Require(hugeElapsedMs < 500, "huge inaccessible range check took too long");
}

void NoopReadTrapResolver(std::uintptr_t, std::uintptr_t) {}

#ifdef _WIN32
struct ReadTrapPages {
    static constexpr std::size_t BlockBytes = 65536;
    std::uint8_t* base{nullptr};
    std::size_t size{BlockBytes};

    explicit ReadTrapPages(std::size_t) {
        base = static_cast<std::uint8_t*>(GuestArena::GuestArenaAllocate_nid_postfix(size, BlockBytes));
        Require(base != nullptr, "GuestArenaAllocate failed");
        GuestArena::GuestArenaCommit_nid_postfix(base, size, PAGE_READWRITE, size);
        std::memset(base, 0x5a, size);
    }

    ~ReadTrapPages() {
        if (base == nullptr) return;
        GuestArena::GuestArenaReset_nid_postfix(base, size);
        GuestArena::GuestArenaRelease_nid_postfix(base, size);
    }

    void ProtectPage(std::size_t pageIndex, bool readable, bool writable) {
        const std::size_t page = PageSize();
        std::uint8_t* target = base + pageIndex * page;
        DWORD protection = PAGE_NOACCESS;
        if (readable && writable) {
            protection = PAGE_READWRITE;
        } else if (readable) {
            protection = PAGE_READONLY;
        }
        DWORD oldProtection = 0;
        Require(VirtualProtect(target, page, protection, &oldProtection) != 0, "VirtualProtect failed");
    }

    std::uintptr_t PageAddress(std::size_t pageIndex) const {
        return reinterpret_cast<std::uintptr_t>(base + pageIndex * PageSize());
    }
};
#else
using ReadTrapPages = MappedPages;
#endif

void TestExperimentalArmedReadTraps() {
#ifndef _WIN32
    if (!GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) return;
#endif
    if (!GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(NoopReadTrapResolver)) return;

    const std::size_t page = PageSize();
    ReadTrapPages pages(3);
    pages.ProtectPage(2, false, false);

    std::uint8_t* trappedPage = pages.base + page;
    const std::uintptr_t trappedAddr = pages.PageAddress(1);
    const std::uintptr_t inaccessibleAddr = pages.PageAddress(2);
    const std::uintptr_t straddleReadableToTrapped = trappedAddr - 4;
    const std::uintptr_t straddleTrappedToInaccessible = inaccessibleAddr - 4;

#ifndef _WIN32
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(trappedPage, page);
    const bool covered = GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(trappedAddr, page);
    if (!covered) {
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(trappedPage, page);
        Require(false, "expected GuestWriteWatchCovers_nid_postfix to cover registered page");
    }
#endif

    const bool armed = GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trappedAddr, page);
    if (!armed) {
#ifndef _WIN32
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(trappedPage, page);
#endif
        Require(false, "expected GuestWriteWatchTrapReads_nid_postfix to arm read trap");
    }

    try {
        Require(!GuestReadable_nid_no_patch(trappedPage, 1), "expected armed read-trap page to appear non-readable to GuestReadable");

        AsanSlice3ResetReport_nid_no_patch();
        errno = 88;
        __asan_exp_load1(trappedAddr, 1);
        __asan_exp_load2(trappedAddr, 2);
        __asan_exp_load4(trappedAddr, 3);
        __asan_exp_load8(trappedAddr, 4);
        __asan_exp_load16(trappedAddr, 5);
        __asan_exp_loadN(trappedAddr, page, 6);
        __asan_exp_load1_noabort(trappedAddr, 7);
        __asan_exp_load2_noabort(trappedAddr, 8);
        __asan_exp_load4_noabort(trappedAddr, 9);
        __asan_exp_load8_noabort(trappedAddr, 10);
        __asan_exp_load16_noabort(trappedAddr, 11);
        __asan_exp_loadN_noabort(trappedAddr, page, 12);

        __asan_exp_load8(straddleReadableToTrapped, 13);
        __asan_exp_loadN(straddleReadableToTrapped, page + 4, 14);
        __asan_exp_loadN_noabort(straddleReadableToTrapped, page + 4, 15);

        __asan_exp_store1(trappedAddr, 16);
        __asan_exp_store8(straddleReadableToTrapped, 17);
        __asan_exp_storeN(trappedAddr, page, 18);

        Require(errno == 88, "armed read-trap access check clobbered errno");
        CheckNoReportRecorded();

        ExpectGuestFault([&] { __asan_exp_load8(straddleTrappedToInaccessible, 19); }, "__asan_exp_load8");
        CheckReportState(1, straddleTrappedToInaccessible, 8, 19, false, true, true, "__asan_exp_load8", "invalid-read");

        __asan_exp_loadN_noabort(straddleTrappedToInaccessible, 16, 20);
        CheckReportState(2, straddleTrappedToInaccessible, 16, 20, false, true, false, "__asan_exp_loadN_noabort", "invalid-read");

        constexpr std::size_t HugeOneTiB = std::size_t{1} << 40;
        constexpr std::size_t HugeSixtyFourGiB = std::size_t{1} << 36;
        const auto hugeStart = std::chrono::steady_clock::now();
        __asan_exp_loadN_noabort(inaccessibleAddr, HugeOneTiB, 21);
        ExpectGuestFault([&] { __asan_exp_loadN(inaccessibleAddr, HugeSixtyFourGiB, 22); }, "__asan_exp_loadN");
        const auto hugeElapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - hugeStart).count();
        Require(hugeElapsedMs < 500, "huge inaccessible range check took too long under armed read traps");
        CheckReportState(4, inaccessibleAddr, HugeSixtyFourGiB, 22, false, true, true, "__asan_exp_loadN", "invalid-read");

        AsanSlice3ResetReport_nid_no_patch();
        std::atomic<bool> stop{false};
        std::thread toggler([&] {
            while (!stop.load(std::memory_order_acquire)) {
                GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, page);
                GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(trappedAddr, page);
            }
        });
        try {
            for (int iteration = 0; iteration < 500; ++iteration) {
                __asan_exp_load1(trappedAddr, 31);
                __asan_exp_load8(straddleReadableToTrapped, 32);
                __asan_exp_loadN_noabort(trappedAddr, page, 33);
            }
        } catch (...) {
            stop.store(true, std::memory_order_release);
            toggler.join();
            throw;
        }
        stop.store(true, std::memory_order_release);
        toggler.join();
        CheckNoReportRecorded();
    } catch (...) {
        GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, page);
#ifndef _WIN32
        GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(trappedPage, page);
#endif
        throw;
    }

    GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(trappedAddr, page);
#ifndef _WIN32
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(trappedPage, page);
#endif
}

void TestLastReportOutputValidation() {
    MappedPages pages(2);
    pages.ProtectPage(0, true, false);
    pages.ProtectPage(1, false, false);

    AsanSlice3ResetReport_nid_no_patch();
    __asan_report_load4_noabort(0x5004);

    Require(!AsanSlice3LastReport_nid_no_patch(nullptr), "expected null output pointer to return false");

    auto* readOnlyOut = reinterpret_cast<AsanSlice3Report_nid_no_patch*>(pages.PageAddress(0));
    auto* inaccessibleOut = reinterpret_cast<AsanSlice3Report_nid_no_patch*>(pages.PageAddress(1));
    ExpectGuestFault([&] { static_cast<void>(AsanSlice3LastReport_nid_no_patch(readOnlyOut)); }, "AsanSlice3LastReport_nid_no_patch");
    ExpectGuestFault([&] { static_cast<void>(AsanSlice3LastReport_nid_no_patch(inaccessibleOut)); }, "AsanSlice3LastReport_nid_no_patch");
}

void TestReportEntryPoints() {
    AsanSlice3ResetReport_nid_no_patch();
    std::uint64_t seq = 0;

    ExpectGuestFault([] { __asan_report_load1(0x1001); }, "__asan_report_load1");
    CheckReportState(++seq, 0x1001, 1, 0, false, false, true, "__asan_report_load1", "reported-read");

    ExpectGuestFault([] { __asan_report_load2(0x1002); }, "__asan_report_load2");
    CheckReportState(++seq, 0x1002, 2, 0, false, false, true, "__asan_report_load2", "reported-read");

    ExpectGuestFault([] { __asan_report_load4(0x1004); }, "__asan_report_load4");
    CheckReportState(++seq, 0x1004, 4, 0, false, false, true, "__asan_report_load4", "reported-read");

    ExpectGuestFault([] { __asan_report_load8(0x1008); }, "__asan_report_load8");
    CheckReportState(++seq, 0x1008, 8, 0, false, false, true, "__asan_report_load8", "reported-read");

    ExpectGuestFault([] { __asan_report_load16(0x1010); }, "__asan_report_load16");
    CheckReportState(++seq, 0x1010, 16, 0, false, false, true, "__asan_report_load16", "reported-read");

    ExpectGuestFault([] { __asan_report_load_n(0x1020, 48); }, "__asan_report_load_n");
    CheckReportState(++seq, 0x1020, 48, 0, false, false, true, "__asan_report_load_n", "reported-read");

    errno = 91;
    __asan_report_load1_noabort(0x2001);
    CheckReportState(++seq, 0x2001, 1, 0, false, false, false, "__asan_report_load1_noabort", "reported-read");

    __asan_report_load2_noabort(0x2002);
    CheckReportState(++seq, 0x2002, 2, 0, false, false, false, "__asan_report_load2_noabort", "reported-read");

    __asan_report_load4_noabort(0x2004);
    CheckReportState(++seq, 0x2004, 4, 0, false, false, false, "__asan_report_load4_noabort", "reported-read");

    __asan_report_load8_noabort(0x2008);
    CheckReportState(++seq, 0x2008, 8, 0, false, false, false, "__asan_report_load8_noabort", "reported-read");

    __asan_report_load16_noabort(0x2010);
    CheckReportState(++seq, 0x2010, 16, 0, false, false, false, "__asan_report_load16_noabort", "reported-read");

    __asan_report_load_n_noabort(0x2020, 64);
    CheckReportState(++seq, 0x2020, 64, 0, false, false, false, "__asan_report_load_n_noabort", "reported-read");
    Require(errno == 91, "__asan_report_load*_noabort clobbered errno");

    ExpectGuestFault([] { __asan_report_store1(0x3001); }, "__asan_report_store1");
    CheckReportState(++seq, 0x3001, 1, 0, true, false, true, "__asan_report_store1", "reported-write");

    ExpectGuestFault([] { __asan_report_store2(0x3002); }, "__asan_report_store2");
    CheckReportState(++seq, 0x3002, 2, 0, true, false, true, "__asan_report_store2", "reported-write");

    ExpectGuestFault([] { __asan_report_store4(0x3004); }, "__asan_report_store4");
    CheckReportState(++seq, 0x3004, 4, 0, true, false, true, "__asan_report_store4", "reported-write");

    ExpectGuestFault([] { __asan_report_store8(0x3008); }, "__asan_report_store8");
    CheckReportState(++seq, 0x3008, 8, 0, true, false, true, "__asan_report_store8", "reported-write");

    ExpectGuestFault([] { __asan_report_store16(0x3010); }, "__asan_report_store16");
    CheckReportState(++seq, 0x3010, 16, 0, true, false, true, "__asan_report_store16", "reported-write");

    ExpectGuestFault([] { __asan_report_store_n(0x3020, 96); }, "__asan_report_store_n");
    CheckReportState(++seq, 0x3020, 96, 0, true, false, true, "__asan_report_store_n", "reported-write");

    errno = 92;
    __asan_report_store1_noabort(0x4001);
    CheckReportState(++seq, 0x4001, 1, 0, true, false, false, "__asan_report_store1_noabort", "reported-write");

    __asan_report_store2_noabort(0x4002);
    CheckReportState(++seq, 0x4002, 2, 0, true, false, false, "__asan_report_store2_noabort", "reported-write");

    __asan_report_store4_noabort(0x4004);
    CheckReportState(++seq, 0x4004, 4, 0, true, false, false, "__asan_report_store4_noabort", "reported-write");

    __asan_report_store8_noabort(0x4008);
    CheckReportState(++seq, 0x4008, 8, 0, true, false, false, "__asan_report_store8_noabort", "reported-write");

    __asan_report_store16_noabort(0x4010);
    CheckReportState(++seq, 0x4010, 16, 0, true, false, false, "__asan_report_store16_noabort", "reported-write");

    __asan_report_store_n_noabort(0x4020, 128);
    CheckReportState(++seq, 0x4020, 128, 0, true, false, false, "__asan_report_store_n_noabort", "reported-write");
    Require(errno == 92, "__asan_report_store*_noabort clobbered errno");
}

void TestUntouchedExportsRemainStubs() {
    ExpectNotImplemented([] { __asan_init(); });
    ExpectNotImplemented([] { __asan_load1(); });
    ExpectNotImplemented([] { __asan_store1(); });
    ExpectNotImplemented([] { __asan_malloc(); });
    ExpectNotImplemented([] { __asan_report_exp_load1(); });
    ExpectNotImplemented([] { __asan_report_present(); });
}

}

int main() {
    TestExperimentalValidAndZeroSize();
    TestExperimentalReadOnlyPage();
    TestExperimentalInaccessibleAndBoundary();
    TestExperimentalArmedReadTraps();
    TestLastReportOutputValidation();
    TestReportEntryPoints();
    TestUntouchedExportsRemainStubs();
    return 0;
}
