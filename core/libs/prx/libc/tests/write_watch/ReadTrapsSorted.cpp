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
#include <thread>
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
    pid_t owner;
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
        InsertSortedTrap(traps, TestTrap{first, last, first, last, last, 0, std::vector<std::uint8_t>(pages, 0)});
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
    InsertSortedTrap(traps, TestTrap{wideFirst, wideLast, wideFirst, wideLast, wideLast, 0, std::vector<std::uint8_t>(widePages, 0)});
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
    InsertSortedTrap(traps, TestTrap{topFirst, topLast, topFirst, topLast, topLast, 0, std::vector<std::uint8_t>(1, 0)});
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

void VerifyHostWriteInvariants(const std::vector<HostWrite>& writes) {
    std::uintptr_t running = 0;
    for (std::size_t i = 0; i < writes.size(); ++i) {
        Require(writes[i].count > 0, "host write count must stay positive");
        if (i > 0) {
            Require(writes[i - 1].first < writes[i].first || (writes[i - 1].first == writes[i].first && writes[i - 1].last < writes[i].last), "host writes are not strictly sorted");
        }
        running = std::max(running, writes[i].last);
        Require(writes[i].maxLast == running, "host write prefix maxLast invariant violated");
    }
}

void CheckHelpersAndHostWritesDirect() {
    constexpr std::size_t Count = 512;
    constexpr std::uintptr_t Base = 0x20000000ULL;
    constexpr std::uintptr_t Stride = 4 * PageBytes;

    std::vector<TestTrap> traps;
    for (std::size_t k = 0; k < Count; ++k) {
        const std::size_t slot = (k * 353) % Count;
        const std::uintptr_t first = Base + slot * Stride;
        const std::uintptr_t last = first + 2 * PageBytes;
        const std::uintptr_t begin = first + 16;
        const std::uintptr_t end = last - 32;
        InsertSortedTrap(traps, TestTrap{begin, end, first, last, last, 0, std::vector<std::uint8_t>(2, 0)});
    }
    VerifyInvariants(traps);

    const std::uintptr_t dupFirst = Base + 10 * Stride;
    const std::uintptr_t dupLast = dupFirst + 2 * PageBytes;
    InsertSortedTrap(traps, TestTrap{dupFirst + 16, dupLast - 32, dupFirst, dupLast, dupLast, 42, std::vector<std::uint8_t>(2, 0)});
    VerifyInvariants(traps);
    const auto foundUnowned = FindUnownedTrap(traps, dupFirst, dupLast, dupFirst + 16, dupLast - 32);
    Require(foundUnowned != traps.end() && foundUnowned->owner == 0, "FindUnownedTrap missed unowned duplicate");
    Require(FindUnownedTrap(traps, dupFirst, dupLast, dupFirst + 17, dupLast - 32) == traps.end(), "FindUnownedTrap matched wrong begin");

    const std::uintptr_t wideFirst = Base + 5 * Stride;
    const std::uintptr_t wideLast = Base + 200 * Stride;
    InsertSortedTrap(traps, TestTrap{wideFirst, wideLast, wideFirst, wideLast, wideLast, 0, std::vector<std::uint8_t>((wideLast - wideFirst) / PageBytes, 0)});
    VerifyInvariants(traps);

    std::size_t coveringCount = 0;
    const std::uintptr_t queryPage = Base + 150 * Stride + PageBytes;
    ForEachCoveringPage(traps, queryPage, [&](TestTrap& trap) {
        ++coveringCount;
        trap.open[(queryPage - trap.first) / PageBytes] = 1;
        return false;
    });
    Require(coveringCount == 2, "ForEachCoveringPage did not visit both nested wide and slot traps");

    std::size_t openCount = 0;
    ForEachCoveringPage(const_cast<const std::vector<TestTrap>&>(traps), queryPage, [&](const TestTrap& trap) {
        if (trap.open[(queryPage - trap.first) / PageBytes] == 1) ++openCount;
        return false;
    });
    Require(openCount == 2, "const ForEachCoveringPage did not observe updated open flags");

    const std::uintptr_t topPage = std::numeric_limits<std::uintptr_t>::max() & ~(PageBytes - 1);
    const std::uintptr_t topFirst = topPage - PageBytes;
    InsertSortedTrap(traps, TestTrap{topFirst, topPage, topFirst, topPage, topPage, 0, std::vector<std::uint8_t>(1, 0)});
    VerifyInvariants(traps);
    Require(ForEachCoveringPage(const_cast<const std::vector<TestTrap>&>(traps), topFirst, [](const TestTrap&) { return true; }), "ForEachCoveringPage missed near-UINTPTR_MAX page");
    Require(!ForEachCoveringPage(const_cast<const std::vector<TestTrap>&>(traps), topPage, [](const TestTrap&) { return true; }), "ForEachCoveringPage falsely hit past-end topPage");

    std::vector<HostWrite> writes;
    for (std::size_t k = 0; k < Count; ++k) {
        const std::size_t slot = (k * 257) % Count;
        const std::uintptr_t first = Base + slot * Stride;
        const std::uintptr_t last = first + ((slot % 4 == 0) ? 3 : 1) * PageBytes;
        InsertHostWrite(writes, first, last);
    }
    VerifyHostWriteInvariants(writes);
    Require(writes.size() == Count, "expected all distinct host writes");

    const std::uintptr_t nestedFirst = Base + 20 * Stride;
    const std::uintptr_t nestedLast = nestedFirst + 3 * PageBytes;
    InsertHostWrite(writes, nestedFirst, nestedLast);
    InsertHostWrite(writes, nestedFirst, nestedLast);
    VerifyHostWriteInvariants(writes);
    Require(writes.size() == Count, "duplicate host write created extra entry");

    const auto overlaps = [&](std::uintptr_t a, std::uintptr_t b) {
        return ForEachOverlapping(writes, a, b, [](const HostWrite&) { return true; });
    };
    Require(overlaps(nestedFirst, nestedLast), "nested host write not found");
    RemoveHostWrite(writes, nestedFirst, nestedLast);
    VerifyHostWriteInvariants(writes);
    Require(overlaps(nestedFirst, nestedLast), "nested host write removed too early after first end");
    RemoveHostWrite(writes, nestedFirst, nestedLast);
    VerifyHostWriteInvariants(writes);
    Require(overlaps(nestedFirst, nestedLast), "nested host write removed too early after second end");
    RemoveHostWrite(writes, nestedFirst, nestedLast);
    VerifyHostWriteInvariants(writes);
    Require(!overlaps(nestedFirst, nestedLast), "nested host write remained after final end");

    RemoveHostWrite(writes, Base + 9999 * Stride, Base + 10000 * Stride);
    VerifyHostWriteInvariants(writes);

    InsertHostWrite(writes, Base + 2 * Stride, Base + 300 * Stride);
    VerifyHostWriteInvariants(writes);
    Require(overlaps(Base + 250 * Stride + 2 * PageBytes, Base + 250 * Stride + 3 * PageBytes), "wide host write missed near tail");
    RemoveHostWrite(writes, Base + 2 * Stride, Base + 300 * Stride);
    VerifyHostWriteInvariants(writes);
    Require(!overlaps(Base + 250 * Stride + 2 * PageBytes, Base + 250 * Stride + 3 * PageBytes), "removed wide host write still overlapped");

    for (std::size_t k = 0; k < Count; ++k) {
        const std::size_t slot = (k * 199) % Count;
        if (slot == 20) continue;
        const std::uintptr_t first = Base + slot * Stride;
        const std::uintptr_t last = first + ((slot % 4 == 0) ? 3 : 1) * PageBytes;
        RemoveHostWrite(writes, first, last);
    }
    VerifyHostWriteInvariants(writes);
    Require(writes.empty(), "expected all host writes removed");

    constexpr std::size_t Threads = 4;
    constexpr std::size_t PerThread = 256;
    std::vector<std::thread> workers;
    workers.reserve(Threads);
    for (std::size_t t = 0; t < Threads; ++t) {
        workers.emplace_back([t] {
            for (std::size_t i = 0; i < PerThread; ++i) {
                const std::uintptr_t addr = Base + ((t * 32 + (i % 64)) * PageBytes);
                GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes);
                GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes);
                std::uintptr_t runEnd = 0;
                const int prot = GuestWriteWatchProtection_nid_postfix(addr, addr + 2 * PageBytes, &runEnd);
                Require(prot == -1 && runEnd == addr + 2 * PageBytes, "unexpected TrapProtection with zero active traps");
                GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes);
                GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes);
                Require(GuestWriteWatchBeginUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes), "BeginUntrapped failed with zero active traps");
                GuestWriteWatchEndUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(addr), PageBytes);
            }
        });
    }
    for (auto& worker : workers) worker.join();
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
    constexpr std::size_t TrapCount = 512;
    const std::size_t totalPages = TrapCount * 4 + 16;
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

    std::uintptr_t runEnd = 0;
    Require(GuestWriteWatchProtection_nid_postfix(baseAddr, baseAddr + 4 * page, &runEnd) == -1 && runEnd == baseAddr + page, "TrapProtection open run did not stop at first closed page");
    Require(GuestWriteWatchProtection_nid_postfix(baseAddr + page, baseAddr + 4 * page, &runEnd) == (PROT_READ | PROT_WRITE) && runEnd == baseAddr + 2 * page, "TrapProtection closed run did not stop at trap end");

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

    const std::uintptr_t scratch = baseAddr + TrapCount * 4 * page;
    GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), page);
    GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), page);
    Require(!GuestWriteWatchTrapReads_nid_postfix(scratch, page), "trapped page during nested host write");
    GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), page);
    Require(!GuestWriteWatchTrapReads_nid_postfix(scratch, page), "trapped page while second nested host write remained");
    GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), page);
    Require(GuestWriteWatchTrapReads_nid_postfix(scratch, page), "failed to trap after all nested host writes ended");
    GuestWriteWatchReleaseReads_nid_postfix(scratch, page);

    Require(GuestWriteWatchTrapReads_nid_postfix(scratch, 2 * page), "failed to trap first overlapping range");
    Require(GuestWriteWatchTrapReads_nid_postfix(scratch + page, 2 * page), "failed to trap second overlapping range");
    Require(GuestWriteWatchTrapReads_nid_postfix(scratch + 2 * page, 2 * page), "failed to trap third overlapping range");
    Require(GuestWriteWatchProtection_nid_postfix(scratch, scratch + 5 * page, &runEnd) == (PROT_READ | PROT_WRITE) && runEnd == scratch + 4 * page, "TrapProtection did not span overlapping closed traps");
    const unsigned beforeChain = g_resolved.load(std::memory_order_acquire);
    GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch + 3 * page), page);
    GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch + 3 * page), page);
    Require(g_resolved.load(std::memory_order_acquire) == beforeChain + 3, "left-expanding transitive resolve chain missed traps");
    Require(QueryTrapped(scratch, 4 * page).empty(), "resolved chain still reported trapped");

    Require(GuestWriteWatchTrapReads_nid_postfix(scratch, 2 * page), "failed to trap first partial-restore range");
    Require(GuestWriteWatchTrapReads_nid_postfix(scratch + page, 2 * page), "failed to trap second partial-restore range");
    GuestWriteWatchReleaseReads_nid_postfix(scratch, 2 * page);
    Require(QueryTrapped(scratch, page).empty(), "non-overlapping released page stayed trapped");
    const auto sharedHit = QueryTrapped(scratch + page, 2 * page);
    Require(sharedHit.size() == 1 && sharedHit[0].first == scratch + page && sharedHit[0].second == scratch + 3 * page, "shared page was prematurely restored");
    GuestWriteWatchReleaseReads_nid_postfix(scratch + page, 2 * page);
    Require(QueryTrapped(scratch, 3 * page).empty(), "second overlapping trap was not released");

    Require(GuestWriteWatchTrapReads_nid_postfix(scratch, 2 * page), "failed to trap range for discard");
    GuestWriteWatchDiscard_nid_no_patch(reinterpret_cast<const void*>(scratch), page, PROT_READ | PROT_WRITE);
    Require(QueryTrapped(scratch, 2 * page).empty(), "discarded trap still reported");
    GuestWriteWatchRegister_nid_postfix(reinterpret_cast<const void*>(scratch), 4 * page);

    std::vector<std::thread> readers;
    readers.reserve(4);
    for (std::size_t t = 0; t < 4; ++t) {
        readers.emplace_back([&, t] {
            for (std::size_t i = 0; i < 64; ++i) {
                const std::size_t slot = (t * 64 + i) % TrapCount;
                const std::uintptr_t gap = baseAddr + (slot * 4 + 3) * page;
                Require(GuestWriteWatchBeginUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(gap), page), "concurrent untrapped access on gap failed");
                std::uintptr_t endOut = 0;
                const int p = GuestWriteWatchProtection_nid_postfix(baseAddr + (slot * 4 + 1) * page, baseAddr + (slot * 4 + 2) * page, &endOut);
                Require(p == (PROT_READ | PROT_WRITE) && endOut == baseAddr + (slot * 4 + 2) * page, "concurrent TrapProtection mismatch");
                GuestWriteWatchEndUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(gap), page);
            }
        });
    }
    for (auto& reader : readers) reader.join();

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
    constexpr std::size_t TrapCount = 512;
    const std::size_t totalBytes = (TrapCount * 4 + 16) * Page;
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

    Require(!GuestWriteWatchTrapReads_nid_postfix(baseAddr + Page, 2 * Page), "Windows allowed overlapping trap");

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

    const std::uintptr_t scratch = baseAddr + TrapCount * 4 * Page;
    GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), Page);
    GuestWriteWatchBeginHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), Page);
    Require(!GuestWriteWatchTrapReads_nid_postfix(scratch, Page), "trapped page during nested host write");
    GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), Page);
    Require(!GuestWriteWatchTrapReads_nid_postfix(scratch, Page), "trapped page while second nested host write remained");
    GuestWriteWatchEndHostWrite_nid_postfix(reinterpret_cast<const void*>(scratch), Page);
    Require(GuestWriteWatchTrapReads_nid_postfix(scratch, Page), "failed to trap after all nested host writes ended");
    GuestWriteWatchReleaseReads_nid_postfix(scratch, Page);

    std::vector<std::thread> readers;
    readers.reserve(4);
    for (std::size_t t = 0; t < 4; ++t) {
        readers.emplace_back([&, t] {
            for (std::size_t i = 0; i < 64; ++i) {
                const std::size_t slot = (t * 64 + i) % TrapCount;
                const std::uintptr_t gap = baseAddr + (slot * 4 + 3) * Page;
                Require(GuestWriteWatchBeginUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(gap), Page), "concurrent untrapped access on gap failed");
                const auto hit = QueryTrapped(baseAddr + (slot * 4 + 1) * Page, Page);
                Require(hit.size() == 1, "concurrent QueryTrapped mismatch");
                GuestWriteWatchEndUntrappedAccess_nid_postfix(reinterpret_cast<const void*>(gap), Page);
            }
        });
    }
    for (auto& reader : readers) reader.join();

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
        CheckHelpersAndHostWritesDirect();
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
