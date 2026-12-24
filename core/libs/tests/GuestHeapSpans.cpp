#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::atomic<std::uint64_t> waiterCalls{0};
std::atomic<std::uintptr_t> waiterLastAddress{0};

bool CountPinWaiter(std::uintptr_t address, std::size_t) {
    waiterLastAddress.store(address, std::memory_order_release);
    waiterCalls.fetch_add(1, std::memory_order_release);
    std::this_thread::yield();
    return false;
}

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "guest heap spans: %s\n", message);
    std::exit(1);
}

void TestConcurrentCachedSpans() {
    Require(GuestArena::GuestArenaAvailable_nid_postfix(), "guest arena is required");
    constexpr std::size_t WorkerCount = 4;
    constexpr std::size_t Iterations = 4000;
    constexpr std::size_t LargeBytes = 128 * 1024;
    std::vector<void*> warmup;
    for (std::size_t worker = 0; worker < WorkerCount; ++worker) {
        for (std::size_t slot = 0; slot < 8; ++slot) {
            warmup.push_back(GuestHeap::GuestHeapAllocate_nid_postfix(64));
            warmup.push_back(GuestHeap::GuestHeapAllocate_nid_postfix(256));
            warmup.push_back(GuestHeap::GuestHeapAllocate_nid_postfix(4096));
        }
        warmup.push_back(GuestHeap::GuestHeapAllocate_nid_postfix(LargeBytes));
    }
    const auto sampleAddress = reinterpret_cast<std::uintptr_t>(warmup.front());
    for (void* pointer : warmup) GuestHeap::GuestHeapFree_nid_postfix(pointer);

    const auto leaseBefore = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    const auto allBefore = GuestAllocations::GuestAllocationsAcquireAll_nid_postfix();
    const auto generationBefore = GuestAllocations::GuestAllocationsGeneration_nid_postfix();

    std::atomic<bool> stopReaders{false};
    std::atomic<bool> snapshotMismatch{false};
    std::atomic<bool> lookupMismatch{false};
    std::vector<std::thread> readers;
    for (std::size_t reader = 0; reader < 2; ++reader) {
        readers.emplace_back([&] {
            while (!stopReaders.load(std::memory_order_relaxed)) {
                const auto current = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
                if (current.Snapshot() != leaseBefore.Snapshot()) snapshotMismatch.store(true, std::memory_order_relaxed);
                const auto range = GuestAllocations::GuestAllocationsLookup_nid_postfix(sampleAddress, false);
                if (range == nullptr || range->gpu) lookupMismatch.store(true, std::memory_order_relaxed);
            }
        });
    }

    std::vector<std::thread> workers;
    for (std::size_t worker = 0; worker < WorkerCount; ++worker) {
        workers.emplace_back([&, worker] {
            for (std::size_t iteration = 0; iteration < Iterations; ++iteration) {
                void* small = GuestHeap::GuestHeapAllocate_nid_postfix(64);
                Require(GuestHeap::GuestHeapUsableSize_nid_postfix(small) == 64, "usable size mismatch for small block");
                std::memset(small, static_cast<int>(worker + iteration), 64);
                void* medium = GuestHeap::GuestHeapAllocate_nid_postfix(256);
                Require(GuestHeap::GuestHeapUsableSize_nid_postfix(medium) == 256, "usable size mismatch for medium block");
                medium = GuestHeap::GuestHeapReallocate_nid_postfix(medium, 250);
                Require(GuestHeap::GuestHeapUsableSize_nid_postfix(medium) == 250, "usable size mismatch after in-place realloc");
                GuestHeap::GuestHeapFree_nid_postfix(small);
                GuestHeap::GuestHeapFree_nid_postfix(medium);
                if ((iteration & 63u) == 0) {
                    void* large = GuestHeap::GuestHeapAllocate_nid_postfix(LargeBytes);
                    Require(GuestHeap::GuestHeapUsableSize_nid_postfix(large) == LargeBytes, "usable size mismatch for cached large block");
                    GuestHeap::GuestHeapFree_nid_postfix(large);
                }
            }
        });
    }

    for (auto& worker : workers) worker.join();
    stopReaders.store(true, std::memory_order_relaxed);
    for (auto& reader : readers) reader.join();

    Require(!snapshotMismatch.load(), "cached GPU lease was invalidated during concurrent CPU heap traffic");
    Require(!lookupMismatch.load(), "concurrent lookup lost CPU heap span coverage");
    Require(GuestAllocations::GuestAllocationsGeneration_nid_postfix() == generationBefore, "concurrent CPU heap traffic bumped GuestAllocations generation");
    Require(GuestAllocations::GuestAllocationsAcquire_nid_postfix().Snapshot() == leaseBefore.Snapshot(), "readable lease snapshot rebuilt after CPU heap traffic");
    Require(GuestAllocations::GuestAllocationsAcquireAll_nid_postfix().Snapshot() == allBefore.Snapshot(), "all lease snapshot rebuilt after CPU heap traffic");
}

