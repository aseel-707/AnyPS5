#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef __linux__
#include <sys/resource.h>
#endif

#ifndef _WIN32
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

std::atomic<int> gFailNewCountdown{0};

void Require(bool condition) {
    if (!condition) std::abort();
}

}

#ifndef _WIN32
void* operator new(std::size_t size) {
    int prev = gFailNewCountdown.load(std::memory_order_acquire);
    while (prev > 0) {
        if (gFailNewCountdown.compare_exchange_weak(prev, prev - 1, std::memory_order_acq_rel)) {
            if (prev == 1) throw std::bad_alloc();
            break;
        }
    }
    if (size == 0) size = 1;
    void* ptr = std::malloc(size);
    if (ptr == nullptr) throw std::bad_alloc();
    return ptr;
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
#endif

namespace {

void TestDirectInPlaceResizeOomPreservesRegistration() {
#ifndef _WIN32
    void* gpuBlock = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 128);
    Require(gpuBlock != nullptr);
    std::memset(gpuBlock, 0x5A, 128);

    bool sawFailedResize = false;
    for (int failAt = 1; failAt <= 12; ++failAt) {
        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* resized = nullptr;
        bool threw = false;
        try {
            resized = GuestHeap::GuestHeapReallocate_nid_postfix(gpuBlock, 64);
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
            Require(GuestHeap::GuestHeapReallocate_nid_postfix(gpuBlock, 128) == gpuBlock);
            std::memset(gpuBlock, 0x5A, 128);
        }
    }
    Require(sawFailedResize);
    Require(GuestHeap::GuestHeapReallocate_nid_postfix(gpuBlock, 64) == gpuBlock);
    GuestHeap::GuestHeapFree_nid_postfix(gpuBlock);
#endif
}

void TestLargeMovedResizeCacheOomSafety() {
#ifndef _WIN32
    constexpr std::size_t kInitialSize = 96 * 1024;
    constexpr std::size_t kGrownSize = 192 * 1024;
    for (int failAt = 1; failAt <= 20; ++failAt) {
        void* block = malloc_nid_postfix(kInitialSize);
        Require(block != nullptr);
        std::memset(block, 0x3C, kInitialSize);

        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* moved = nullptr;
        bool threw = false;
        try {
            moved = realloc_nid_postfix(block, kGrownSize);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        gFailNewCountdown.store(0, std::memory_order_release);

        if (moved != nullptr) {
            Require(!threw);
            auto* bytes = static_cast<unsigned char*>(moved);
            for (std::size_t i = 0; i < kInitialSize; i += 4096) Require(bytes[i] == 0x3C);
            free_nid_postfix(moved);
        } else {
            auto* bytes = static_cast<unsigned char*>(block);
            for (std::size_t i = 0; i < kInitialSize; i += 4096) Require(bytes[i] == 0x3C);
            free_nid_postfix(block);
        }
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

void TestThrowingUnmapObserverResizeAndReuseScoping() {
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

    void* shrunkThrowing = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 3072);
    Require(shrunkThrowing == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 3072);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 3072);
    Require(gObservedUnmaps.empty());

    bool growBlocked = false;
    try {
        (void)GuestHeap::GuestHeapReallocate_nid_postfix(direct, 4096);
    } catch (const std::bad_alloc&) {
        growBlocked = true;
    }
    Require(growBlocked);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 3072);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 3072);
    Require(gObservedUnmaps.empty());

    gThrowInUnmapObserver.store(false, std::memory_order_release);
    void* shrunk = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 2048);
    Require(shrunk == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 2048);
    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(direct) == 2048);
    Require(gObservedUnmaps.size() == 2);
    Require(gObservedUnmaps[0].first == directAddr + 3072 && gObservedUnmaps[0].second == 1024);
    Require(gObservedUnmaps[1].first == directAddr + 2048 && gObservedUnmaps[1].second == 1024);

    gObservedUnmaps.clear();
    void* grown = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 4096);
    Require(grown == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 4096);
    Require(gObservedUnmaps.empty());

    gThrowInUnmapObserver.store(true, std::memory_order_release);
    void* shrunkAgain = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 3072);
    Require(shrunkAgain == direct);
    Require(gObservedUnmaps.empty());
    gThrowInUnmapObserver.store(false, std::memory_order_release);
    void* grownAfterPending = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 4096);
    Require(grownAfterPending == direct);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 4096);
    Require(gObservedUnmaps.size() == 1);
    Require(gObservedUnmaps[0].first == directAddr + 3072 && gObservedUnmaps[0].second == 1024);

    gObservedUnmaps.clear();
    bool applyThrew = false;
    try {
        GuestAllocations::Mutation mutation;
        mutation.Unmap(direct, 4096, [](const void*, std::size_t, const void*, bool) {
            throw std::runtime_error("simulated arena reset failure");
        });
    } catch (const std::runtime_error&) {
        applyThrew = true;
    }
    Require(applyThrew);
    Require(gObservedUnmaps.empty());
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 4096);

    gObservedUnmaps.clear();
    GuestHeap::GuestHeapFree_nid_postfix(direct);
    Require(gObservedUnmaps.size() == 1);
    Require(gObservedUnmaps[0].first == directAddr && gObservedUnmaps[0].second == 4096);
}

