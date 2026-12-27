#include "prx/libSceNpCommon/include/Api.hpp"
#include "prx/libkernel/include/Api.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int NP_UTIL_INVALID = static_cast<int>(0x80550601);
constexpr int NP_NOT_INITIALIZED = static_cast<int>(0x80558001);
constexpr int SENTINEL_ERRNO = 71;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "NP common pointer fault test failed: %s\n", message);
    std::abort();
}

template <typename Call>
bool Faults(Call call) {
    errno = SENTINEL_ERRNO;
    try {
        call();
    } catch (const std::runtime_error& error) {
        return std::strstr(error.what(), "faults on") != nullptr && errno == SENTINEL_ERRNO;
    }
    return false;
}

std::size_t PageSize() {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    Require(info.dwPageSize >= 4096, "Windows page size");
    return static_cast<std::size_t>(info.dwPageSize);
#else
    const long size = sysconf(_SC_PAGESIZE);
    Require(size >= 4096, "POSIX page size");
    return static_cast<std::size_t>(size);
#endif
}

struct GuardRegion {
    std::uint8_t* base = nullptr;
    std::uint8_t* unmapped = nullptr;
    std::size_t pageSize = 0;

    GuardRegion() : pageSize(PageSize()) {
#ifdef _WIN32
        base = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr, "Windows VirtualAlloc");
        DWORD previous = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &previous) != 0, "Windows guard page");
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_READONLY, &previous) != 0, "Windows read-only page");
        unmapped = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE, PAGE_NOACCESS));
        Require(unmapped != nullptr, "Windows reserve-only unmapped page");
#else
        void* mapped = mmap(nullptr, pageSize * 5, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "POSIX mmap");
        base = static_cast<std::uint8_t*>(mapped);
        Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0, "POSIX guard page");
        Require(mprotect(base + pageSize * 2, pageSize, PROT_READ) == 0, "POSIX read-only page");
        Require(mprotect(base + pageSize * 4, pageSize, PROT_NONE) == 0, "POSIX sentinel page");
        Require(munmap(base + pageSize * 3, pageSize) == 0, "POSIX unmapped page");
        unmapped = base + pageSize * 3;
#endif
    }

    ~GuardRegion() {
#ifdef _WIN32
        if (unmapped != nullptr) VirtualFree(unmapped, 0, MEM_RELEASE);
        if (base != nullptr) VirtualFree(base, 0, MEM_RELEASE);
#else
        if (base != nullptr) {
            munmap(base, pageSize * 3);
            munmap(base + pageSize * 4, pageSize);
        }
#endif
    }

    template <typename T>
    T* Unmapped() const {
        return reinterpret_cast<T*>(unmapped);
    }

    template <typename T>
    T* GuardCrossing() const {
        const std::size_t overlap = sizeof(T) > 1 ? sizeof(T) / 2 : 0;
        return reinterpret_cast<T*>(base + pageSize - overlap);
    }

    template <typename T>
    T* ReadOnly() const {
        return reinterpret_cast<T*>(base + pageSize * 2);
    }

    void WriteReadOnly(const void* data, std::size_t bytes) const {
#ifdef _WIN32
        DWORD previous = 0;
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_READWRITE, &previous) != 0, "Windows unprotect ro");
        std::memcpy(base + pageSize * 2, data, bytes);
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_READONLY, &previous) != 0, "Windows reprotect ro");
#else
        Require(mprotect(base + pageSize * 2, pageSize, PROT_READ | PROT_WRITE) == 0, "POSIX unprotect ro");
        std::memcpy(base + pageSize * 2, data, bytes);
        Require(mprotect(base + pageSize * 2, pageSize, PROT_READ) == 0, "POSIX reprotect ro");
#endif
    }
};

struct ProtectablePage {
    std::uint8_t* page = nullptr;
    std::size_t pageSize = 0;

    ProtectablePage() : pageSize(PageSize()) {
#ifdef _WIN32
        page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(page != nullptr, "Windows ProtectablePage VirtualAlloc");
#else
        void* mapped = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "POSIX ProtectablePage mmap");
        page = static_cast<std::uint8_t*>(mapped);
#endif
    }

    ~ProtectablePage() {
        if (page == nullptr) return;
#ifdef _WIN32
        VirtualFree(page, 0, MEM_RELEASE);
#else
        munmap(page, pageSize);
#endif
    }

    void SetWritable(bool writable) const {
#ifdef _WIN32
        DWORD previous = 0;
        Require(VirtualProtect(page, pageSize, writable ? PAGE_READWRITE : PAGE_READONLY, &previous) != 0,
            "Windows ProtectablePage VirtualProtect");
#else
        Require(mprotect(page, pageSize, writable ? (PROT_READ | PROT_WRITE) : PROT_READ) == 0,
            "POSIX ProtectablePage mprotect");
#endif
    }

    template <typename T>
    T* As() const {
        return reinterpret_cast<T*>(page);
    }
};

void APS5_VABI CountCalloutHandler(void* arg) {
    auto* counter = static_cast<std::atomic<int>*>(arg);
    counter->fetch_add(1, std::memory_order_relaxed);
}

struct CalloutBarrier {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
};

void APS5_VABI BarrierCalloutHandler(void* arg) {
    auto* barrier = static_cast<CalloutBarrier*>(arg);
    std::unique_lock lock(barrier->mutex);
    barrier->entered = true;
    barrier->cv.notify_all();
    barrier->cv.wait_for(lock, std::chrono::seconds(5), [&] { return barrier->release; });
}