void TestCpuFreeDoesNotInvokePinWaiter() {
    waiterCalls.store(0, std::memory_order_release);
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(CountPinWaiter);
    void* small = GuestHeap::GuestHeapAllocate_nid_postfix(128);
    void* large = GuestHeap::GuestHeapAllocate_nid_postfix(128 * 1024);
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(!lease.empty(), "expected active lease");
        GuestHeap::GuestHeapFree_nid_postfix(small);
        GuestHeap::GuestHeapFree_nid_postfix(large);
    }
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
    Require(waiterCalls.load(std::memory_order_acquire) == 0, "CPU-only free invoked pinWaiter during an active GPU lease");
}

void TestLargeCacheEvictionWaitsForLease() {
    Require(GuestArena::GuestArenaAvailable_nid_postfix(), "guest arena is required");
    waiterCalls.store(0, std::memory_order_release);
    waiterLastAddress.store(0, std::memory_order_release);
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(CountPinWaiter);

    constexpr std::size_t LargeBytes = 128 * 1024;
    void* large = GuestHeap::GuestHeapAllocate_nid_postfix(LargeBytes);
    const auto address = reinterpret_cast<std::uintptr_t>(large);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(address, false) != nullptr, "large block span is not registered");

    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    std::atomic<bool> freed{false};
    std::thread evictor([&] {
        GuestHeap::GuestHeapFree_nid_postfix(large);
        freed.store(true, std::memory_order_release);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (waiterCalls.load(std::memory_order_acquire) == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    Require(waiterCalls.load(std::memory_order_acquire) > 0, "LargeCache eviction did not wait on active GPU lease");
    Require(!freed.load(std::memory_order_acquire), "LargeCache eviction released a pinned span before lease drop");

    lease.clear();
    evictor.join();
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);

    Require(freed.load(std::memory_order_acquire), "LargeCache eviction did not finish after lease drop");
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(address, false) == nullptr, "evicted large span remained registered after eviction");
}

void TestLargeCacheBypassReallocWaitsForLease() {
    Require(GuestArena::GuestArenaAvailable_nid_postfix(), "guest arena is required");
    waiterCalls.store(0, std::memory_order_release);
    waiterLastAddress.store(0, std::memory_order_release);
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(CountPinWaiter);

    constexpr std::size_t InitialBytes = 128 * 1024;
    constexpr std::size_t GrownBytes = 256 * 1024;
    void* large = GuestHeap::GuestHeapAllocate_nid_postfix(InitialBytes);
    std::memset(large, 0x5a, InitialBytes);
    const auto oldAddress = reinterpret_cast<std::uintptr_t>(large);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(oldAddress, false) != nullptr, "large block span is not registered before realloc");

    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    std::atomic<bool> reallocated{false};
    void* moved = nullptr;
    std::thread mover([&] {
        moved = GuestHeap::GuestHeapReallocate_nid_postfix(large, GrownBytes);
        reallocated.store(true, std::memory_order_release);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (waiterCalls.load(std::memory_order_acquire) == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
    Require(waiterCalls.load(std::memory_order_acquire) > 0, "cache-bypassing realloc did not wait on active GPU lease");
    Require(!reallocated.load(std::memory_order_acquire), "cache-bypassing realloc released a pinned span before lease drop");

    lease.clear();
    mover.join();
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);

    Require(reallocated.load(std::memory_order_acquire), "cache-bypassing realloc did not finish after lease drop");
    Require(moved != nullptr && moved != large, "cache-bypassing realloc did not move to a new span");
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(oldAddress, false) == nullptr, "old large span remained registered after cache-bypassing realloc");
    const auto newAddress = reinterpret_cast<std::uintptr_t>(moved);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(newAddress, false) != nullptr, "new large span is not registered after cache-bypassing realloc");
    const auto* bytes = static_cast<const unsigned char*>(moved);
    for (std::size_t i = 0; i < InitialBytes; ++i) {
        Require(bytes[i] == 0x5a, "cache-bypassing realloc corrupted copied bytes");
    }
    GuestHeap::GuestHeapFree_nid_postfix(moved);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(newAddress, false) == nullptr, "new large span remained registered after free");
}

