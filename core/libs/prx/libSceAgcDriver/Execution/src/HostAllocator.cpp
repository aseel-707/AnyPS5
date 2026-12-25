#ifdef _WIN32

#include "prx/libSceAgcDriver/Execution/include/HeapOwners.hpp"
#include "prx/libc/include/Api.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <intrin.h>
#include <malloc.h>
#include <new>
#include <span>
#include <utility>
#include <windows.h>
#include <xmmintrin.h>

namespace {

constexpr std::size_t Granule = 16;
constexpr std::size_t LargestShared = 1024;
constexpr std::size_t SharedClasses = LargestShared / Granule;
constexpr std::size_t LargestCached = 4096;
constexpr std::size_t Classes = LargestCached / Granule;
constexpr std::size_t SmallestKept = sizeof(void*);
constexpr std::uintptr_t HeldBits = Granule - 1;
constexpr std::size_t LargeThreadBytes = 4 * 1024 * 1024;
constexpr std::size_t LargeClassBytes = 256 * 1024;
constexpr std::uint32_t TrimInterval = 1u << 16;

constexpr std::size_t LargestMedium = 1024 * 1024;

std::atomic<std::int64_t> heldBytes[3];

bool ReadTracing() noexcept {
    const DWORD error = GetLastError();
    SetLastError(ERROR_SUCCESS);
    const bool set = GetEnvironmentVariableW(L"APS5_TRACE_HOST_MEMORY", nullptr, 0) != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    SetLastError(error);
    return set;
}

bool Tracing() noexcept {
    enum : int { Unknown, Off, On };
    static constinit std::atomic<int> state{Unknown};
    auto current = state.load(std::memory_order_relaxed);
    if (current == Unknown) {
        const int read = ReadTracing() ? On : Off;
        current = state.compare_exchange_strong(current, read, std::memory_order_relaxed) ? read : current;
    }
    return current == On;
}

constexpr std::size_t SiteSlots = 1024;
constexpr std::size_t BlockSlots = 16384;
constexpr unsigned WalkedFrames = 32;

struct SiteTable {
    SRWLOCK lock = SRWLOCK_INIT;
    AgcDriver::HostAllocationSite sites[SiteSlots];
    std::size_t siteCount = 0;
    void* blocks[BlockSlots] = {};
    std::uint16_t blockSites[BlockSlots] = {};
    std::size_t blockCount = 0;
};

constinit SiteTable siteTable;

std::size_t BlockSlot(const void* block) noexcept {
    return static_cast<std::size_t>((reinterpret_cast<std::uintptr_t>(block) >> 4) * 0x9e3779b97f4a7c15ull >> 50);
}

static_assert(BlockSlots == std::size_t{1} << (64 - 50));

struct CallerWalk {
    std::array<std::uint32_t, AgcDriver::HostAllocationSite::MaxFrames> frames{};
    std::size_t kept = 0;
    unsigned walked = 0;
};

std::pair<std::uintptr_t, std::uintptr_t> OwnModule() noexcept {
    HMODULE handle = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(&siteTable), &handle)) return {};
    const auto base = reinterpret_cast<std::uintptr_t>(handle);
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<std::uintptr_t>(reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew));
    return {base, base + headers->OptionalHeader.SizeOfImage};
}

_Unwind_Reason_Code APS5_VABI KeepCaller(_Unwind_Context* context, void* argument) {
    static const auto module = OwnModule();
    auto& walk = *static_cast<CallerWalk*>(argument);
    const auto address = static_cast<std::uintptr_t>(_Unwind_GetIP_nid_postfix(context));
    if (walk.walked != 0 && address >= module.first && address < module.second) walk.frames[walk.kept++] = static_cast<std::uint32_t>(address - module.first);
    return walk.kept == walk.frames.size() || ++walk.walked == WalkedFrames ? _URC_NORMAL_STOP : _URC_NO_REASON;
}