struct TrackingAllocator {
    int live = 0;
    int allocations = 0;
    int releases = 0;
    void* forcedReturn = nullptr;
};

void* APS5_VABI TrackAllocate(std::size_t size, void* context) {
    auto* state = static_cast<TrackingAllocator*>(context);
    ++state->allocations;
    ++state->live;
    if (state->forcedReturn != nullptr) return state->forcedReturn;
    return std::malloc(size == 0 ? 1 : size);
}

void* APS5_VABI TrackReallocate(void* pointer, std::size_t size, void* context) {
    auto* state = static_cast<TrackingAllocator*>(context);
    if (state->forcedReturn != nullptr) return state->forcedReturn;
    return std::realloc(pointer, size == 0 ? 1 : size);
}

void APS5_VABI TrackRelease(void* pointer, void* context) {
    auto* state = static_cast<TrackingAllocator*>(context);
    if (pointer == nullptr) return;
    ++state->releases;
    --state->live;
    if (pointer != state->forcedReturn) std::free(pointer);
}

void TestAtomicsFaults(const GuardRegion& region) {
    Require(Faults([&] { sceNpAtomicCas32(nullptr, 0, 1); }), "CAS null faults");
    Require(Faults([&] { sceNpAtomicCas32(region.Unmapped<std::int32_t>(), 0, 1); }), "CAS unmapped faults");
    Require(Faults([&] { sceNpAtomicCas32(region.GuardCrossing<std::int32_t>(), 0, 1); }), "CAS guard crossing faults");
    Require(Faults([&] { sceNpAtomicCas32(region.ReadOnly<std::int32_t>(), 0, 1); }), "CAS read-only faults");

    Require(Faults([&] { sceNpAtomicInc32(nullptr); }), "Inc null faults");
    Require(Faults([&] { sceNpAtomicInc32(region.Unmapped<std::int32_t>()); }), "Inc unmapped faults");
    Require(Faults([&] { sceNpAtomicInc32(region.GuardCrossing<std::int32_t>()); }), "Inc guard crossing faults");
    Require(Faults([&] { sceNpAtomicInc32(region.ReadOnly<std::int32_t>()); }), "Inc read-only faults");

    Require(Faults([&] { sceNpAtomicDec32(nullptr); }), "Dec null faults");
    Require(Faults([&] { sceNpAtomicDec32(region.Unmapped<std::int32_t>()); }), "Dec unmapped faults");
    Require(Faults([&] { sceNpAtomicDec32(region.GuardCrossing<std::int32_t>()); }), "Dec guard crossing faults");
    Require(Faults([&] { sceNpAtomicDec32(region.ReadOnly<std::int32_t>()); }), "Dec read-only faults");
}

void TestHeapAndAllocatorFaults(const GuardRegion& region) {
    Require(_sceNpAllocatorExConvertAllocator(nullptr) == nullptr, "convert null allocator returns null");

    Require(Faults([&] { _sceNpHeapMalloc(nullptr, 16); }), "heap malloc null faults");
    Require(Faults([&] { _sceNpHeapMalloc(region.Unmapped<NpHeap>(), 16); }), "heap malloc unmapped faults");
    Require(Faults([&] { _sceNpHeapMalloc(region.GuardCrossing<NpHeap>(), 16); }), "heap malloc guard crossing faults");
    Require(Faults([&] { _sceNpHeapRealloc(region.Unmapped<NpHeap>(), nullptr, 16); }), "heap realloc unmapped faults");
    Require(Faults([&] { _sceNpHeapFree(region.Unmapped<NpHeap>(), reinterpret_cast<void*>(std::uintptr_t{0x20})); }), "heap free unmapped faults");
    Require(Faults([&] { _sceNpHeapStrdup(region.Unmapped<NpHeap>(), "abc"); }), "heap strdup unmapped faults");
    Require(Faults([&] { _sceNpHeapStrndup(region.Unmapped<NpHeap>(), "abc", 3); }), "heap strndup unmapped faults");

    Require(Faults([&] { _sceNpAllocatorMalloc(nullptr, 16); }), "allocator malloc null faults");
    Require(Faults([&] { _sceNpAllocatorMalloc(region.Unmapped<NpAllocator>(), 16); }), "allocator malloc unmapped faults");
    Require(Faults([&] { _sceNpAllocatorRealloc(region.Unmapped<NpAllocator>(), nullptr, 16); }), "allocator realloc unmapped faults");
    Require(Faults([&] { _sceNpAllocatorFree(region.Unmapped<NpAllocator>(), nullptr); }), "allocator free unmapped faults");
    Require(Faults([&] { _sceNpAllocatorStrdup(region.Unmapped<NpAllocator>(), "abc"); }), "allocator strdup unmapped faults");
    Require(Faults([&] { _sceNpAllocatorStrndup(region.Unmapped<NpAllocator>(), "abc", 3); }), "allocator strndup unmapped faults");
    Require(Faults([&] { _ZN3sce2np6ObjectnwEmR16SceNpAllocatorEx(16, region.Unmapped<NpAllocatorEx>()); }), "Object new unmapped allocator faults");
    Require(Faults([&] { _ZN3sce2np6ObjectnaEmR16SceNpAllocatorEx(16, region.GuardCrossing<NpAllocatorEx>()); }), "Object new[] guard crossing allocator faults");

    TrackingAllocator tracker{};
    tracker.forcedReturn = region.ReadOnly<void>();
    NpAllocator readOnlyAlloc{TrackAllocate, TrackReallocate, TrackRelease, &tracker};
    errno = SENTINEL_ERRNO;
    Require(_sceNpAllocatorStrdup(&readOnlyAlloc, "hello") == nullptr && errno == SENTINEL_ERRNO, "strdup with read-only buffer returns null");
    Require(tracker.live == 0 && tracker.allocations == 1 && tracker.releases == 1, "strdup releases read-only buffer without leaking");

    Require(_sceNpAllocatorStrndup(&readOnlyAlloc, "hello", 3) == nullptr && errno == SENTINEL_ERRNO, "strndup with read-only buffer returns null");
    Require(tracker.live == 0 && tracker.allocations == 2 && tracker.releases == 2, "strndup releases read-only buffer without leaking");

    NpAllocatorEx readOnlyAllocEx{readOnlyAlloc, 0};
    Require(Faults([&] { _ZN3sce2np6ObjectnwEmR16SceNpAllocatorEx(16, &readOnlyAllocEx); }), "Object new into read-only buffer faults");
    Require(tracker.live == 0 && tracker.allocations == 3 && tracker.releases == 3, "Object new releases read-only buffer without leaking");

    TrackingAllocator validTracker{};
    NpAllocator validAlloc{TrackAllocate, TrackReallocate, TrackRelease, &validTracker};
    std::array<char, 1200> longText{};
    for (std::size_t i = 0; i + 1 < longText.size(); ++i) longText[i] = static_cast<char>('a' + (i % 26));
    longText.back() = '\0';
    char* dupLong = _sceNpAllocatorStrdup(&validAlloc, longText.data());
    Require(dupLong != nullptr && std::strcmp(dupLong, longText.data()) == 0, "strdup copies multi-chunk string accurately");
    _sceNpAllocatorFree(&validAlloc, dupLong);
    char* dupEmpty = _sceNpAllocatorStrndup(&validAlloc, "", 8);
    Require(dupEmpty != nullptr && dupEmpty[0] == '\0', "strndup copies empty string accurately");
    _sceNpAllocatorFree(&validAlloc, dupEmpty);
    Require(validTracker.live == 0, "valid strdup/strndup allocations freed cleanly");
}