void RunBenchmark() {
    constexpr std::size_t OpsPerThread = 100000;
    constexpr std::array<std::size_t, 8> Sizes{32, 64, 96, 128, 192, 256, 384, 512};
    for (std::size_t threads : {std::size_t{1}, std::size_t{2}, std::size_t{4}, std::size_t{8}}) {
        std::vector<void*> warmup;
        for (std::size_t t = 0; t < threads; ++t) {
            const auto size = Sizes[t % Sizes.size()];
            for (std::size_t i = 0; i < 16; ++i) warmup.push_back(GuestHeap::GuestHeapAllocate_nid_postfix(size));
        }
        for (void* p : warmup) GuestHeap::GuestHeapFree_nid_postfix(p);

        const auto genBefore = GuestAllocations::GuestAllocationsGeneration_nid_postfix();
        const auto leaseBefore = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        const auto start = std::chrono::steady_clock::now();
        std::vector<std::thread> workers;
        for (std::size_t t = 0; t < threads; ++t) {
            const auto size = Sizes[t % Sizes.size()];
            workers.emplace_back([size] {
                for (std::size_t i = 0; i < OpsPerThread; ++i) {
                    void* p = GuestHeap::GuestHeapAllocate_nid_postfix(size);
                    static_cast<void>(GuestHeap::GuestHeapUsableSize_nid_postfix(p));
                    GuestHeap::GuestHeapFree_nid_postfix(p);
                }
            });
        }
        for (auto& w : workers) w.join();
        const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto genAfter = GuestAllocations::GuestAllocationsGeneration_nid_postfix();
        const bool sameLease = GuestAllocations::GuestAllocationsAcquire_nid_postfix().Snapshot() == leaseBefore.Snapshot();
        const double opsPerSec = static_cast<double>(threads * OpsPerThread) / elapsed;
        std::printf("threads=%zu ops=%.0f/s elapsed=%.4fs gen_delta=%llu lease_reused=%d\n",
            threads, opsPerSec, elapsed, static_cast<unsigned long long>(genAfter - genBefore), sameLease ? 1 : 0);
    }
}

}

// With APS5_HEAP_CACHE_MAX_AGE_MS a freed large block that stays in the cache past that age is released
// at the next free; without it the cached block keeps its registered span.
void TestLargeCacheMaxAge(bool expectReleased) {
    Require(GuestArena::GuestArenaAvailable_nid_postfix(), "guest arena is required");
    constexpr std::size_t FirstBytes = 128 * 1024;
    constexpr std::size_t SecondBytes = 192 * 1024;
    void* first = GuestHeap::GuestHeapAllocate_nid_postfix(FirstBytes);
    const auto address = reinterpret_cast<std::uintptr_t>(first);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(address, false) != nullptr, "first large block span is not registered");
    GuestHeap::GuestHeapFree_nid_postfix(first);
    Require(GuestAllocations::GuestAllocationsLookup_nid_postfix(address, false) != nullptr, "a freshly freed large block left the cache at once");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    void* second = GuestHeap::GuestHeapAllocate_nid_postfix(SecondBytes);
    Require(second != nullptr, "second large block allocation failed");
    GuestHeap::GuestHeapFree_nid_postfix(second);
    const bool released = GuestAllocations::GuestAllocationsLookup_nid_postfix(address, false) == nullptr;
    if (expectReleased) Require(released, "an aged cached large block was not released at the next free");
    else Require(!released, "a cached large block was released by age without APS5_HEAP_CACHE_MAX_AGE_MS");
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--max-age") {
        TestLargeCacheMaxAge(true);
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--no-max-age") {
        TestLargeCacheMaxAge(false);
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--eviction") {
        TestLargeCacheEvictionWaitsForLease();
        TestLargeCacheBypassReallocWaitsForLease();
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--bench") {
        RunBenchmark();
        return 0;
    }
    TestConcurrentCachedSpans();
    TestCpuFreeDoesNotInvokePinWaiter();
    return 0;
}