void TestTryRemoveDropsCachedLease() {
    constexpr std::size_t kSize = 128 * 1024;
    void* block = malloc_nid_postfix(kSize);
    Require(block != nullptr);
    const auto blockAddr = reinterpret_cast<std::uintptr_t>(block);

    static GuestAllocations::Lease cachedLease;
    static std::atomic<int> dropperCalls{0};
    static std::atomic<int> waiterCalls{0};
    static std::atomic<std::uintptr_t> droppedAddr{0};
    static std::atomic<std::size_t> droppedBytes{0};
    dropperCalls.store(0, std::memory_order_relaxed);
    waiterCalls.store(0, std::memory_order_relaxed);
    droppedAddr.store(0, std::memory_order_relaxed);
    droppedBytes.store(0, std::memory_order_relaxed);
    cachedLease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();

    struct Guards {
        Guards() {
            GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix([](std::uintptr_t, std::size_t) {
                waiterCalls.fetch_add(1, std::memory_order_relaxed);
                return false;
            });
            GuestAllocations::GuestAllocationsSetLeaseCacheDropper_nid_no_patch([](std::uintptr_t address, std::size_t bytes) {
                dropperCalls.fetch_add(1, std::memory_order_relaxed);
                droppedAddr.store(address, std::memory_order_relaxed);
                droppedBytes.store(bytes, std::memory_order_relaxed);
                cachedLease.clear();
            });
        }
        ~Guards() noexcept {
            GuestAllocations::GuestAllocationsSetLeaseCacheDropper_nid_no_patch(nullptr);
            GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
            cachedLease.clear();
        }
    } guards;

    void* moved = realloc_nid_postfix(block, kSize * 2);
    Require(moved != nullptr && moved != block);
    Require(dropperCalls.load(std::memory_order_relaxed) == 1);
    Require(waiterCalls.load(std::memory_order_relaxed) == 0);
    Require(droppedAddr.load(std::memory_order_relaxed) != 0);
    Require(droppedBytes.load(std::memory_order_relaxed) >= kSize);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false) == nullptr);
    free_nid_postfix(moved);
}