struct SkipTestReader {
    const void* const* vtable;
    std::size_t remaining;
};

struct SkipTestCtx {
    const void* const* vtable;
    std::int64_t* targetCounter;
    std::int64_t delta;
    bool applied;
};

int APS5_VABI SkipTestRead(NpStreamReader* self, void*, void* out, std::size_t size, std::size_t* read) {
    auto* reader = reinterpret_cast<SkipTestReader*>(self);
    const std::size_t take = reader->remaining < size ? reader->remaining : size;
    if (take > 0) std::memset(out, 0x5A, take);
    reader->remaining -= take;
    *read = take;
    return 0;
}

int APS5_VABI SkipTestNotify(NpStreamCtx* self, const void*, std::size_t size) {
    auto* ctx = reinterpret_cast<SkipTestCtx*>(self);
    if (!ctx->applied && size > 0 && ctx->targetCounter != nullptr) {
        *ctx->targetCounter += ctx->delta;
        ctx->applied = true;
    }
    return 0;
}

void TestStreamSkipSemantics(const GuardRegion& region) {
    const void* readerVtable[3] = {nullptr, nullptr, reinterpret_cast<const void*>(&SkipTestRead)};
    const void* ctxVtable[3] = {nullptr, nullptr, reinterpret_cast<const void*>(&SkipTestNotify)};

    SkipTestReader zeroReader{readerVtable, 4};
    Require(_ZN3sce2np12StreamReader8SkipDataEPNS0_6HandleElPl(
                reinterpret_cast<NpStreamReader*>(&zeroReader), nullptr, 0, region.ReadOnly<std::int64_t>()) == 0,
        "SkipData zero size succeeds with read-only counter");
    Require(zeroReader.remaining == 4, "SkipData zero size does not read stream");

    std::int64_t skippedAll = 0;
    SkipTestReader allReader{readerVtable, 1};
    SkipTestCtx allCtx{ctxVtable, &skippedAll, 10, false};
    Require(_ZN3sce2np12StreamReader7SkipAllEPNS0_6HandleEPNS0_9StreamCtxEPl(
                reinterpret_cast<NpStreamReader*>(&allReader), nullptr, reinterpret_cast<NpStreamCtx*>(&allCtx), &skippedAll) == 0,
        "SkipAll with callback counter update succeeds");
    Require(skippedAll == 11, "SkipAll preserves synchronous callback counter update");

    std::int64_t skippedData = 0;
    SkipTestReader dataReader{readerVtable, 3};
    SkipTestCtx dataCtx{ctxVtable, &skippedData, 10, false};
    Require(_ZN3sce2np12StreamReader8SkipDataEPNS0_6HandleEPNS0_9StreamCtxElPl(
                reinterpret_cast<NpStreamReader*>(&dataReader), nullptr, reinterpret_cast<NpStreamCtx*>(&dataCtx), 3, &skippedData) == 0,
        "SkipData with callback counter update succeeds");
    Require(skippedData == 13, "SkipData preserves synchronous callback counter update");
}