void AddSite(void* block, std::size_t bytes, const std::array<std::uint32_t, AgcDriver::HostAllocationSite::MaxFrames>& frames) noexcept {
    auto& table = siteTable;
    AcquireSRWLockExclusive(&table.lock);
    if (table.blockCount < BlockSlots / 2) {
        std::size_t site = 0, unused = SiteSlots;
        for (; site < table.siteCount && table.sites[site].frames != frames; ++site) {
            if (table.sites[site].blocks == 0) unused = site;
        }
        if (site == table.siteCount) {
            site = unused != SiteSlots ? unused : table.siteCount < SiteSlots ? table.siteCount++ : SiteSlots;
            if (site != SiteSlots) table.sites[site].frames = frames;
        }
        if (site != SiteSlots) {
            auto slot = BlockSlot(block);
            while (table.blocks[slot] != nullptr) slot = (slot + 1) % BlockSlots;
            table.blocks[slot] = block;
            table.blockSites[slot] = static_cast<std::uint16_t>(site);
            ++table.blockCount;
            ++table.sites[site].blocks;
            table.sites[site].bytes += bytes;
        }
    }
    ReleaseSRWLockExclusive(&table.lock);
}

void RemoveSite(void* block, std::size_t bytes) noexcept {
    auto& table = siteTable;
    AcquireSRWLockExclusive(&table.lock);
    auto slot = BlockSlot(block);
    while (table.blocks[slot] != nullptr && table.blocks[slot] != block) slot = (slot + 1) % BlockSlots;
    if (table.blocks[slot] == block) {
        auto& site = table.sites[table.blockSites[slot]];
        --site.blocks;
        site.bytes -= bytes;
        --table.blockCount;
        auto hole = slot;
        for (auto next = (slot + 1) % BlockSlots; table.blocks[next] != nullptr; next = (next + 1) % BlockSlots) {
            if ((next - BlockSlot(table.blocks[next])) % BlockSlots < (next - hole) % BlockSlots) continue;
            table.blocks[hole] = table.blocks[next];
            table.blockSites[hole] = table.blockSites[next];
            hole = next;
        }
        table.blocks[hole] = nullptr;
    }
    ReleaseSRWLockExclusive(&table.lock);
}

void Count(void* block, std::int64_t sign) noexcept {
    const auto bytes = _msize(block);
    heldBytes[bytes <= LargestCached ? 0 : bytes <= LargestMedium ? 1 : 2].fetch_add(sign * static_cast<std::int64_t>(bytes), std::memory_order_relaxed);
    if (sign < 0 && bytes > LargestMedium) RemoveSite(block, bytes);
}

void* HeapAllocate(std::size_t bytes) noexcept {
    void* block = std::malloc(bytes);
    if (block != nullptr && Tracing()) Count(block, 1);
    return block;
}

void HeapFree(void* block) noexcept {
    if (Tracing()) Count(block, -1);
    std::free(block);
}

constexpr std::uint16_t Depth(std::size_t sizeClass) {
    if (sizeClass >= SharedClasses) return static_cast<std::uint16_t>(std::max<std::size_t>(2, LargeClassBytes / ((sizeClass + 1) * Granule)));
    return sizeClass < 256 / Granule ? 64 : 16;
}

struct FreeBlock {
    std::uintptr_t link;
};

FreeBlock* Next(const FreeBlock* block) noexcept {
    return reinterpret_cast<FreeBlock*>(block->link & ~HeldBits);
}

std::size_t Held(const FreeBlock* block, std::size_t sizeClass) noexcept {
    return sizeClass * Granule + (block->link & HeldBits) + 1;
}

struct Cache {
    FreeBlock* heads[Classes];
    std::uint16_t counts[Classes];
    std::uint8_t touched[Classes];
    std::size_t largeBytes;
    std::uint32_t largeOperations;
};