void TestOverBudgetSpanUsesDirectReleaseNodeUnderOom() {
#ifndef _WIN32
    constexpr std::size_t kInitialSize = 128 * 1024;
    constexpr std::size_t kGrownSize = 256 * 1024;

    for (int failAt = 1; failAt <= 16; ++failAt) {
        void* block = malloc_nid_postfix(kInitialSize);
        Require(block != nullptr);
        const auto blockAddr = reinterpret_cast<std::uintptr_t>(block);
        auto pin = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(pin != nullptr);
        const std::uint64_t initialBacking = pin->backingSerial;

        gFailNewCountdown.store(failAt, std::memory_order_release);
        void* moved = nullptr;
        try {
            moved = realloc_nid_postfix(block, kGrownSize);
        } catch (const std::bad_alloc&) {
        }
        gFailNewCountdown.store(0, std::memory_order_release);

        if (moved != nullptr) {
            Require(moved != block);
            {
                const auto stillPinned = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
                Require(stillPinned != nullptr && stillPinned->backingSerial == initialBacking);
            }
            pin.reset();
            void* trigger = malloc_nid_postfix(64);
            Require(trigger != nullptr);
            free_nid_postfix(trigger);
            const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
            Require(afterDrain == nullptr || afterDrain->backingSerial != initialBacking);
            free_nid_postfix(moved);
        } else {
            pin.reset();
            free_nid_postfix(block);
        }
    }
#endif
}

void TestDirectReallocRollbackUnregistersReplacement() {
    void* direct = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 4096);
    Require(direct != nullptr);
    const auto beforeCount = GuestAllocations::GuestAllocationsAcquireRegistered_nid_postfix().size();

    {
        GuestAllocations::Mutation mutation;
        void* fake = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x7000000000ULL));
        mutation.Add(fake, 4096, true, true, true);
        mutation.RollbackRemove(fake);
    }
    Require(GuestAllocations::GuestAllocationsAcquireRegistered_nid_postfix().size() == beforeCount);
    Require(GuestAllocations::GuestAllocationsUsableSize_nid_no_patch(direct) == 4096);

    constexpr std::size_t kPendingSize = 128 * 1024;
    void* pending = malloc_nid_postfix(kPendingSize);
    Require(pending != nullptr);
    const auto pendingAddr = reinterpret_cast<std::uintptr_t>(pending);
    auto pin = GuestAllocations::GuestAllocationsLookup_nid_postfix(pendingAddr, false);
    Require(pin != nullptr);
    const std::uint64_t pendingBacking = pin->backingSerial;
    void* pendingMoved = realloc_nid_postfix(pending, kPendingSize * 2);
    Require(pendingMoved != nullptr && pendingMoved != pending);
    pin.reset();

    void* resizedDirect = GuestHeap::GuestHeapReallocate_nid_postfix(direct, 32768);
    Require(resizedDirect != nullptr);
    {
        const auto afterDirectRealloc = GuestAllocations::GuestAllocationsLookup_nid_postfix(pendingAddr, false);
        Require(afterDirectRealloc == nullptr || afterDirectRealloc->backingSerial != pendingBacking);
    }

    free_nid_postfix(pendingMoved);
    GuestHeap::GuestHeapFree_nid_postfix(resizedDirect);
}

void TestLargeCacheEvictionLeaseNonBlockingRetry() {
    constexpr std::size_t kInitialSize = 128 * 1024;
    constexpr std::size_t kGrownSize = 256 * 1024;

    void* block = malloc_nid_postfix(kInitialSize);
    Require(block != nullptr);
    const auto blockAddr = reinterpret_cast<std::uintptr_t>(block);
    std::uint64_t initialBacking = 0;
    {
        const auto initialRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(initialRange != nullptr);
        initialBacking = initialRange->backingSerial;
    }

    void* moved = nullptr;
    {
        static std::atomic<int> pinWaitCalls{0};
        pinWaitCalls.store(0, std::memory_order_relaxed);
        struct PinWaiterGuard {
            PinWaiterGuard() {
                GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix([](std::uintptr_t, std::size_t) {
                    pinWaitCalls.fetch_add(1, std::memory_order_relaxed);
                    return false;
                });
            }
            ~PinWaiterGuard() noexcept {
                GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
            }
        } pinWaiterGuard;

        auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        moved = realloc_nid_postfix(block, kGrownSize);
        Require(moved != nullptr && moved != block);

        const auto pinnedRange = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(pinnedRange != nullptr && pinnedRange->backingSerial == initialBacking);

        void* probe = malloc_nid_postfix(kInitialSize);
        Require(probe != nullptr && probe != block);
        free_nid_postfix(probe);
        Require(pinWaitCalls.load(std::memory_order_relaxed) == 0);
    }

    void* trigger = malloc_nid_postfix(kInitialSize);
    Require(trigger != nullptr);
    {
        const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false);
        Require(afterDrain == nullptr || afterDrain->backingSerial != initialBacking);
    }
    free_nid_postfix(trigger);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(blockAddr, false) == nullptr);
    free_nid_postfix(moved);
}

