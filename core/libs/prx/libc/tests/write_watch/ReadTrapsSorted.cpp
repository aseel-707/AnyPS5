#if defined(__linux__)
#include "prx/libc/src/GuestWriteWatch.cpp"
#elif defined(_WIN32)
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include <windows.h>
#else
#error ReadTrapsSorted covers the Linux and Windows read traps
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace GuestWriteWatch;

namespace {

using Intervals = std::vector<std::pair<std::uintptr_t, std::uintptr_t>>;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void RecordInterval(void* context, std::uintptr_t begin, std::uintptr_t end) {
    static_cast<Intervals*>(context)->emplace_back(begin, end);
}

Intervals QueryTrapped(std::uintptr_t address, std::size_t bytes) {
    Intervals result;
    GuestWriteWatchReadTraps_nid_postfix(address, bytes, &RecordInterval, &result);
    return result;
}

#if defined(__linux__) && defined(APS5_LINUX_READ_TRAPS)
struct TestTrap {
    std::uintptr_t begin;
    std::uintptr_t end;
    std::uintptr_t first;
    std::uintptr_t last;
    std::uintptr_t maxLast;
    std::vector<std::uint8_t> open;
};

Intervals CollectSorted(const std::vector<TestTrap>& traps, std::uintptr_t begin, std::uintptr_t end) {
    Intervals intervals;
    CollectTrappedIntervals(traps, PageBytes, begin, end, intervals);
    if (intervals.empty()) return intervals;
    std::sort(intervals.begin(), intervals.end());
    Intervals runs;
    for (const auto& [runBegin, runEnd] : intervals) {
        if (!runs.empty() && runBegin <= runs.back().second) {
            runs.back().second = std::max(runs.back().second, runEnd);
        } else {
            runs.emplace_back(runBegin, runEnd);
        }
    }
    return runs;
}

void VerifyInvariants(const std::vector<TestTrap>& traps) {
    std::uintptr_t running = 0;
    for (std::size_t i = 0; i < traps.size(); ++i) {
        if (i > 0) Require(!TrapBefore(traps[i], traps[i - 1]), "traps are not sorted by address");
        running = std::max(running, traps[i].last);
        Require(traps[i].maxLast == running, "prefix maxLast invariant violated");
    }
}

void CheckSortedLookupDirect() {
    constexpr std::size_t TrapCount = 1024;
    constexpr std::uintptr_t Base = 0x10000000ULL;
    constexpr std::uintptr_t Stride = 4 * PageBytes;

    std::vector<TestTrap> traps;
    for (std::size_t k = 0; k < TrapCount; ++k) {
        const std::size_t slot = (k * 733) % TrapCount;
        const std::uintptr_t first = Base + slot * Stride;
        const std::size_t pages = (slot % 3 == 0) ? 2 : 1;
        const std::uintptr_t last = first + pages * PageBytes;
        InsertSortedTrap(traps, TestTrap{first, last, first, last, last, std::vector<std::uint8_t>(pages, 0)});
    }
    Require(traps.size() == TrapCount, "expected all traps to be inserted");
    VerifyInvariants(traps);

    Require(CollectSorted(traps, Base, Base).empty(), "empty range returned traps");
    Require(CollectSorted(traps, Base + PageBytes, Base).empty(), "inverted range returned traps");
    Require(CollectSorted(traps, Base - 2 * PageBytes, Base).empty(), "range before all traps returned traps");
    Require(CollectSorted(traps, Base + TrapCount * Stride, Base + (TrapCount + 4) * Stride).empty(), "range after all traps returned traps");

    for (std::size_t slot = 0; slot < TrapCount; ++slot) {
        const std::uintptr_t first = Base + slot * Stride;
        const std::size_t pages = (slot % 3 == 0) ? 2 : 1;
        const std::uintptr_t last = first + pages * PageBytes;

        const auto exact = CollectSorted(traps, first, last);
        Require(exact.size() == 1 && exact[0].first == first && exact[0].second == last, "exact trap query missed");

        const auto interior = CollectSorted(traps, first + 13, first + 25);
        Require(interior.size() == 1 && interior[0].first == first && interior[0].second == first + PageBytes, "interior sub-page query missed");

        Require(CollectSorted(traps, first - PageBytes, first).empty(), "adjacent-before boundary falsely hit");

        const auto startEdge = CollectSorted(traps, first - 17, first + 1);
        Require(startEdge.size() == 1 && startEdge[0].first == first && startEdge[0].second == first + PageBytes, "1-byte start overlap missed");

        Require(CollectSorted(traps, last, last + PageBytes).empty(), "adjacent-after boundary falsely hit");

        const auto endEdge = CollectSorted(traps, last - 1, last + 17);
        Require(endEdge.size() == 1 && endEdge[0].first == last - PageBytes && endEdge[0].second == last, "1-byte end overlap missed");

        const std::uintptr_t gapBegin = last;
        const std::uintptr_t gapEnd = Base + (slot + 1) * Stride;
        Require(CollectSorted(traps, gapBegin, gapEnd).empty(), "gap between traps falsely hit");
    }

    const std::uintptr_t spanBegin = Base + 10 * Stride + 5;
    const std::uintptr_t spanEnd = Base + 14 * Stride + 1;
    const auto span = CollectSorted(traps, spanBegin, spanEnd);
    Require(span.size() == 5, "multi-trap span returned wrong interval count");
    Require(span[0].first == Base + 10 * Stride && span[0].second == Base + 10 * Stride + PageBytes, "first span interval wrong");
    Require(span[4].first == Base + 14 * Stride && span[4].second == Base + 14 * Stride + PageBytes, "last span interval wrong");

    const std::size_t openSlot = 12;
    traps[openSlot].open[0] = 1;
    const auto partialOpen = CollectSorted(traps, traps[openSlot].first, traps[openSlot].last);
    Require(partialOpen.size() == 1 && partialOpen[0].first == traps[openSlot].first + PageBytes && partialOpen[0].second == traps[openSlot].last, "partially open trap reported wrong page");
    traps[openSlot].open[0] = 0;

    const std::uintptr_t wideFirst = Base + 20 * Stride;
    const std::uintptr_t wideLast = Base + 120 * Stride;
    const std::size_t widePages = (wideLast - wideFirst) / PageBytes;
    InsertSortedTrap(traps, TestTrap{wideFirst, wideLast, wideFirst, wideLast, wideLast, std::vector<std::uint8_t>(widePages, 0)});
    VerifyInvariants(traps);

    const std::uintptr_t tailQueryBegin = Base + 115 * Stride + 2 * PageBytes;
    const std::uintptr_t tailQueryEnd = tailQueryBegin + PageBytes;
    const auto wideHit = CollectSorted(traps, tailQueryBegin, tailQueryEnd);
    Require(wideHit.size() == 1 && wideHit[0].first == tailQueryBegin && wideHit[0].second == tailQueryEnd, "nested wide trap was missed near its tail");

    const auto wideIt = std::find_if(traps.begin(), traps.end(), [&](const TestTrap& trap) { return trap.first == wideFirst && trap.last == wideLast; });
    Require(wideIt != traps.end(), "wide trap not found for removal");
    const auto wideIndex = static_cast<std::size_t>(wideIt - traps.begin());
    traps.erase(wideIt);
    UpdateMaxLastFrom(traps, wideIndex);
    VerifyInvariants(traps);
    Require(CollectSorted(traps, tailQueryBegin, tailQueryEnd).empty(), "removed wide trap still reported");

    const auto toMax = CollectSorted(traps, Base + (TrapCount - 2) * Stride, std::numeric_limits<std::uintptr_t>::max());
    Require(toMax.size() == 2, "query up to UINTPTR_MAX returned wrong count");
    Require(CollectSorted(traps, std::numeric_limits<std::uintptr_t>::max() - 16, std::numeric_limits<std::uintptr_t>::max()).empty(), "query near UINTPTR_MAX falsely hit");

    const std::uintptr_t topLast = std::numeric_limits<std::uintptr_t>::max() & ~(PageBytes - 1);
    const std::uintptr_t topFirst = topLast - PageBytes;
    InsertSortedTrap(traps, TestTrap{topFirst, topLast, topFirst, topLast, topLast, std::vector<std::uint8_t>(1, 0)});
    VerifyInvariants(traps);
    const auto topHit = CollectSorted(traps, topLast - 1, std::numeric_limits<std::uintptr_t>::max());
    Require(topHit.size() == 1 && topHit[0].first == topFirst && topHit[0].second == topLast, "highest-address trap missed near UINTPTR_MAX");
    traps.pop_back();
    VerifyInvariants(traps);

    for (std::size_t step = 0; step < 3; ++step) {
        const std::size_t removeIdx = step == 0 ? 0 : step == 1 ? traps.size() / 2 : traps.size() - 2;
        const std::uintptr_t removedFirst = traps[removeIdx].first;
        const std::uintptr_t removedLast = traps[removeIdx].last;
        traps.erase(traps.begin() + static_cast<std::ptrdiff_t>(removeIdx));
        UpdateMaxLastFrom(traps, removeIdx);
        VerifyInvariants(traps);
        Require(CollectSorted(traps, removedFirst, removedLast).empty(), "erased trap still reported");
    }

    for (std::size_t round = 0; round < 10; ++round) {
        for (std::size_t slot = 1; slot + 1 < TrapCount; slot += 3) {
            const std::uintptr_t addr = Base + slot * Stride + 2 * PageBytes;
            Require(CollectSorted(traps, addr, addr + PageBytes).empty(), "repeated gap query falsely hit");
        }
    }
}
#endif

std::atomic<unsigned> g_resolved{0};

void Resolve(std::uintptr_t begin, std::uintptr_t end) {
    std::memset(reinterpret_cast<void*>(begin), 0xab, end - begin);
    g_resolved.fetch_add(1, std::memory_order_acq_rel);
}

#if defined(__linux__)
void CheckEndToEndLinux() {
    if (!GuestWriteWatchAvailable_nid_postfix()) return;
    Require(GuestWriteWatchSetReadTrapResolver_nid_postfix(&Resolve), "cannot set read trap resolver");
    const std::size_t page = static_cast<std::size_t>(::getpagesize());
    constexpr std::size_t TrapCount = 128;
    const std::size_t totalPages = TrapCount * 4;
    const std::size_t totalBytes = totalPages * page;
    void* mapped = ::mmap(nullptr, totalBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapped != MAP_FAILED, "cannot map test region");
    auto* base = static_cast<std::uint8_t*>(mapped);
    std::memset(base, 0x11, totalBytes);
    GuestWriteWatchRegister_nid_postfix(base, totalBytes);
    const auto baseAddr = reinterpret_cast<std::uintptr_t>(base);
    Require(GuestWriteWatchCovers_nid_postfix(baseAddr, totalBytes), "test region is not watched");

    for (std::size_t k = 0; k < TrapCount; ++k) {
        const std::size_t slot = (k * 43) % TrapCount;
        const std::uintptr_t addr = baseAddr + (slot * 4 + 1) * page;
        Require(GuestWriteWatchTrapReads_nid_postfix(addr, page), "failed to trap page");
    }

    Require(QueryTrapped(baseAddr, 0).empty(), "empty range returned traps");
    Require(QueryTrapped(baseAddr, page).empty(), "leading untrapped page hit");
    Require(QueryTrapped(baseAddr + (TrapCount * 4 - 1) * page, page).empty(), "trailing untrapped page hit");

    for (std::size_t slot = 0; slot < TrapCount; ++slot) {
        const std::uintptr_t first = baseAddr + (slot * 4 + 1) * page;
        const std::uintptr_t last = first + page;
        const auto hit = QueryTrapped(first, page);
        Require(hit.size() == 1 && hit[0].first == first && hit[0].second == last, "end-to-end exact hit missed");
        Require(QueryTrapped(first - page, page).empty(), "end-to-end before boundary falsely hit");
        const auto startEdge = QueryTrapped(first - 1, 2);
        Require(startEdge.size() == 1 && startEdge[0].first == first && startEdge[0].second == last, "end-to-end start overlap missed");
        Require(QueryTrapped(last, page).empty(), "end-to-end after boundary falsely hit");
        const auto endEdge = QueryTrapped(last - 1, 2);
        Require(endEdge.size() == 1 && endEdge[0].first == first && endEdge[0].second == last, "end-to-end end overlap missed");
    }

    const auto overflowGuarded = QueryTrapped(baseAddr + page, std::numeric_limits<std::size_t>::max());
    Require(overflowGuarded.empty(), "overflowing range was not ignored");

    const auto toMax = QueryTrapped(baseAddr + ((TrapCount - 2) * 4 + 1) * page, std::numeric_limits<std::uintptr_t>::max() - (baseAddr + ((TrapCount - 2) * 4 + 1) * page));
    Require(toMax.size() == 2, "range up to UINTPTR_MAX returned wrong count");

    for (std::size_t k = 0; k < TrapCount; ++k) {
        const std::size_t slot = (k * 29) % TrapCount;
        const std::uintptr_t addr = baseAddr + (slot * 4 + 1) * page;
        GuestWriteWatchReleaseReads_nid_postfix(addr, page);
        Require(QueryTrapped(addr, page).empty(), "released trap still reported");
    }

    GuestWriteWatchUnregister_nid_postfix(base, totalBytes);
    ::munmap(base, totalBytes);
}
#elif defined(_WIN32)
void CheckEndToEndWindows() {
    Require(GuestWriteWatchSetReadTrapResolver_nid_postfix(&Resolve), "cannot set read trap resolver");
    constexpr std::size_t Page = 4096;
    constexpr std::size_t Block = 65536;
    constexpr std::size_t TrapCount = 128;
    const std::size_t totalBytes = TrapCount * 4 * Page;
    auto* base = static_cast<std::uint8_t*>(GuestArena::GuestArenaAllocate_nid_postfix(totalBytes, Block));
    Require(base != nullptr, "cannot reserve guest memory");
    GuestArena::GuestArenaCommit_nid_postfix(base, totalBytes, PAGE_READWRITE, totalBytes);
    std::memset(base, 0x11, totalBytes);
    const auto baseAddr = reinterpret_cast<std::uintptr_t>(base);

    for (std::size_t k = 0; k < TrapCount; ++k) {
        const std::size_t slot = (k * 43) % TrapCount;
        const std::uintptr_t addr = baseAddr + (slot * 4 + 1) * Page;
        Require(GuestWriteWatchTrapReads_nid_postfix(addr, Page), "failed to trap page");
    }

    Require(QueryTrapped(baseAddr, 0).empty(), "empty range returned traps");
    Require(QueryTrapped(baseAddr, Page).empty(), "leading untrapped page hit");
    Require(QueryTrapped(baseAddr + (TrapCount * 4 - 1) * Page, Page).empty(), "trailing untrapped page hit");

    for (std::size_t slot = 0; slot < TrapCount; ++slot) {
        const std::uintptr_t first = baseAddr + (slot * 4 + 1) * Page;
        const std::uintptr_t last = first + Page;
        const auto hit = QueryTrapped(first, Page);
        Require(hit.size() == 1 && hit[0].first == first && hit[0].second == last, "end-to-end exact hit missed");
        Require(QueryTrapped(first - Page, Page).empty(), "end-to-end before boundary falsely hit");
        const auto startEdge = QueryTrapped(first - 1, 2);
        Require(startEdge.size() == 1 && startEdge[0].first == first && startEdge[0].second == last, "end-to-end start overlap missed");
        Require(QueryTrapped(last, Page).empty(), "end-to-end after boundary falsely hit");
        const auto endEdge = QueryTrapped(last - 1, 2);
        Require(endEdge.size() == 1 && endEdge[0].first == first && endEdge[0].second == last, "end-to-end end overlap missed");
    }

    const auto overflowGuarded = QueryTrapped(baseAddr + Page, std::numeric_limits<std::size_t>::max());
    Require(overflowGuarded.empty(), "overflowing range was not ignored");

    const auto toMax = QueryTrapped(baseAddr + ((TrapCount - 2) * 4 + 1) * Page, std::numeric_limits<std::uintptr_t>::max() - (baseAddr + ((TrapCount - 2) * 4 + 1) * Page));
    Require(toMax.size() == 2, "range up to UINTPTR_MAX returned wrong count");

    for (std::size_t k = 0; k < TrapCount; ++k) {
        const std::size_t slot = (k * 29) % TrapCount;
        const std::uintptr_t addr = baseAddr + (slot * 4 + 1) * Page;
        GuestWriteWatchReleaseReads_nid_postfix(addr, Page);
        Require(QueryTrapped(addr, Page).empty(), "released trap still reported");
    }

    GuestArena::GuestArenaReset_nid_postfix(base, totalBytes);
    GuestArena::GuestArenaRelease_nid_postfix(base, totalBytes);
}
#endif

}

int main() {
    try {
#if defined(__linux__)
#if defined(APS5_LINUX_READ_TRAPS)
        CheckSortedLookupDirect();
#endif
        CheckEndToEndLinux();
#elif defined(_WIN32)
        CheckEndToEndWindows();
#endif
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