constexpr std::size_t DepotSlots = 64;
constexpr std::size_t DepotClassBytes = 256 * 1024;

constexpr std::size_t ListBytes(std::size_t sizeClass) {
    return Depth(sizeClass) * (sizeClass + 1) * Granule;
}

constexpr std::size_t KeptLists(std::size_t sizeClass) {
    return std::min(DepotSlots, DepotClassBytes / ListBytes(sizeClass));
}

static_assert(KeptLists(SharedClasses - 1) >= 1);

struct Depot {
    SRWLOCK lock = SRWLOCK_INIT;
    FreeBlock* lists[DepotSlots] = {};
    std::uint16_t count = 0;
};

Depot depots[SharedClasses];

bool KeepList(std::size_t sizeClass, FreeBlock* list) noexcept {
    auto& depot = depots[sizeClass];
    const auto limit = KeptLists(sizeClass);
    AcquireSRWLockExclusive(&depot.lock);
    const bool kept = depot.count < limit;
    if (kept) depot.lists[depot.count++] = list;
    ReleaseSRWLockExclusive(&depot.lock);
    return kept;
}

FreeBlock* TakeList(std::size_t sizeClass) noexcept {
    auto& depot = depots[sizeClass];
    AcquireSRWLockExclusive(&depot.lock);
    FreeBlock* list = depot.count != 0 ? depot.lists[--depot.count] : nullptr;
    ReleaseSRWLockExclusive(&depot.lock);
    return list;
}

Cache* const Closed = reinterpret_cast<Cache*>(std::uintptr_t{1});

constexpr unsigned long TlsSlotsOffset = 0x1480;
constexpr DWORD DirectSlots = 64;

constexpr DWORD Unset = TLS_OUT_OF_INDEXES;
constexpr DWORD Failed = TLS_OUT_OF_INDEXES - 1;
std::atomic<DWORD> tlsSlot{Unset};
std::atomic<DWORD> flsSlot{FLS_OUT_OF_INDEXES};

void Drain(Cache* cache) noexcept {
    for (std::size_t sizeClass = 0; sizeClass < Classes; ++sizeClass) {
        while (FreeBlock* block = cache->heads[sizeClass]) {
            cache->heads[sizeClass] = Next(block);
            HeapFree(block);
        }
        cache->counts[sizeClass] = 0;
    }
}

void WINAPI ThreadEnded(void* data) {
    auto* cache = static_cast<Cache*>(data);
    if (cache == nullptr || cache == Closed) return;
    const auto slot = tlsSlot.load(std::memory_order_acquire);
    if (slot < Failed) TlsSetValue(slot, Closed);
    Drain(cache);
    std::free(cache);
}

DWORD Slot() noexcept {
    auto slot = tlsSlot.load(std::memory_order_acquire);
    if (slot != Unset) return slot;
    const DWORD error = GetLastError();
    const DWORD fls = FlsAlloc(ThreadEnded);
    DWORD tls = fls == FLS_OUT_OF_INDEXES ? TLS_OUT_OF_INDEXES : TlsAlloc();
    if (tls == TLS_OUT_OF_INDEXES || tls >= Failed) {
        if (tls != TLS_OUT_OF_INDEXES) TlsFree(tls);
        if (fls != FLS_OUT_OF_INDEXES) FlsFree(fls);
        tls = Failed;
    }
    DWORD expected = Unset;
    if (tlsSlot.compare_exchange_strong(expected, tls, std::memory_order_acq_rel)) {
        if (tls != Failed) flsSlot.store(fls, std::memory_order_release);
        SetLastError(error);
        return tls;
    }
    if (tls != Failed) {
        TlsFree(tls);
        FlsFree(fls);
    }
    SetLastError(error);
    return expected;
}

Cache* SlotValue(DWORD slot) noexcept {
    if (slot < DirectSlots) return reinterpret_cast<Cache*>(__readgsqword(TlsSlotsOffset + slot * sizeof(void*)));
    const DWORD error = GetLastError();
    auto* value = static_cast<Cache*>(TlsGetValue(slot));
    SetLastError(error);
    return value;
}