void TestPendingDrainReachesAllEntries() {
    constexpr std::size_t kInitialSize = 128 * 1024;
    constexpr std::size_t kGrownSize = 256 * 1024;
    constexpr std::size_t kExtraPinned = 16;

    void* first = malloc_nid_postfix(kInitialSize);
    Require(first != nullptr);
    const auto firstAddr = reinterpret_cast<std::uintptr_t>(first);
    auto firstPin = GuestAllocations::GuestAllocationsLookup_nid_postfix(firstAddr, false);
    Require(firstPin != nullptr);
    const std::uint64_t firstBacking = firstPin->backingSerial;

    void* firstMoved = realloc_nid_postfix(first, kGrownSize);
    Require(firstMoved != nullptr && firstMoved != first);

    std::vector<void*> extraBlocks;
    std::vector<std::shared_ptr<const GuestAllocations::Range>> extraPins;
    for (std::size_t i = 0; i < kExtraPinned; ++i) {
        void* blk = malloc_nid_postfix(kInitialSize);
        Require(blk != nullptr);
        const auto addr = reinterpret_cast<std::uintptr_t>(blk);
        auto range = GuestAllocations::GuestAllocationsLookup_nid_postfix(addr, false);
        Require(range != nullptr);
        extraPins.push_back(std::move(range));
        extraBlocks.push_back(blk);
    }

    std::vector<void*> extraMoved;
    for (void* blk : extraBlocks) {
        void* m = realloc_nid_postfix(blk, kGrownSize);
        Require(m != nullptr && m != blk);
        extraMoved.push_back(m);
    }

    firstPin.reset();

    void* trigger = malloc_nid_postfix(kInitialSize);
    Require(trigger != nullptr);
    {
        const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(firstAddr, false);
        Require(afterDrain == nullptr || afterDrain->backingSerial != firstBacking);
    }
    free_nid_postfix(trigger);

    extraPins.clear();

    void* cleanupTrigger = malloc_nid_postfix(kInitialSize);
    Require(cleanupTrigger != nullptr);
    free_nid_postfix(cleanupTrigger);

    for (void* m : extraMoved) free_nid_postfix(m);
    free_nid_postfix(firstMoved);
}

void TestDirectArenaResetFailureRetry() {
#ifdef __linux__
    void* warm = malloc_nid_postfix(64);
    Require(warm != nullptr);
    free_nid_postfix(warm);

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

    GuestHeap::GuestHeapFree_nid_postfix(direct);

    Require(setrlimit(RLIMIT_AS, &savedLimit) == 0);
    limitGuard.active = false;

    MallocManagedSize duringPending{};
    duringPending.size = static_cast<std::uint16_t>(sizeof(duringPending));
    duringPending.version = 1;
    Require(ApplicationHeapStatsFast_nid_no_patch(&duringPending) == 0);
    Require(duringPending.currentSystemSize == before.currentSystemSize);

    void* trigger = malloc_nid_postfix(64);
    Require(trigger != nullptr);
    free_nid_postfix(trigger);

    MallocManagedSize afterDrain{};
    afterDrain.size = static_cast<std::uint16_t>(sizeof(afterDrain));
    afterDrain.version = 1;
    Require(ApplicationHeapStatsFast_nid_no_patch(&afterDrain) == 0);
    Require(afterDrain.currentSystemSize < before.currentSystemSize);
    Require(before.currentSystemSize - afterDrain.currentSystemSize >= kDirectSize);
#endif
}