void TestTimeAndCalloutFaults(const GuardRegion& region) {
    NpTime valid{1000};
    Require(Faults([&] { _ZNK3sce2np4Time27IsTimedoutSinceMicroSecondsERKS1_lPl(nullptr, &valid, 100, nullptr); }), "Time IsTimedout lPl null self faults");
    Require(Faults([&] { _ZNK3sce2np4Time27IsTimedoutSinceMicroSecondsERKS1_lPl(&valid, region.Unmapped<NpTime>(), 100, nullptr); }), "Time IsTimedout lPl unmapped since faults");
    Require(Faults([&] { _ZNK3sce2np4Time27IsTimedoutSinceMicroSecondsERKS1_jPj(region.GuardCrossing<NpTime>(), &valid, 100, nullptr); }), "Time IsTimedout jPj guard crossing faults");
    Require(Faults([&] { _ZNK3sce2np4Time22IsTimedoutSinceSecondsERKS1_lPl(&valid, region.GuardCrossing<NpTime>(), 1, nullptr); }), "Time IsTimedoutSeconds guard crossing faults");

    NpCalloutContext zeroCtx{};
    region.WriteReadOnly(&zeroCtx, sizeof(zeroCtx));
    Require(Faults([&] { sceNpCalloutInitCtx(nullptr, "np", 0x4000, 0, 0); }), "CalloutInit null faults");
    Require(Faults([&] { sceNpCalloutInitCtx(region.Unmapped<NpCalloutContext>(), "np", 0x4000, 0, 0); }), "CalloutInit unmapped faults");
    Require(Faults([&] { sceNpCalloutInitCtx(region.ReadOnly<NpCalloutContext>(), "np", 0x4000, 0, 0); }), "CalloutInit read-only faults");
    Require(Faults([&] { sceNpCalloutTermCtx(region.Unmapped<NpCalloutContext>()); }), "CalloutTerm unmapped faults");

    NpCalloutContext ctx{};
    Require(sceNpCalloutInitCtx(&ctx, "np-fault-test", 0x4000, 0, 0) == 0, "valid callout context initializes");
    Require(Faults([&] { sceNpCalloutStartOnCtx64(&ctx, nullptr, 1000, nullptr, nullptr); }), "CalloutStart null callout faults");
    Require(Faults([&] { sceNpCalloutStartOnCtx64(&ctx, region.Unmapped<NpCallout>(), 1000, nullptr, nullptr); }), "CalloutStart unmapped callout faults");
    Require(Faults([&] { sceNpCalloutStartOnCtx64(&ctx, region.ReadOnly<NpCallout>(), 1000, nullptr, nullptr); }), "CalloutStart read-only callout faults");
    Require(Faults([&] { sceNpCalloutStopOnCtx(region.Unmapped<NpCalloutContext>(), nullptr, nullptr); }), "CalloutStop unmapped ctx faults");
    sceNpCalloutTermCtx(&ctx);
    Require(ctx.initialized == 0, "callout context cleared after termination");

    ctx.initialized = 1;
    NpCallout staleCallout{};
    int stalePending = -1;
    Require(sceNpCalloutStartOnCtx64(&ctx, &staleCallout, 1000, nullptr, nullptr) == NP_NOT_INITIALIZED,
        "CalloutStart rejects torn-down context with stale initialized flag");
    Require(sceNpCalloutStopOnCtx(&ctx, &staleCallout, &stalePending) == NP_NOT_INITIALIZED,
        "CalloutStop rejects torn-down context with stale initialized flag");
    sceNpCalloutTermCtx(&ctx);
    Require(ctx.initialized == 0, "CalloutTerm retry clears stale initialized flag without double teardown");
    Require(sceNpCalloutInitCtx(&ctx, "np-fault-test-reinit", 0x4000, 0, 0) == 0, "callout context reinitializes after retry");
    sceNpCalloutTermCtx(&ctx);

    ProtectablePage calloutPage;
    auto* roCtx = calloutPage.As<NpCalloutContext>();
    *roCtx = {};
    Require(sceNpCalloutInitCtx(roCtx, "np-worker-dequeue", 0x4000, 0, 0) == 0, "worker dequeue callout context initializes");
    CalloutBarrier barrier{};
    NpCallout gateTask{};
    Require(sceNpCalloutStartOnCtx64(roCtx, &gateTask, 0, &BarrierCalloutHandler, &barrier) == 0,
        "worker gate callout starts");
    {
        std::unique_lock lock(barrier.mutex);
        Require(barrier.cv.wait_for(lock, std::chrono::seconds(5), [&] { return barrier.entered; }),
            "callout worker entered barrier callback");
    }
    std::atomic<int> dequeueCalls{0};
    NpCallout dequeueTask{};
    Require(sceNpCalloutStartOnCtx64(roCtx, &dequeueTask, 0, &CountCalloutHandler, &dequeueCalls) == 0,
        "worker dequeue callout starts");
    calloutPage.SetWritable(false);
    {
        std::lock_guard lock(barrier.mutex);
        barrier.release = true;
    }
    barrier.cv.notify_all();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool workerStopped = false;
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        try {
            if (sceNpCalloutStartOnCtx64(roCtx, &dequeueTask, 1000, &CountCalloutHandler, &dequeueCalls) == NP_NOT_INITIALIZED) {
                workerStopped = true;
                break;
            }
        } catch (const std::runtime_error&) {
        }
    }
    Require(workerStopped, "callout worker stops after dequeue CopyOut fails");
    Require(dequeueCalls.load(std::memory_order_relaxed) == 0, "failed dequeue CopyOut does not invoke callback");
    calloutPage.SetWritable(true);
    Require(sceNpCalloutStartOnCtx64(roCtx, &dequeueTask, 1000, &CountCalloutHandler, &dequeueCalls) == NP_NOT_INITIALIZED,
        "CalloutStart rejects context after worker exits on dequeue failure");
    roCtx->cond = nullptr;
    roCtx->mutex = nullptr;
    sceNpCalloutTermCtx(roCtx);
    Require(roCtx->initialized == 0, "CalloutTerm cleans up stopped worker using saved handles");

    NpCalloutContext overlapCtx{};
    Require(sceNpCalloutInitCtx(&overlapCtx, "np-overlap-term", 0x4000, 0, 0) == 0,
        "overlapping teardown callout context initializes");
    CalloutBarrier overlapBarrier{};
    NpCallout overlapGateTask{};
    Require(sceNpCalloutStartOnCtx64(&overlapCtx, &overlapGateTask, 0, &BarrierCalloutHandler, &overlapBarrier) == 0,
        "overlapping teardown gate callout starts");
    {
        std::unique_lock lock(overlapBarrier.mutex);
        Require(overlapBarrier.cv.wait_for(lock, std::chrono::seconds(5), [&] { return overlapBarrier.entered; }),
            "overlapping teardown worker entered barrier callback");
    }
    std::atomic<bool> term1Done{false};
    std::atomic<bool> term2Done{false};
    std::thread term1([&] {
        sceNpCalloutTermCtx(&overlapCtx);
        term1Done.store(true, std::memory_order_release);
    });
    NpCallout overlapProbeTask{};
    const auto termStartDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool teardownStarted = false;
    while (std::chrono::steady_clock::now() < termStartDeadline) {
        if (sceNpCalloutStartOnCtx64(&overlapCtx, &overlapProbeTask, 1000, nullptr, nullptr) == NP_NOT_INITIALIZED) {
            teardownStarted = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    Require(teardownStarted, "first CalloutTerm claimed teardown ownership");
    std::thread term2([&] {
        sceNpCalloutTermCtx(&overlapCtx);
        term2Done.store(true, std::memory_order_release);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Require(!term1Done.load(std::memory_order_acquire) && !term2Done.load(std::memory_order_acquire) && overlapCtx.initialized == 1,
        "second CalloutTerm waits for in-flight teardown without clearing initialized");
    {
        std::lock_guard lock(overlapBarrier.mutex);
        overlapBarrier.release = true;
    }
    overlapBarrier.cv.notify_all();
    term1.join();
    term2.join();
    Require(term1Done.load(std::memory_order_acquire) && term2Done.load(std::memory_order_acquire) && overlapCtx.initialized == 0,
        "overlapping CalloutTerm calls complete cleanly");
    Require(sceNpCalloutInitCtx(&overlapCtx, "np-overlap-reinit", 0x4000, 0, 0) == 0,
        "callout context reinitializes cleanly after overlapping teardown");
    Require(overlapCtx.initialized == 1 && overlapCtx.mutex != nullptr && overlapCtx.cond != nullptr,
        "reinitialized callout context retains valid guest handles");
    sceNpCalloutTermCtx(&overlapCtx);
    Require(overlapCtx.initialized == 0, "reinitialized callout context terminates cleanly");

    ProtectablePage stopPage;
    auto* roStopCtx = stopPage.As<NpCalloutContext>();
    *roStopCtx = {};
    Require(sceNpCalloutInitCtx(roStopCtx, "np-ro-stop", 0x4000, 0, 0) == 0,
        "read-only stop callout context initializes");
    NpCallout firstStopTask{};
    NpCallout secondStopTask{};
    std::atomic<int> stopCalls{0};
    Require(sceNpCalloutStartOnCtx64(roStopCtx, &firstStopTask, 60000000ULL, &CountCalloutHandler, &stopCalls) == 0,
        "first stop test callout queues");
    Require(sceNpCalloutStartOnCtx64(roStopCtx, &secondStopTask, 61000000ULL, &CountCalloutHandler, &stopCalls) == 0,
        "second stop test callout queues");
    stopPage.SetWritable(false);
    int stopWasPending = -1;
    Require(sceNpCalloutStopOnCtx(roStopCtx, &secondStopTask, &stopWasPending) == 0 && stopWasPending == 1,
        "CalloutStop unlinks non-head node on read-only context");
    stopWasPending = -1;
    Require(sceNpCalloutStopOnCtx(roStopCtx, &secondStopTask, &stopWasPending) == 0 && stopWasPending == 0,
        "CalloutStop succeeds with wasPending=0 for absent node on read-only context");
    Require(Faults([&] { sceNpCalloutStopOnCtx(roStopCtx, &firstStopTask, &stopWasPending); }),
        "CalloutStop faults when unlinking head on read-only context");
    stopPage.SetWritable(true);
    stopWasPending = -1;
    Require(sceNpCalloutStopOnCtx(roStopCtx, &firstStopTask, &stopWasPending) == 0 && stopWasPending == 1,
        "CalloutStop unlinks head cleanly after context becomes writable");
    sceNpCalloutTermCtx(roStopCtx);
    Require(roStopCtx->initialized == 0, "read-only stop callout context terminates cleanly");

    NpKernelMemory emptyKernelMem{};
    region.WriteReadOnly(&emptyKernelMem, sizeof(emptyKernelMem));
    Require(Faults([&] { sceNpFreeKernelMemory(region.ReadOnly<NpKernelMemory>()); }),
        "freeing empty read-only kernel memory descriptor faults");
    Require(sceNpFreeKernelMemory(&emptyKernelMem) == 0 && emptyKernelMem.address == nullptr,
        "freeing empty writable kernel memory descriptor succeeds");

    ProtectablePage descriptorPageA;
    auto* memA = descriptorPageA.As<NpKernelMemory>();
    *memA = {};
    void* addrA = nullptr;
    Require(sceNpAllocateKernelMemoryNoAlignment(0x4000, "np-fault-a", &addrA, memA) == 0 && addrA != nullptr,
        "kernel memory A allocates");
    const std::uint64_t sizeA = memA->size;
    static_cast<std::uint8_t*>(addrA)[0] = 0x5A;

    descriptorPageA.SetWritable(false);
    Require(Faults([&] { sceNpFreeKernelMemory(memA); }),
        "freeing read-only kernel memory descriptor A faults");
    Require(memA->address == addrA && static_cast<std::uint8_t*>(addrA)[0] == 0x5A,
        "kernel memory A remains mapped and descriptor intact after read-only free fault");
    descriptorPageA.SetWritable(true);
    Require(sceNpFreeKernelMemory(memA) == 0 && memA->address == nullptr,
        "kernel memory A frees cleanly after descriptor becomes writable");

    constexpr int MAP_FIXED_FLAG = 0x10;
    void* reserved = addrA;
    Require(sceKernelReserveVirtualRange(&reserved, sizeA, MAP_FIXED_FLAG, 0) == 0 && reserved == addrA,
        "reserved virtual range reclaims A original address");

    NpKernelMemory memB{};
    memB.address = reserved;
    void* addrB = nullptr;
    Require(sceNpAllocateKernelMemoryNoAlignment(0x4000, "np-fault-b", &addrB, &memB) == 0 && addrB == addrA,
        "kernel memory B reuses A original address");
    static_cast<std::uint8_t*>(addrB)[0] = 0xA5;

    Require(sceNpFreeKernelMemory(memA) == 0 && memA->address == nullptr,
        "retrying free on cleared kernel memory descriptor A is a no-op");
    Require(static_cast<std::uint8_t*>(addrB)[0] == 0xA5,
        "kernel memory B remains mapped after retrying cleared descriptor A");
    Require(sceNpFreeKernelMemory(&memB) == 0 && memB.address == nullptr, "kernel memory B frees cleanly");

    NpKernelMemory memReloc{};
    void* addrReloc = nullptr;
    Require(sceNpAllocateKernelMemoryNoAlignment(0x4000, "np-reloc", &addrReloc, &memReloc) == 0 && addrReloc != nullptr,
        "kernel memory for relocation test allocates");
    NpKernelMemory memRelocCopy = memReloc;
    Require(sceNpFreeKernelMemory(&memRelocCopy) == 0 && memRelocCopy.address == nullptr,
        "relocated kernel memory descriptor frees cleanly");

    alignas(16) std::array<std::uint8_t, 0x8000> heapStorage{};
    ProtectablePage heapPageA;
    auto* heapA = heapPageA.As<NpHeap>();
    *heapA = {};
    Require(sceNpHeapInit(heapA, heapStorage.data(), heapStorage.size(), "np-heap-a") == 0 && heapA->mspace != nullptr,
        "heap A initializes");
    void* const mspaceA = heapA->mspace;

    heapPageA.SetWritable(false);
    Require(Faults([&] { sceNpHeapDestroy(heapA); }),
        "destroying read-only heap descriptor A faults");
    Require(heapA->mspace == mspaceA, "heap descriptor A remains intact after read-only destroy fault");
    void* blockA = _sceNpHeapMalloc(heapA, 64);
    Require(blockA != nullptr, "heap A arena remains usable after read-only destroy fault");
    _sceNpHeapFree(heapA, blockA);

    heapPageA.SetWritable(true);
    NpHeap heapACopy = *heapA;
    sceNpHeapDestroy(heapA);
    Require(heapA->mspace == nullptr, "heap A destroys cleanly after descriptor becomes writable");
    sceNpHeapDestroy(&heapACopy);
    Require(heapACopy.mspace == nullptr, "destroying already-destroyed heap descriptor leaves it cleared");

    NpHeap heapB{};
    Require(sceNpHeapInit(&heapB, heapStorage.data(), heapStorage.size(), "np-heap-b") == 0 && heapB.mspace != nullptr,
        "heap B initializes over same backing storage");
    void* blockB = _sceNpHeapMalloc(&heapB, 64);
    Require(blockB != nullptr, "heap B allocates block");
    static_cast<std::uint8_t*>(blockB)[0] = 0x3C;

    sceNpHeapDestroy(heapA);
    Require(heapA->mspace == nullptr, "retrying destroy on cleared heap descriptor A is a no-op");
    Require(static_cast<std::uint8_t*>(blockB)[0] == 0x3C, "heap B block remains intact after retrying cleared heap A");
    void* blockB2 = _sceNpHeapMalloc(&heapB, 32);
    Require(blockB2 != nullptr, "heap B arena remains active after retrying cleared heap A");
    _sceNpHeapFree(&heapB, blockB2);
    _sceNpHeapFree(&heapB, blockB);
    sceNpHeapDestroy(&heapB);
    Require(heapB.mspace == nullptr, "heap B destroys cleanly");
}

template <typename T>
void RequireZeroTrailingPadding(const T& object, std::size_t paddingOffset, const char* message) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&object);
    for (std::size_t i = paddingOffset; i < sizeof(T); ++i) {
        Require(bytes[i] == 0, message);
    }
}

void TestSyncObjectFaults(const GuardRegion& region) {
    NpSemaphoreObject semaObj{};
    std::memset(&semaObj, 0xAA, sizeof(semaObj));
    _ZN3sce2np9SemaphoreC1Ev(&semaObj);
    RequireZeroTrailingPadding(semaObj, offsetof(NpSemaphoreObject, state) + sizeof(semaObj.state),
        "Semaphore C1 zeroes trailing padding bytes");

    NpMutexObject mutexObj{};
    std::memset(&mutexObj, 0xAA, sizeof(mutexObj));
    _ZN3sce2np5MutexC1Ev(&mutexObj);
    RequireZeroTrailingPadding(mutexObj, offsetof(NpMutexObject, isInit) + sizeof(mutexObj.isInit),
        "Mutex C1 zeroes trailing padding bytes");

    NpEventFlagObject flagObj{};
    std::memset(&flagObj, 0xAA, sizeof(flagObj));
    _ZN3sce2np9EventFlagC1Ev(&flagObj);
    RequireZeroTrailingPadding(flagObj, offsetof(NpEventFlagObject, state) + sizeof(flagObj.state),
        "EventFlag C1 zeroes trailing padding bytes");

    NpSemaphoreObject zeroSema{};
    region.WriteReadOnly(&zeroSema, sizeof(zeroSema));
    Require(Faults([&] { _ZN3sce2np9SemaphoreC1Ev(nullptr); }), "Semaphore C1 null faults");
    Require(Faults([&] { _ZN3sce2np9SemaphoreC1Ev(region.ReadOnly<NpSemaphoreObject>()); }), "Semaphore C1 read-only faults");
    Require(Faults([&] { _ZNK3sce2np9Semaphore6IsInitEv(region.Unmapped<NpSemaphoreObject>()); }), "Semaphore IsInit unmapped faults");
    Require(Faults([&] { _ZN3sce2np9Semaphore6CreateEiiPKc(region.ReadOnly<NpSemaphoreObject>(), 0, 1, "s"); }), "Semaphore Create read-only faults");
    Require(Faults([&] { _ZN3sce2np9Semaphore7DestroyEv(region.ReadOnly<NpSemaphoreObject>()); }), "Semaphore Destroy read-only faults");
    Require(Faults([&] { _ZN3sce2np9Semaphore4WaitEj(region.Unmapped<NpSemaphoreObject>(), 0); }), "Semaphore Wait unmapped faults");
    Require(Faults([&] { _ZN3sce2np9Semaphore6SignalEv(region.Unmapped<NpSemaphoreObject>()); }), "Semaphore Signal unmapped faults");

    NpMutexObject zeroMutex{};
    region.WriteReadOnly(&zeroMutex, sizeof(zeroMutex));
    Require(Faults([&] { _ZN3sce2np5MutexC1Ev(nullptr); }), "Mutex C1 null faults");
    Require(Faults([&] { _ZN3sce2np5MutexC1Ev(region.ReadOnly<NpMutexObject>()); }), "Mutex C1 read-only faults");
    Require(Faults([&] { _ZN3sce2np5Mutex4InitEPKcj(region.ReadOnly<NpMutexObject>(), "m", 0); }), "Mutex Init read-only faults");
    Require(Faults([&] { _ZN3sce2np5Mutex7DestroyEv(region.ReadOnly<NpMutexObject>()); }), "Mutex Destroy read-only faults");
    Require(Faults([&] { _ZN3sce2np5Mutex4LockEv(region.Unmapped<NpMutexObject>()); }), "Mutex Lock unmapped faults");
    Require(Faults([&] { _ZN3sce2np5Mutex6UnlockEv(region.Unmapped<NpMutexObject>()); }), "Mutex Unlock unmapped faults");
    Require(Faults([&] { _ZN3sce2np5Mutex7TryLockEv(region.Unmapped<NpMutexObject>()); }), "Mutex TryLock unmapped faults");

    NpCondObject zeroCond{};
    region.WriteReadOnly(&zeroCond, sizeof(zeroCond));
    Require(Faults([&] { _ZN3sce2np4CondC1Ev(nullptr); }), "Cond C1 null faults");
    Require(Faults([&] { _ZN3sce2np4CondC1Ev(region.ReadOnly<NpCondObject>()); }), "Cond C1 read-only faults");
    Require(Faults([&] { _ZNK3sce2np4Cond6IsInitEv(region.Unmapped<NpCondObject>()); }), "Cond IsInit unmapped faults");
    Require(Faults([&] { _ZN3sce2np4Cond4InitEPKcPNS0_5MutexE(region.ReadOnly<NpCondObject>(), "c", nullptr); }), "Cond Init read-only faults");
    Require(Faults([&] { _ZN3sce2np4Cond7DestroyEv(region.ReadOnly<NpCondObject>()); }), "Cond Destroy read-only faults");
    Require(Faults([&] { _ZN3sce2np4Cond6SignalEv(region.Unmapped<NpCondObject>()); }), "Cond Signal unmapped faults");

    NpEventFlagObject zeroFlag{};
    region.WriteReadOnly(&zeroFlag, sizeof(zeroFlag));
    Require(Faults([&] { _ZN3sce2np9EventFlagC1Ev(nullptr); }), "EventFlag C1 null faults");
    Require(Faults([&] { _ZN3sce2np9EventFlagC1Ev(region.ReadOnly<NpEventFlagObject>()); }), "EventFlag C1 read-only faults");
    Require(Faults([&] { _ZN3sce2np9EventFlag6CreateEPKcj(region.ReadOnly<NpEventFlagObject>(), "f", 0); }), "EventFlag Create read-only faults");
    Require(Faults([&] { _ZN3sce2np9EventFlag4OpenEPKc(region.ReadOnly<NpEventFlagObject>(), "f"); }), "EventFlag Open read-only faults");
    Require(Faults([&] { _ZN3sce2np9EventFlag7DestroyEv(region.ReadOnly<NpEventFlagObject>()); }), "EventFlag Destroy read-only faults");
    Require(Faults([&] { _ZN3sce2np9EventFlag3SetEm(region.Unmapped<NpEventFlagObject>(), 1); }), "EventFlag Set unmapped faults");
    Require(Faults([&] { _ZN3sce2np9EventFlag5ClearEm(region.Unmapped<NpEventFlagObject>(), 1); }), "EventFlag Clear unmapped faults");
}

void TestValueObjectAndStringsFaults(const GuardRegion& region) {
    NpRefObject refObj{};
    std::memset(&refObj, 0xAA, sizeof(refObj));
    _ZN3sce2np9RefObjectC1Ev(&refObj);
    RequireZeroTrailingPadding(refObj, offsetof(NpRefObject, refCount) + sizeof(refObj.refCount),
        "RefObject C1 zeroes trailing padding bytes");

    Require(Faults([&] { _ZN3sce2np9RefObjectC1Ev(region.ReadOnly<NpRefObject>()); }), "RefObject C1 read-only faults");
    Require(Faults([&] { _ZN3sce2np9RefObject6AddRefEv(region.ReadOnly<NpRefObject>()); }), "RefObject AddRef read-only faults");
    Require(Faults([&] { _ZN3sce2np9RefObject7ReleaseEv(region.Unmapped<NpRefObject>()); }), "RefObject Release unmapped faults");

    NpRefObject badVtable{region.Unmapped<const void*>(), 1};
    Require(Faults([&] { _ZN3sce2np9RefObject7ReleaseEv(&badVtable); }), "RefObject Release with unmapped vtable faults");

    NpTitleIdObject validTitleId{};
    _ZN3sce2np9NpTitleIdC1Ev(&validTitleId);
    Require(Faults([&] { _ZN3sce2np9NpTitleIdC1ERKS1_(&validTitleId, region.Unmapped<NpTitleIdObject>()); }), "NpTitleId copy unmapped faults");
    Require(Faults([&] { _ZN3sce2np9NpTitleIdaSERKS1_(region.ReadOnly<NpTitleIdObject>(), &validTitleId); }), "NpTitleId assign read-only faults");
    Require(Faults([&] { _ZN3sce2np9NpTitleId5ClearEv(region.ReadOnly<NpTitleIdObject>()); }), "NpTitleId clear read-only faults");
    Require(Faults([&] { _ZNK3sce2np9NpTitleId7IsEmptyEv(region.GuardCrossing<NpTitleIdObject>()); }), "NpTitleId IsEmpty guard crossing faults");
    Require(Faults([&] { _ZN3sce2np9NpTitleId5ParseEPS1_PKcm(region.ReadOnly<NpTitleIdObject>(), "ABCD12345_00", 12); }), "NpTitleId Parse read-only out faults");
    Require(Faults([&] { _ZN3sce2npeqERKNS0_9NpTitleIdES3_(region.Unmapped<NpTitleIdObject>(), &validTitleId); }), "NpTitleId == unmapped faults");

    NpTitleSecretObject validSecret{};
    _ZN3sce2np13NpTitleSecretC1Ev(&validSecret);
    Require(Faults([&] { _ZN3sce2np13NpTitleSecretC1ERKS1_(&validSecret, region.Unmapped<NpTitleSecretObject>()); }), "NpTitleSecret copy unmapped faults");
    Require(Faults([&] { _ZN3sce2np13NpTitleSecretaSERKS1_(region.ReadOnly<NpTitleSecretObject>(), &validSecret); }), "NpTitleSecret assign read-only faults");
    Require(Faults([&] { _ZNK3sce2np13NpTitleSecret7IsEmptyEv(region.GuardCrossing<NpTitleSecretObject>()); }), "NpTitleSecret IsEmpty guard crossing faults");

    NpCommIdObject validCommId{};
    _ZN3sce2np8NpCommIdC1Ev(&validCommId);
    Require(Faults([&] { _ZN3sce2np8NpCommIdC1ERKS1_(&validCommId, region.Unmapped<NpCommIdObject>()); }), "NpCommId copy unmapped faults");
    Require(Faults([&] { _ZN3sce2np8NpCommId5ClearEv(region.ReadOnly<NpCommIdObject>()); }), "NpCommId clear read-only faults");
    Require(Faults([&] { _ZNK3sce2np8NpCommId7IsEmptyEv(region.GuardCrossing<NpCommIdObject>()); }), "NpCommId IsEmpty guard crossing faults");

    char dst[8]{};
    std::memset(dst, 'X', sizeof(dst));
    std::size_t dstLen = 99;
    errno = SENTINEL_ERRNO;
    Require(sceNpUtilJsonGetOneChar(dst, sizeof(dst), region.Unmapped<const char>(), 4, &dstLen, nullptr) == NP_UTIL_INVALID && errno == SENTINEL_ERRNO,
        "JsonGetOneChar unmapped src returns invalid argument and keeps errno");
    Require(sceNpUtilJsonGetOneChar(dst, sizeof(dst), "a", 1, &dstLen, region.ReadOnly<std::size_t>()) == NP_UTIL_INVALID && errno == SENTINEL_ERRNO,
        "JsonGetOneChar read-only consumed returns invalid argument and keeps errno");
    Require(dst[0] == 'X' && dstLen == 99, "JsonGetOneChar avoids partial writes when consumed is read-only");
}

}

int main() {
    GuardRegion region;
    TestAtomicsFaults(region);
    TestHeapAndAllocatorFaults(region);
    TestTimeAndCalloutFaults(region);
    TestSyncObjectFaults(region);
    TestValueObjectAndStringsFaults(region);
    TestStreamSkipSemantics(region);
    std::puts("NP common pointer fault tests passed");
    return 0;
}