Cache* CreateCache(DWORD slot) noexcept {
    const auto fls = flsSlot.load(std::memory_order_acquire);
    if (fls == FLS_OUT_OF_INDEXES) return nullptr;
    auto* cache = static_cast<Cache*>(std::calloc(1, sizeof(Cache)));
    if (cache == nullptr) return nullptr;
    const DWORD error = GetLastError();
    if (!FlsSetValue(fls, cache) || !TlsSetValue(slot, cache)) {
        FlsSetValue(fls, nullptr);
        std::free(cache);
        cache = nullptr;
    }
    SetLastError(error);
    return cache;
}

Cache* CurrentCache() noexcept {
    const auto slot = Slot();
    if (slot == Failed) return nullptr;
    auto* cache = SlotValue(slot);
    if (cache == Closed) return nullptr;
    return cache != nullptr ? cache : CreateCache(slot);
}

void TrimLarge(Cache* cache) noexcept {
    for (std::size_t sizeClass = SharedClasses; sizeClass < Classes; ++sizeClass) {
        if (cache->touched[sizeClass] != 0) {
            cache->touched[sizeClass] = 0;
            continue;
        }
        while (FreeBlock* block = cache->heads[sizeClass]) {
            cache->heads[sizeClass] = Next(block);
            cache->largeBytes -= Held(block, sizeClass);
            HeapFree(block);
        }
        cache->counts[sizeClass] = 0;
    }
}

bool Keep(Cache* cache, FreeBlock* block, std::size_t held) noexcept {
    const auto sizeClass = (held - 1) / Granule;
    if (sizeClass >= SharedClasses) {
        if ((++cache->largeOperations & (TrimInterval - 1)) == 0) TrimLarge(cache);
        if (cache->counts[sizeClass] == Depth(sizeClass) || cache->largeBytes + held > LargeThreadBytes) return false;
        cache->largeBytes += held;
    } else {
        if (cache->counts[sizeClass] == Depth(sizeClass) && KeepList(sizeClass, cache->heads[sizeClass])) {
            cache->heads[sizeClass] = nullptr;
            cache->counts[sizeClass] = 0;
        }
        if (cache->counts[sizeClass] == Depth(sizeClass)) return false;
    }
    block->link = reinterpret_cast<std::uintptr_t>(cache->heads[sizeClass]) | ((held - 1) & HeldBits);
    cache->heads[sizeClass] = block;
    ++cache->counts[sizeClass];
    return true;
}

void* TryAllocate(std::size_t bytes) noexcept {
    if (bytes == 0) bytes = 1;
    if (bytes <= LargestCached) {
        const auto sizeClass = (bytes - 1) / Granule;
        if (auto* cache = CurrentCache()) {
            if (cache->heads[sizeClass] == nullptr && sizeClass < SharedClasses) {
                if (FreeBlock* list = TakeList(sizeClass)) {
                    cache->heads[sizeClass] = list;
                    cache->counts[sizeClass] = Depth(sizeClass);
                }
            }
            if (FreeBlock* block = cache->heads[sizeClass]) {
                FreeBlock* next = Next(block);
                cache->heads[sizeClass] = next;
                --cache->counts[sizeClass];
                if (sizeClass >= SharedClasses) {
                    cache->largeBytes -= Held(block, sizeClass);
                    cache->touched[sizeClass] = 1;
                }
                if (next != nullptr) _mm_prefetch(reinterpret_cast<const char*>(next), _MM_HINT_T0);
                if (Held(block, sizeClass) >= bytes || _msize(block) >= bytes) return block;
                if (sizeClass == 0 || !Keep(cache, block, sizeClass * Granule)) HeapFree(block);
            }
        }
        return HeapAllocate((sizeClass + 1) * Granule);
    }
    return HeapAllocate(bytes);
}