void TestPendingQueueRetainsEntriesUnderOom() {
#ifndef _WIN32
    constexpr std::size_t kInitialSize = 128 * 1024;
    constexpr std::size_t kGrownSize = 256 * 1024;
    constexpr std::size_t kCount = 70;

    std::vector<void*> blocks;
    std::vector<std::uintptr_t> addrs;
    std::vector<std::uint64_t> backings;
    std::vector<std::shared_ptr<const GuestAllocations::Range>> pins;
    blocks.reserve(kCount);
    addrs.reserve(kCount);
    backings.reserve(kCount);
    pins.reserve(kCount);

    for (std::size_t i = 0; i < kCount; ++i) {
        void* blk = malloc_nid_postfix(kInitialSize);
        Require(blk != nullptr);
        const auto addr = reinterpret_cast<std::uintptr_t>(blk);
        auto range = GuestAllocations::GuestAllocationsLookup_nid_postfix(addr, false);
        Require(range != nullptr);
        blocks.push_back(blk);
        addrs.push_back(addr);
        backings.push_back(range->backingSerial);
        pins.push_back(std::move(range));
    }

    std::vector<void*> moved;
    moved.reserve(kCount);
    bool failureReached = false;
    for (std::size_t i = 0; i < kCount; ++i) {
        if (i < 16) {
            gFailNewCountdown.store(static_cast<int>(i + 1), std::memory_order_release);
        }
        void* m = nullptr;
        try {
            m = realloc_nid_postfix(blocks[i], kGrownSize);
        } catch (const std::bad_alloc&) {
            failureReached = true;
        }
        const int remaining = gFailNewCountdown.exchange(0, std::memory_order_acq_rel);
        if (i < 16 && remaining == 0) {
            failureReached = true;
        }
        if (m == nullptr) {
            m = realloc_nid_postfix(blocks[i], kGrownSize);
        }
        Require(m != nullptr && m != blocks[i]);
        moved.push_back(m);
    }
    Require(failureReached);

    pins.clear();

    void* drainTrigger = malloc_nid_postfix(kInitialSize);
    Require(drainTrigger != nullptr);
    free_nid_postfix(drainTrigger);

    for (std::size_t i = 0; i < kCount; ++i) {
        const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(addrs[i], false);
        Require(afterDrain == nullptr || afterDrain->backingSerial != backings[i]);
    }
    for (void* m : moved) free_nid_postfix(m);
#endif
}

void TestNonZeroCacheBudgetEviction() {
    constexpr std::size_t kSpanSize = 256 * 1024;
    void* pinned = malloc_nid_postfix(kSpanSize);
    Require(pinned != nullptr);
    const auto pinnedAddr = reinterpret_cast<std::uintptr_t>(pinned);
    auto pin = GuestAllocations::GuestAllocationsLookup_nid_postfix(pinnedAddr, false);
    Require(pin != nullptr);
    const std::uint64_t initialBacking = pin->backingSerial;

    free_nid_postfix(pinned);

    std::vector<void*> fillers;
    fillers.reserve(6);
    for (std::size_t i = 0; i < 6; ++i) {
        void* p = malloc_nid_postfix(kSpanSize + (i + 1) * 64 * 1024);
        Require(p != nullptr);
        fillers.push_back(p);
    }
    for (void* p : fillers) {
        free_nid_postfix(p);
    }

    {
        const auto stillPinned = GuestAllocations::GuestAllocationsLookup_nid_postfix(pinnedAddr, false);
        Require(stillPinned != nullptr && stillPinned->backingSerial == initialBacking);
    }
    void* probe = malloc_nid_postfix(kSpanSize);
    Require(probe != nullptr && probe != pinned);
    free_nid_postfix(probe);

    pin.reset();

    void* drain = malloc_nid_postfix(kSpanSize);
    Require(drain != nullptr);
    free_nid_postfix(drain);

    const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(pinnedAddr, false);
    Require(afterDrain == nullptr || afterDrain->backingSerial != initialBacking);
}

void TestUnmapObserverResetClearsPendingWithoutDeadlock() {
    static std::atomic<int> seenCalls{0};
    static std::atomic<std::uintptr_t> seenAddress{0};
    seenCalls.store(0, std::memory_order_relaxed);
    seenAddress.store(0, std::memory_order_relaxed);

    struct ObserverGuard {
        ~ObserverGuard() noexcept {
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
        }
    } guard;

    GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix([](std::uintptr_t, std::size_t) {
        throw std::bad_alloc();
    });

    void* const stale = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x7100000000ULL));
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(stale, 4096, true, true, true);
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(stale);
    }

    GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
    GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix([](std::uintptr_t address, std::size_t) {
        seenCalls.fetch_add(1, std::memory_order_relaxed);
        seenAddress.store(address, std::memory_order_relaxed);
    });

    void* const fresh = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x7100010000ULL));
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(fresh, 4096, true, true, true);
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(fresh);
    }
    Require(seenCalls.load(std::memory_order_relaxed) == 1);
    Require(seenAddress.load(std::memory_order_relaxed) == reinterpret_cast<std::uintptr_t>(fresh));
}

void TestGuestArenaSplitReleaseOomPreservesSpan() {
#ifndef _WIN32
    if (!GuestArena::GuestArenaAvailable_nid_postfix()) return;
    constexpr std::size_t kPage = 0x4000;
    void* base = GuestArena::GuestArenaAllocate_nid_postfix(3 * kPage, kPage);
    Require(base != nullptr);
    auto* const baseBytes = static_cast<unsigned char*>(base);
    void* const middle = baseBytes + kPage;
    const auto middleAddr = reinterpret_cast<std::uintptr_t>(middle);

    bool threw = false;
    gFailNewCountdown.store(1, std::memory_order_release);
    try {
        GuestArena::GuestArenaRelease_nid_postfix(middle, kPage);
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    gFailNewCountdown.store(0, std::memory_order_release);
    Require(threw);

    void* probe = GuestArena::GuestArenaAllocate_nid_postfix(kPage, kPage);
    Require(probe != nullptr);
    const auto probeAddr = reinterpret_cast<std::uintptr_t>(probe);
    Require(probeAddr + kPage <= middleAddr || probeAddr >= middleAddr + kPage);
    GuestArena::GuestArenaRelease_nid_postfix(probe, kPage);

    GuestArena::GuestArenaRelease_nid_postfix(middle, kPage);
    GuestArena::GuestArenaRelease_nid_postfix(base, kPage);
    GuestArena::GuestArenaRelease_nid_postfix(baseBytes + 2 * kPage, kPage);
#endif
}

void TestGuestHeapDeferFreeDefersPinnedBlock() {
    void* direct = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 4096);
    Require(direct != nullptr);
    const auto addr = reinterpret_cast<std::uintptr_t>(direct);
    auto pin = GuestAllocations::GuestAllocationsLookup_nid_postfix(addr, false);
    Require(pin != nullptr);
    const std::uint64_t initialBacking = pin->backingSerial;

    Require(GuestHeap::GuestHeapDeferFree_nid_no_patch(direct));
    {
        const auto stillPinned = GuestAllocations::GuestAllocationsLookup_nid_postfix(addr, false);
        Require(stillPinned != nullptr && stillPinned->backingSerial == initialBacking);
    }

    pin.reset();
    void* trigger = malloc_nid_postfix(64);
    Require(trigger != nullptr);
    free_nid_postfix(trigger);

    const auto afterDrain = GuestAllocations::GuestAllocationsLookup_nid_postfix(addr, false);
    Require(afterDrain == nullptr || afterDrain->backingSerial != initialBacking);
}