void* Allocate(std::size_t bytes) {
    for (;;) {
        if (void* block = TryAllocate(bytes)) return block;
        const auto handler = std::get_new_handler();
        if (handler == nullptr) throw std::bad_alloc();
        handler();
    }
}

[[gnu::always_inline]] inline void NameSite(void* block, std::size_t requested) {
    if (requested <= LargestMedium || !Tracing()) return;
    const DWORD error = GetLastError();
    CallerWalk walk;
    _Unwind_Backtrace_nid_postfix(KeepCaller, &walk);
    AddSite(block, _msize(block), walk.frames);
    SetLastError(error);
}

void Release(void* block, std::size_t bytes = 0) noexcept {
    if (block == nullptr) return;
    if ((reinterpret_cast<std::uintptr_t>(block) & HeldBits) == 0) {
        if (auto* cache = CurrentCache()) {
            const auto held = bytes >= SmallestKept ? bytes : _msize(block);
            if (held >= SmallestKept && held < LargestCached + Granule
                && Keep(cache, static_cast<FreeBlock*>(block), std::min(held, LargestCached)))
                return;
        }
    }
    HeapFree(block);
}

}

std::optional<AgcDriver::HostAllocatorHeldBytes> AgcDriver::HostAllocatorHeld() noexcept {
    if (!Tracing()) return std::nullopt;
    const auto held = [](int kind) { return static_cast<std::uint64_t>(std::max<std::int64_t>(0, heldBytes[kind].load(std::memory_order_relaxed))); };
    return HostAllocatorHeldBytes{held(0), held(1), held(2)};
}

std::size_t AgcDriver::HostAllocatorLargeSites(std::span<HostAllocationSite> largest) noexcept {
    std::size_t count = 0;
    AcquireSRWLockShared(&siteTable.lock);
    for (std::size_t index = 0; index < siteTable.siteCount; ++index) {
        const auto& site = siteTable.sites[index];
        if (site.blocks == 0) continue;
        std::size_t at = count;
        while (at > 0 && largest[at - 1].bytes < site.bytes) --at;
        if (at == largest.size()) continue;
        if (count < largest.size()) ++count;
        for (auto move = count - 1; move > at; --move) largest[move] = largest[move - 1];
        largest[at] = site;
    }
    ReleaseSRWLockShared(&siteTable.lock);
    return count;
}

std::size_t HostAllocatorLargeBytes() noexcept {
    const auto* cache = CurrentCache();
    return cache != nullptr ? cache->largeBytes : 0;
}

std::size_t HostAllocatorDepotBytes(std::size_t blockBytes) noexcept {
    if (blockBytes == 0 || (blockBytes - 1) / Granule >= SharedClasses) return 0;
    const auto sizeClass = (blockBytes - 1) / Granule;
    auto& depot = depots[sizeClass];
    AcquireSRWLockExclusive(&depot.lock);
    const auto bytes = depot.count * ListBytes(sizeClass);
    ReleaseSRWLockExclusive(&depot.lock);
    return bytes;
}

void* operator new(std::size_t bytes) {
    void* block = Allocate(bytes);
    NameSite(block, bytes);
    return block;
}
void* operator new[](std::size_t bytes) {
    void* block = Allocate(bytes);
    NameSite(block, bytes);
    return block;
}
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    try {
        return Allocate(bytes);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
    try {
        return Allocate(bytes);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* block) noexcept { Release(block); }
void operator delete[](void* block) noexcept { Release(block); }
void operator delete(void* block, std::size_t bytes) noexcept { Release(block, bytes); }
void operator delete[](void* block, std::size_t bytes) noexcept { Release(block, bytes); }
void operator delete(void* block, const std::nothrow_t&) noexcept { Release(block); }
void operator delete[](void* block, const std::nothrow_t&) noexcept { Release(block); }

#endif