void TestResizePreservesPiecePermissionsAndUnmappedHoles() {
    constexpr std::size_t kPage = 16384;
    void* direct = GuestHeap::GuestHeapAlignForGpu_nid_postfix(64, 3 * kPage + 12288);
    Require(direct != nullptr);
    const auto base = reinterpret_cast<std::uintptr_t>(direct);
    {
        GuestAllocations::Mutation mutation;
        mutation.Protect(reinterpret_cast<void*>(base), kPage, true, false, true, false, [] {});
        mutation.Unmap(reinterpret_cast<void*>(base + kPage), kPage, [](const void*, std::size_t, const void*, bool) {});
        mutation.Protect(reinterpret_cast<void*>(base + 3 * kPage), 12288, true, true, false, false, [] {});
    }

    void* shrunk = GuestHeap::GuestHeapRealign_nid_postfix(direct, 3 * kPage + 4096, 64);
    Require(shrunk == direct);
    {
        const auto p0 = GuestAllocations::GuestAllocationsLookup_nid_postfix(base, false);
        Require(p0 != nullptr && p0->address == base && p0->bytes == kPage);
        Require(p0->readable && !p0->writable && p0->gpu && !p0->gpuWritable);
        Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(base + kPage, false) == nullptr);
        const auto p2 = GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 2 * kPage, false);
        Require(p2 != nullptr && p2->address == base + 2 * kPage && p2->bytes == kPage);
        Require(p2->readable && p2->writable && p2->gpu && p2->gpuWritable);
        const auto p3 = GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 3 * kPage, false);
        Require(p3 != nullptr && p3->address == base + 3 * kPage && p3->bytes == 4096);
        Require(p3->readable && p3->writable && !p3->gpu && !p3->gpuWritable);
        Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 3 * kPage + 4096, false) == nullptr);
    }

    void* grown = GuestHeap::GuestHeapRealign_nid_postfix(shrunk, 3 * kPage + 8192, 64);
    Require(grown == direct);
    {
        const auto p0 = GuestAllocations::GuestAllocationsLookup_nid_postfix(base, false);
        Require(p0 != nullptr && p0->address == base && p0->bytes == kPage);
        Require(p0->readable && !p0->writable && p0->gpu && !p0->gpuWritable);
        Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(base + kPage, false) == nullptr);
        const auto p3 = GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 3 * kPage, false);
        Require(p3 != nullptr && p3->address == base + 3 * kPage && p3->bytes == 4096);
        Require(p3->readable && p3->writable && !p3->gpu && !p3->gpuWritable);
        const auto tail = GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 3 * kPage + 4096, false);
        Require(tail != nullptr && tail->address == base + 3 * kPage + 4096 && tail->bytes == 4096);
        Require(tail->readable && tail->writable && tail->gpu && tail->gpuWritable);
    }

    GuestHeap::GuestHeapFree_nid_postfix(grown);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(base, false) == nullptr);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(base + 3 * kPage, false) == nullptr);
}

void TestUnmapNotifiesWholeSpanAcrossPieces() {
    static std::vector<std::pair<std::uintptr_t, std::size_t>> events;
    events.clear();
    struct ObserverGuard {
        ObserverGuard() {
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix([](std::uintptr_t address, std::size_t bytes) {
                events.emplace_back(address, bytes);
            });
        }
        ~ObserverGuard() noexcept {
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
        }
    } guard;

    constexpr std::size_t kHalf = 16384;
    void* const fake = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x7200000000ULL));
    const auto base = reinterpret_cast<std::uintptr_t>(fake);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(fake, 2 * kHalf, true, true, true);
        mutation.Protect(reinterpret_cast<void*>(base + kHalf), kHalf, true, false, true, [] {});
        mutation.Unmap(fake, 2 * kHalf, [](const void*, std::size_t, const void*, bool) {});
    }

    Require(events.size() == 3);
    Require(events[0] == std::pair<std::uintptr_t, std::size_t>(base, kHalf));
    Require(events[1] == std::pair<std::uintptr_t, std::size_t>(base + kHalf, kHalf));
    Require(events[2] == std::pair<std::uintptr_t, std::size_t>(base, 2 * kHalf));
}

void TestPrepareReplaceDrainsQueuedUnmaps() {
    static std::atomic<bool> shouldThrow{true};
    static std::vector<std::pair<std::uintptr_t, std::size_t>> delivered;
    shouldThrow.store(true, std::memory_order_relaxed);
    delivered.clear();

    struct ObserverGuard {
        ObserverGuard() {
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix([](std::uintptr_t address, std::size_t bytes) {
                if (shouldThrow.load(std::memory_order_relaxed)) throw std::runtime_error("observer failure");
                delivered.emplace_back(address, bytes);
            });
        }
        ~ObserverGuard() noexcept {
            GuestAllocations::GuestAllocationsSetUnmapObserver_nid_postfix(nullptr);
        }
    } guard;

    constexpr std::size_t kSize = 16384;
    void* const fake = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x7300000000ULL));
    const auto base = reinterpret_cast<std::uintptr_t>(fake);
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(fake, kSize, true, true, true);
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(fake);
    }
    Require(delivered.empty());

    bool replaceThrew = false;
    try {
        GuestAllocations::Mutation mutation;
        auto prepared = mutation.PrepareReplace(fake, kSize, true, true, false, false);
        static_cast<void>(prepared);
    } catch (const std::runtime_error&) {
        replaceThrew = true;
    }
    Require(replaceThrew);
    Require(delivered.empty());

    shouldThrow.store(false, std::memory_order_relaxed);
    {
        GuestAllocations::Mutation mutation;
        auto prepared = mutation.PrepareReplace(fake, kSize, true, true, false, false);
        Require(delivered.size() == 1);
        Require(delivered[0] == std::pair<std::uintptr_t, std::size_t>(base, kSize));
        prepared.Commit();
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(fake);
    }
}

}

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--nonzero-cache-eviction") == 0) {
#ifndef _WIN32
        setenv("APS5_PIN_WAIT_MS", "5000", 1);
        setenv("APS5_HEAP_CACHE_MIB", "1", 1);
#else
        _putenv_s("APS5_PIN_WAIT_MS", "5000");
        _putenv_s("APS5_HEAP_CACHE_MIB", "1");
#endif
        ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
        TestNonZeroCacheBudgetEviction();
        return 0;
    }
#ifndef _WIN32
    setenv("APS5_PIN_WAIT_MS", "5000", 1);
    setenv("APS5_HEAP_CACHE_MIB", "0", 1);
#else
    _putenv_s("APS5_PIN_WAIT_MS", "5000");
    _putenv_s("APS5_HEAP_CACHE_MIB", "0");
#endif
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestDirectInPlaceResizeOomPreservesRegistration();
    TestLargeMovedResizeCacheOomSafety();
    TestThrowingUnmapObserverResizeAndReuseScoping();
    TestTryRemoveDropsCachedLease();
    TestOverBudgetSpanUsesDirectReleaseNodeUnderOom();
    TestDirectReallocRollbackUnregistersReplacement();
    TestLargeCacheEvictionLeaseNonBlockingRetry();
    TestPendingDrainReachesAllEntries();
    TestDirectArenaResetFailureRetry();
    TestPendingQueueRetainsEntriesUnderOom();
    TestUnmapObserverResetClearsPendingWithoutDeadlock();
    TestGuestArenaSplitReleaseOomPreservesSpan();
    TestGuestHeapDeferFreeDefersPinnedBlock();
    TestResizePreservesPiecePermissionsAndUnmappedHoles();
    TestUnmapNotifiesWholeSpanAcrossPieces();
    TestPrepareReplaceDrainsQueuedUnmaps();
#ifndef _WIN32
    const pid_t child = fork();
    Require(child >= 0);
    if (child == 0) {
        char flag[] = "--nonzero-cache-eviction";
        char* childArgv[] = {argv[0], flag, nullptr};
        execv(argv[0], childArgv);
        _exit(127);
    }
    int status = 0;
    Require(waitpid(child, &status, 0) == child);
    Require(WIFEXITED(status) && WEXITSTATUS(status) == 0);
#endif
    return 0;
}
