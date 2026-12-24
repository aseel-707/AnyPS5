#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/MallocManagedSize.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <list>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace GuestHeap {
namespace {

constexpr std::uint32_t ReadWriteProtection = 0x04;

// Each block is preceded by a header holding the raw block address and its size in bytes.
constexpr std::size_t HeaderBytes = 2 * sizeof(void*);
constexpr std::size_t RawAlignment = 16;
constexpr std::size_t MinimumAlignment = 32;
constexpr std::size_t PageBytes = 0x4000;
constexpr std::size_t SpanBytes = 1u << 20;
constexpr std::size_t MaximumSmallBytes = 64u * 1024u;
// Large blocks are rounded up to this so that freed blocks are reused by later requests of similar size.
constexpr std::size_t LargeGranuleBytes = 64u * 1024u;

std::size_t alignUp(std::size_t value, std::size_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

struct Usage {
    std::atomic<std::size_t> system{0};
    std::atomic<std::size_t> maxSystem{0};
    std::atomic<std::size_t> inUse{0};
    std::atomic<std::size_t> maxInUse{0};
};

Usage& usage() {
    static Usage value;
    return value;
}

std::atomic<void (*)(const void*)>& freeObserver() {
    static std::atomic<void (*)(const void*)> value{nullptr};
    return value;
}

void notifyFreeObserver(const void* pointer) noexcept {
    if (const auto observer = freeObserver().load(std::memory_order_acquire)) {
        observer(pointer);
    }
}

std::atomic<void (*)(const void*, std::size_t, std::size_t)>& resizeObserver() {
    static std::atomic<void (*)(const void*, std::size_t, std::size_t)> value{nullptr};
    return value;
}

void notifyResizeObserver(const void* pointer, std::size_t requestedBytes, std::size_t usableBytes) noexcept {
    if (const auto observer = resizeObserver().load(std::memory_order_acquire)) {
        observer(pointer, requestedBytes, usableBytes);
    }
}

std::atomic<void (*)(const void*)>& resizePrepareObserver() {
    static std::atomic<void (*)(const void*)> value{nullptr};
    return value;
}

void prepareResizeObserver(const void* pointer) {
    if (const auto observer = resizePrepareObserver().load(std::memory_order_acquire)) {
        observer(pointer);
    }
}

void grow(std::atomic<std::size_t>& current, std::atomic<std::size_t>& peak, std::size_t bytes) {
    const auto now = current.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    auto seen = peak.load(std::memory_order_relaxed);
    while (now > seen && !peak.compare_exchange_weak(seen, now, std::memory_order_relaxed)) {}
}

void shrink(std::atomic<std::size_t>& current, std::size_t bytes) {
    current.fetch_sub(bytes, std::memory_order_relaxed);
}

class ArenaHeap {
public:
    static ArenaHeap& Get() {
        static ArenaHeap& heap = *new ArenaHeap;
        return heap;
    }

    void DrainPendingDirect() noexcept {
        drainPendingDirect();
    }

    void* Allocate(std::size_t total, std::size_t& blockBytes, bool drain = true) {
        if (drain) drainPendingDirect();
        if (total > MaximumSmallBytes &&
            total > std::numeric_limits<std::size_t>::max() - (LargeGranuleBytes - 1))
            throw std::length_error("guest heap allocation overflow");
        if (total > MaximumSmallBytes) {
            blockBytes = alignUp(total, LargeGranuleBytes);
            if (void* cached = _large.Take(blockBytes)) return cached;
            if (BypassesLargeCache(blockBytes)) {
                std::list<PendingDirect> directNode(1);
                void* raw = allocateSpan(blockBytes);
                std::lock_guard lock(_pendingDirectLock);
                _freeDirectNodes.splice(_freeDirectNodes.end(), directNode);
                return raw;
            }
            std::list<LargeCache::PendingRelease> releaseNode(1);
            void* raw = allocateSpan(blockBytes);
            _large.AddSpareReleaseNode(std::move(releaseNode));
            return raw;
        }
        auto& sizeClass = _classes[classIndex(total)];
        blockBytes = sizeClass.bytes;
        std::unique_lock lock(sizeClass.lock);
        if (sizeClass.freeList) {
            void* block = sizeClass.freeList;
            sizeClass.freeList = *static_cast<void**>(block);
            return block;
        }
        if (sizeClass.bump == nullptr || sizeClass.bytes > static_cast<std::size_t>(sizeClass.bumpEnd - sizeClass.bump)) {
            lock.unlock();
            auto* span = static_cast<std::uint8_t*>(allocateSpan(SpanBytes));
            lock.lock();
            if (sizeClass.bump == nullptr || sizeClass.bytes > static_cast<std::size_t>(sizeClass.bumpEnd - sizeClass.bump)) {
                sizeClass.bump = span;
                sizeClass.bumpEnd = span + SpanBytes;
            } else {
                void* block = span;
                for (std::uint8_t* cursor = span + sizeClass.bytes; cursor + sizeClass.bytes <= span + SpanBytes; cursor += sizeClass.bytes) {
                    *reinterpret_cast<void**>(cursor) = sizeClass.freeList;
                    sizeClass.freeList = cursor;
                }
                return block;
            }
        }
        void* block = sizeClass.bump;
        sizeClass.bump += sizeClass.bytes;
        return block;
    }

    void* AllocateDirect(std::size_t total, std::size_t& blockBytes, bool drain = true) {
        if (drain) drainPendingDirect();
        if (total > std::numeric_limits<std::size_t>::max() - (PageBytes - 1))
            throw std::length_error("guest heap allocation overflow");
        blockBytes = alignUp(total, PageBytes);
        std::list<PendingDirect> directNode(1);
        void* raw = arenaAllocate(blockBytes, PageBytes);
        commit(raw, blockBytes);
        {
            std::lock_guard lock(_pendingDirectLock);
            _freeDirectNodes.splice(_freeDirectNodes.end(), directNode);
        }
        grow(usage().system, usage().maxSystem, blockBytes);
        return raw;
    }

    void FreeDirect(void* raw, std::size_t blockBytes) noexcept {
        drainPendingDirect();
        PendingDirect item{raw, raw, blockBytes, true, false, true};
        if (tryReleaseDirect(item)) {
            discardSpareDirectNode();
        } else {
            enqueuePendingDirect(item);
        }
    }

    void DeferDirectRelease(void* raw, void* registered, std::size_t blockBytes, bool arenaBacked) noexcept {
        drainPendingDirect();
        PendingDirect item{raw, registered, blockBytes, false, false, arenaBacked};
        if (tryReleaseDirect(item)) {
            discardSpareDirectNode();
        } else {
            enqueuePendingDirect(item);
        }
    }

    std::size_t BlockBytesFor(std::size_t total, bool direct) const {
        if (direct) return alignUp(total, PageBytes);
        if (total > MaximumSmallBytes) return alignUp(total, LargeGranuleBytes);
        return _classes[classIndex(total)].bytes;
    }

    bool BypassesLargeCache(std::size_t blockBytes) const {
        return blockBytes > MaximumSmallBytes && blockBytes > LargeCache::Budget();
    }

    void Free(void* raw, std::size_t blockBytes) noexcept {
        drainPendingDirect();
        if (BypassesLargeCache(blockBytes)) {
            PendingDirect item{raw, raw, blockBytes, false, false, true};
            if (tryReleaseDirect(item)) {
                discardSpareDirectNode();
            } else {
                enqueuePendingDirect(item);
            }
            return;
        }
        if (blockBytes > MaximumSmallBytes) {
            _large.Put(raw, blockBytes);
            return;
        }
        auto& sizeClass = _classes[classIndex(blockBytes)];
        std::lock_guard lock(sizeClass.lock);
        *static_cast<void**>(raw) = sizeClass.freeList;
        sizeClass.freeList = raw;
    }

private:
    struct alignas(64) SizeClass {
        std::mutex lock;
        std::size_t bytes = 0;
        void* freeList = nullptr;
        std::uint8_t* bump = nullptr;
        std::uint8_t* bumpEnd = nullptr;
    };

    static constexpr std::size_t ClassCount = 64;

    struct PendingDirect {
        void* raw = nullptr;
        void* registered = nullptr;
        std::size_t bytes = 0;
        bool unregistered = true;
        bool resetDone = false;
        bool arenaBacked = true;
    };

    ArenaHeap() {
        std::size_t bytes = 32;
        for (std::size_t index = 0; index < ClassCount; ++index) {
            _classes[index].bytes = std::min(bytes, MaximumSmallBytes);
            bytes = bytes < 256 ? bytes + 32 : alignUp(bytes + bytes / 4, 64);
        }
        _classes[ClassCount - 1].bytes = MaximumSmallBytes;
    }

    static bool tryReleaseDirect(PendingDirect& item) noexcept {
        try {
            if (!item.unregistered) {
                GuestAllocations::Mutation mutation;
                if (!mutation.TryRemove(item.registered != nullptr ? item.registered : item.raw)) return false;
                item.unregistered = true;
            }
            if (!item.arenaBacked) {
                std::free(item.raw);
                shrink(usage().system, item.bytes);
                return true;
            }
            if (!item.resetDone) {
                GuestArena::GuestArenaReset_nid_postfix(item.raw, item.bytes);
                item.resetDone = true;
            }
            GuestArena::GuestArenaRelease_nid_postfix(item.raw, item.bytes);
            shrink(usage().system, item.bytes);
            return true;
        } catch (...) {
            return false;
        }
    }

    void discardSpareDirectNode() noexcept {
        std::list<PendingDirect> trash;
        std::lock_guard lock(_pendingDirectLock);
        if (!_freeDirectNodes.empty()) {
            trash.splice(trash.end(), _freeDirectNodes, _freeDirectNodes.begin());
        }
    }

    void enqueuePendingDirect(const PendingDirect& item) noexcept {
        std::lock_guard lock(_pendingDirectLock);
        if (!_freeDirectNodes.empty()) {
            auto it = _freeDirectNodes.begin();
            *it = item;
            _pendingDirect.splice(_pendingDirect.end(), _freeDirectNodes, it);
            _pendingDirectCount.store(_pendingDirect.size(), std::memory_order_release);
            return;
        }
        try {
            _pendingDirect.push_back(item);
            _pendingDirectCount.store(_pendingDirect.size(), std::memory_order_release);
        } catch (...) {
        }
    }

    void drainPendingDirect() noexcept {
        if (_pendingDirectCount.load(std::memory_order_acquire) == 0) return;
        std::list<PendingDirect> snapshot;
        {
            std::lock_guard lock(_pendingDirectLock);
            if (_pendingDirect.empty()) return;
            snapshot.splice(snapshot.end(), _pendingDirect);
            _pendingDirectCount.store(0, std::memory_order_release);
        }
        for (auto it = snapshot.begin(); it != snapshot.end();) {
            if (tryReleaseDirect(*it)) {
                it = snapshot.erase(it);
            } else {
                ++it;
            }
        }
        if (snapshot.empty()) return;
        std::lock_guard lock(_pendingDirectLock);
        _pendingDirect.splice(_pendingDirect.end(), snapshot);
        _pendingDirectCount.store(_pendingDirect.size(), std::memory_order_release);
    }

    std::size_t classIndex(std::size_t bytes) const {
        const auto found = std::lower_bound(_classes.begin(), _classes.end(), bytes, [](const SizeClass& sizeClass, std::size_t value) { return sizeClass.bytes < value; });
        return static_cast<std::size_t>(found - _classes.begin());
    }

    static void* arenaAllocate(std::size_t bytes, std::size_t alignment) {
        try {
            return GuestArena::GuestArenaAllocate_nid_postfix(bytes, alignment);
        } catch (const std::runtime_error&) {
            throw std::bad_alloc();
        }
    }

    static void commit(void* pointer, std::size_t bytes) {
        try {
            GuestArena::GuestArenaCommit_nid_postfix(pointer, bytes, ReadWriteProtection, bytes);
        } catch (const std::system_error& error) {
            abandon(pointer, bytes);
            if (outOfMemory(error)) throw std::bad_alloc();
            throw;
        } catch (...) {
            abandon(pointer, bytes);
            throw;
        }
    }

    static void* allocateSpan(std::size_t bytes) {
        void* raw = arenaAllocate(bytes, PageBytes);
        commit(raw, bytes);
        try {
            GuestAllocations::Mutation mutation;
            mutation.Add(raw, bytes, true, true, false);
        } catch (...) {
            abandon(raw, bytes);
            throw;
        }
        grow(usage().system, usage().maxSystem, bytes);
        return raw;
    }

    static void abandon(void* pointer, std::size_t bytes) {
        GuestArena::GuestArenaReset_nid_postfix(pointer, bytes);
        GuestArena::GuestArenaRelease_nid_postfix(pointer, bytes);
    }

    static bool outOfMemory(const std::system_error& error) {
#ifdef _WIN32
        constexpr int NotEnoughMemory = 8;
        constexpr int OutOfMemory = 14;
        constexpr int CommitmentLimit = 1455;
        return error.code().category() == std::system_category() &&
            (error.code().value() == NotEnoughMemory || error.code().value() == OutOfMemory || error.code().value() == CommitmentLimit);
#else
        return error.code() == std::errc::not_enough_memory;
#endif
    }

    class LargeCache {
    public:
        struct PendingRelease {
            void* raw = nullptr;
            std::size_t bytes = 0;
            bool unregistered = false;
            bool resetDone = false;
        };

        LargeCache() = default;

        void AddSpareReleaseNode(std::list<PendingRelease>&& node) noexcept {
            std::lock_guard lock(_lock);
            _freeReleaseNodes.splice(_freeReleaseNodes.end(), node);
        }

        void* Take(std::size_t bytes) {
            drainPendingReleases();
            std::lock_guard lock(_lock);
            const auto found = _bySize.find(bytes);
            if (found == _bySize.end() || found->second.empty()) return nullptr;
            const auto entry = found->second.back();
            found->second.pop_back();
            void* raw = entry->raw;
            _cachedBytes -= entry->bytes;
            _order.erase(entry);
            if (found->second.empty()) _bySize.erase(found);
            return raw;
        }

        void Put(void* raw, std::size_t bytes) noexcept {
            drainPendingReleases();
            bool cached = false;
            {
                std::lock_guard lock(_lock);
                try {
                    auto [it, inserted] = _bySize.try_emplace(bytes);
                    try {
                        auto& same = it->second;
                        if (same.size() == same.capacity()) {
                            same.reserve(same.capacity() ? same.capacity() * 2 : 8);
                        }
                        std::list<Entry> node;
                        node.push_back({raw, bytes, same.size(), std::chrono::steady_clock::now()});
                        _order.splice(_order.end(), node);
                        same.push_back(std::prev(_order.end()));
                        _cachedBytes += bytes;
                        cached = true;
                    } catch (...) {
                        if (inserted && it->second.empty()) _bySize.erase(it);
                    }
                } catch (...) {
                }
            }
            if (!cached) {
                PendingRelease item{raw, bytes, false, false};
                if (tryRelease(item)) {
                    discardSpareReleaseNode();
                } else {
                    enqueuePendingRelease(item);
                }
                return;
            }
            while (true) {
                std::array<std::pair<void*, std::size_t>, 16> evicted{};
                std::size_t count = 0;
                {
                    std::lock_guard lock(_lock);
                    const auto now = std::chrono::steady_clock::now();
                    const auto aged = [&] { return maxAge().count() != 0 && now - _order.front().put > maxAge(); };
                    while (!_order.empty() && (_cachedBytes > budget() || aged()) && count < evicted.size()) {
                        const auto oldest = _order.front();
                        auto bucketIt = _bySize.find(oldest.bytes);
                        if (bucketIt != _bySize.end()) {
                            auto& bucket = bucketIt->second;
                            const auto last = bucket.back();
                            bucket[oldest.slot] = last;
                            last->slot = oldest.slot;
                            bucket.pop_back();
                            if (bucket.empty()) _bySize.erase(bucketIt);
                        }
                        _order.pop_front();
                        _cachedBytes -= oldest.bytes;
                        evicted[count++] = {oldest.raw, oldest.bytes};
                    }
                }
                if (count == 0) break;
                for (std::size_t i = 0; i < count; ++i) {
                    PendingRelease item{evicted[i].first, evicted[i].second, false, false};
                    if (tryRelease(item)) {
                        discardSpareReleaseNode();
                    } else {
                        enqueuePendingRelease(item);
                    }
                }
            }
        }

        static std::size_t Budget() {
            return budget();
        }

    private:
        struct Entry {
            void* raw;
            std::size_t bytes;
            std::size_t slot;
            std::chrono::steady_clock::time_point put;
        };

        // APS5_HEAP_CACHE_MAX_AGE_MS: a freed large block kept this long without being taken again is
        // released at the next free, so the cache stops holding up to its whole budget of private
        // memory for sizes the title no longer asks for. 0 or unset keeps every block until the budget
        // evicts it.
        static std::chrono::milliseconds maxAge() {
            static const std::chrono::milliseconds value = [] {
                const char* text = std::getenv("APS5_HEAP_CACHE_MAX_AGE_MS");
                return std::chrono::milliseconds(text ? static_cast<std::int64_t>(std::strtoull(text, nullptr, 10)) : 0);
            }();
            return value;
        }

        static std::size_t budget() {
            static const std::size_t value = [] {
                const char* text = std::getenv("APS5_HEAP_CACHE_MIB");
                return (text ? static_cast<std::size_t>(std::strtoull(text, nullptr, 10)) : std::size_t{4096}) << 20;
            }();
            return value;
        }

        static bool tryRelease(PendingRelease& item) noexcept {
            try {
                if (!item.unregistered) {
                    GuestAllocations::Mutation mutation;
                    if (!mutation.TryRemove(item.raw)) return false;
                    item.unregistered = true;
                }
                if (!item.resetDone) {
                    GuestArena::GuestArenaReset_nid_postfix(item.raw, item.bytes);
                    item.resetDone = true;
                }
                GuestArena::GuestArenaRelease_nid_postfix(item.raw, item.bytes);
                shrink(usage().system, item.bytes);
                return true;
            } catch (...) {
                return false;
            }
        }

        void discardSpareReleaseNode() noexcept {
            std::list<PendingRelease> trash;
            std::lock_guard lock(_lock);
            if (!_freeReleaseNodes.empty()) {
                trash.splice(trash.end(), _freeReleaseNodes, _freeReleaseNodes.begin());
            }
        }

        void enqueuePendingRelease(const PendingRelease& item) noexcept {
            std::lock_guard lock(_lock);
            if (!_freeReleaseNodes.empty()) {
                auto it = _freeReleaseNodes.begin();
                *it = item;
                _pendingRelease.splice(_pendingRelease.end(), _freeReleaseNodes, it);
                _pendingReleaseCount.store(_pendingRelease.size(), std::memory_order_release);
                return;
            }
            try {
                _pendingRelease.push_back(item);
                _pendingReleaseCount.store(_pendingRelease.size(), std::memory_order_release);
            } catch (...) {
            }
        }

        void drainPendingReleases() noexcept {
            if (_pendingReleaseCount.load(std::memory_order_acquire) == 0) return;
            std::list<PendingRelease> snapshot;
            {
                std::lock_guard lock(_lock);
                if (_pendingRelease.empty()) return;
                snapshot.splice(snapshot.end(), _pendingRelease);
                _pendingReleaseCount.store(0, std::memory_order_release);
            }
            for (auto it = snapshot.begin(); it != snapshot.end();) {
                if (tryRelease(*it)) {
                    it = snapshot.erase(it);
                } else {
                    ++it;
                }
            }
            if (snapshot.empty()) return;
            std::lock_guard lock(_lock);
            _pendingRelease.splice(_pendingRelease.end(), snapshot);
            _pendingReleaseCount.store(_pendingRelease.size(), std::memory_order_release);
        }

        std::mutex _lock;
        std::list<Entry> _order;
        std::unordered_map<std::size_t, std::vector<std::list<Entry>::iterator>> _bySize;
        std::size_t _cachedBytes = 0;
        std::list<PendingRelease> _pendingRelease;
        std::list<PendingRelease> _freeReleaseNodes;
        std::atomic<std::size_t> _pendingReleaseCount{0};
    };

    std::array<SizeClass, ClassCount> _classes;
    LargeCache _large;
    std::mutex _pendingDirectLock;
    std::list<PendingDirect> _pendingDirect;
    std::list<PendingDirect> _freeDirectNodes;
    std::atomic<std::size_t> _pendingDirectCount{0};
};

void* rawAllocate(std::size_t total, std::size_t& blockBytes, bool direct, bool arenaBacked, bool drain = true) {
    if (arenaBacked) {
        return direct ? ArenaHeap::Get().AllocateDirect(total, blockBytes, drain) : ArenaHeap::Get().Allocate(total, blockBytes, drain);
    }
    if (drain) ArenaHeap::Get().DrainPendingDirect();
    blockBytes = total;
    void* raw = std::malloc(total);
    if (raw == nullptr) throw std::bad_alloc();
    grow(usage().system, usage().maxSystem, total);
    return raw;
}

void rawFree(void* raw, std::size_t blockBytes, bool direct, bool arenaBacked) noexcept {
    if (arenaBacked) {
        if (direct) ArenaHeap::Get().FreeDirect(raw, blockBytes);
        else ArenaHeap::Get().Free(raw, blockBytes);
    } else {
        ArenaHeap::Get().DrainPendingDirect();
        std::free(raw);
        shrink(usage().system, blockBytes);
    }
}

struct Block {
    void* raw;
    std::size_t blockBytes;
    std::size_t requestedBytes;
    bool gpu;
    bool directRegistered;
    bool arenaBacked;
};

class BlockTable {
public:
    static constexpr std::size_t ShardCount = 64;

    struct alignas(64) Shard {
        std::mutex lock;
        std::unordered_map<const void*, Block> entries;
    };

    static BlockTable& Get() {
        static auto* value = new BlockTable;
        return *value;
    }

    Shard& ShardFor(const void* pointer) {
        return _shards[shardIndex(pointer)];
    }

private:
    static std::size_t shardIndex(const void* pointer) noexcept {
        auto value = reinterpret_cast<std::uintptr_t>(pointer);
        value >>= 5;
        value ^= value >> 16;
        value *= 0x45d9f3bu;
        value ^= value >> 16;
        return static_cast<std::size_t>(value) & (ShardCount - 1);
    }

    std::array<Shard, ShardCount> _shards;
};

Block validatedBlockLocked(const BlockTable::Shard& shard, const void* pointer) {
    const auto found = shard.entries.find(pointer);
    if (found == shard.entries.end()) throw std::runtime_error("guest heap allocation metadata is missing");
    const auto block = found->second;
    if (reinterpret_cast<void* const*>(pointer)[-2] != block.raw || reinterpret_cast<const std::size_t*>(pointer)[-1] != block.blockBytes)
        throw std::runtime_error("guest heap block header differs from allocation metadata");
    const auto offset = reinterpret_cast<std::uintptr_t>(pointer) - reinterpret_cast<std::uintptr_t>(block.raw);
    if (offset > block.blockBytes || block.requestedBytes > block.blockBytes - offset)
        throw std::runtime_error("guest heap allocation exceeds its block");
    return block;
}

void* allocate(GuestAllocations::Mutation* activeMutation, std::size_t alignment, std::size_t bytes, bool gpu) {
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) throw std::invalid_argument("invalid guest heap alignment");
    alignment = std::max(alignment, MinimumAlignment);
    const std::size_t padding = alignment > RawAlignment ? alignment : 0;
    if (bytes > std::numeric_limits<std::size_t>::max() - HeaderBytes - padding) throw std::length_error("guest heap allocation overflow");
    const bool arenaBacked = GuestArena::GuestArenaAvailable_nid_postfix();
    const bool directRegistered = gpu || !arenaBacked;
    std::size_t blockBytes = 0;
    void* raw = rawAllocate(bytes + HeaderBytes + padding, blockBytes, directRegistered, arenaBacked, activeMutation == nullptr);
    const auto address = alignUp(reinterpret_cast<std::uintptr_t>(raw) + HeaderBytes, alignment);
    auto* pointer = reinterpret_cast<void*>(address);
    reinterpret_cast<void**>(pointer)[-2] = raw;
    reinterpret_cast<std::size_t*>(pointer)[-1] = blockBytes;
    auto& shard = BlockTable::Get().ShardFor(pointer);
    try {
        {
            std::lock_guard lock(shard.lock);
            shard.entries.emplace(pointer, Block{raw, blockBytes, bytes, gpu, directRegistered, arenaBacked});
        }
        if (directRegistered) {
            try {
                if (activeMutation != nullptr) {
                    activeMutation->Add(pointer, bytes, true, true, gpu);
                } else {
                    GuestAllocations::Mutation mutation;
                    mutation.Add(pointer, bytes, true, true, gpu);
                }
            } catch (...) {
                std::lock_guard lock(shard.lock);
                shard.entries.erase(pointer);
                throw;
            }
        }
    } catch (...) {
        rawFree(raw, blockBytes, directRegistered, arenaBacked);
        throw;
    }
    grow(usage().inUse, usage().maxInUse, blockBytes);
    return pointer;
}

std::size_t ownedBytes(const void* pointer, const Block& block) {
    return reinterpret_cast<std::uintptr_t>(block.raw) + block.blockBytes - reinterpret_cast<std::uintptr_t>(pointer);
}

bool keepsBlockSize(const Block& block, const void* pointer, std::size_t alignment, std::size_t bytes) {
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) return false;
    alignment = std::max(alignment, MinimumAlignment);
    const std::size_t padding = alignment > RawAlignment ? alignment : 0;
    if (bytes > std::numeric_limits<std::size_t>::max() - HeaderBytes - padding - LargeGranuleBytes) return false;
    const auto total = bytes + HeaderBytes + padding;
    const auto freshBlockBytes = block.arenaBacked ? ArenaHeap::Get().BlockBytesFor(total, block.directRegistered) : total;
    return freshBlockBytes == block.blockBytes && bytes <= ownedBytes(pointer, block);
}

void* resizeDirectInPlace(GuestAllocations::Mutation& mutation, void* pointer, std::size_t bytes, bool gpu) {
    prepareResizeObserver(pointer);
    mutation.Resize(pointer, bytes, true, true, gpu);
    {
        auto& shard = BlockTable::Get().ShardFor(pointer);
        std::lock_guard lock(shard.lock);
        shard.entries.at(pointer).requestedBytes = bytes;
    }
    notifyResizeObserver(pointer, bytes, bytes);
    return pointer;
}

Block eraseDirectBlock(GuestAllocations::Mutation& mutation, void* pointer) {
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    {
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
    }
    mutation.Remove(pointer);
    {
        std::lock_guard lock(shard.lock);
        shard.entries.erase(pointer);
    }
    shrink(usage().inUse, block.blockBytes);
    return block;
}

void rollbackCpuAllocation(void* result) noexcept {
    auto& resultShard = BlockTable::Get().ShardFor(result);
    Block rollbackBlock{};
    bool foundBlock = false;
    {
        std::lock_guard lock(resultShard.lock);
        const auto found = resultShard.entries.find(result);
        if (found != resultShard.entries.end()) {
            rollbackBlock = found->second;
            resultShard.entries.erase(found);
            foundBlock = true;
        }
    }
    if (!foundBlock) return;
    shrink(usage().inUse, rollbackBlock.blockBytes);
    const bool resultBypasses = !rollbackBlock.directRegistered && rollbackBlock.arenaBacked &&
        ArenaHeap::Get().BypassesLargeCache(rollbackBlock.blockBytes);
    if (resultBypasses) {
        ArenaHeap::Get().DeferDirectRelease(rollbackBlock.raw, rollbackBlock.raw, rollbackBlock.blockBytes, rollbackBlock.arenaBacked);
        return;
    }
    rawFree(rollbackBlock.raw, rollbackBlock.blockBytes, rollbackBlock.directRegistered, rollbackBlock.arenaBacked);
}

void* reallocateMovedCpuBlock(void* pointer, Block block, std::size_t alignment, std::size_t bytes) {
    auto& shard = BlockTable::Get().ShardFor(pointer);
    const bool bypassLargeCache = block.arenaBacked && ArenaHeap::Get().BypassesLargeCache(block.blockBytes);
    void* result = allocate(nullptr, alignment, bytes, false);
    if (bypassLargeCache) {
        try {
            GuestAllocations::Mutation mutation;
            mutation.RequireUnpinned(block.raw, block.blockBytes);
            {
                std::lock_guard lock(shard.lock);
                block = validatedBlockLocked(shard, pointer);
            }
            std::memcpy(result, pointer, std::min(bytes, block.requestedBytes));
            mutation.Remove(block.raw);
            {
                std::lock_guard lock(shard.lock);
                shard.entries.erase(pointer);
            }
        } catch (...) {
            rollbackCpuAllocation(result);
            throw;
        }
        shrink(usage().inUse, block.blockBytes);
        notifyFreeObserver(pointer);
        ArenaHeap::Get().FreeDirect(block.raw, block.blockBytes);
        return result;
    }
    std::memcpy(result, pointer, std::min(bytes, block.requestedBytes));
    {
        std::lock_guard lock(shard.lock);
        shard.entries.erase(pointer);
    }
    shrink(usage().inUse, block.blockBytes);
    notifyFreeObserver(pointer);
    rawFree(block.raw, block.blockBytes, false, block.arenaBacked);
    return result;
}

}

void* GuestHeapAllocate_nid_postfix(std::size_t bytes) {
    return allocate(nullptr, MinimumAlignment, bytes, false);
}

void GuestHeapFree_nid_postfix(void* pointer) {
    if (pointer == nullptr) return;
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    bool bypassLargeCache = false;
    {
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        bypassLargeCache = !block.directRegistered && block.arenaBacked && ArenaHeap::Get().BypassesLargeCache(block.blockBytes);
        if (!block.directRegistered && !bypassLargeCache) shard.entries.erase(pointer);
    }
    if (bypassLargeCache) {
        {
            GuestAllocations::Mutation mutation;
            mutation.RequireUnpinned(block.raw, block.blockBytes);
            {
                std::lock_guard lock(shard.lock);
                block = validatedBlockLocked(shard, pointer);
            }
            mutation.Remove(block.raw);
            {
                std::lock_guard lock(shard.lock);
                shard.entries.erase(pointer);
            }
        }
        shrink(usage().inUse, block.blockBytes);
        notifyFreeObserver(pointer);
        ArenaHeap::Get().FreeDirect(block.raw, block.blockBytes);
        return;
    }
    if (!block.directRegistered) {
        shrink(usage().inUse, block.blockBytes);
        notifyFreeObserver(pointer);
        rawFree(block.raw, block.blockBytes, false, block.arenaBacked);
        return;
    }
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(pointer);
        mutation.RequireUnpinned(pointer, range.bytes);
        block = eraseDirectBlock(mutation, pointer);
    }
    notifyFreeObserver(pointer);
    rawFree(block.raw, block.blockBytes, true, block.arenaBacked);
}

bool GuestHeapDeferFree_nid_no_patch(void* pointer) noexcept {
    if (pointer == nullptr) return true;
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    bool bypassLargeCache = false;
    {
        std::lock_guard lock(shard.lock);
        try {
            block = validatedBlockLocked(shard, pointer);
        } catch (...) {
            return false;
        }
        bypassLargeCache = !block.directRegistered && block.arenaBacked && ArenaHeap::Get().BypassesLargeCache(block.blockBytes);
        shard.entries.erase(pointer);
    }
    shrink(usage().inUse, block.blockBytes);
    notifyFreeObserver(pointer);
    if (block.directRegistered || bypassLargeCache) {
        ArenaHeap::Get().DeferDirectRelease(
            block.raw,
            block.directRegistered ? pointer : block.raw,
            block.blockBytes,
            block.arenaBacked);
    } else {
        rawFree(block.raw, block.blockBytes, false, block.arenaBacked);
    }
    return true;
}

void GuestHeapFillAndFree_nid_no_patch(void* pointer, int fill) {
    if (pointer == nullptr) return;
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    bool bypassLargeCache = false;
    {
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        bypassLargeCache = !block.directRegistered && block.arenaBacked && ArenaHeap::Get().BypassesLargeCache(block.blockBytes);
        if (!block.directRegistered && !bypassLargeCache) shard.entries.erase(pointer);
    }
    if (bypassLargeCache) {
        {
            GuestAllocations::Mutation mutation;
            mutation.RequireUnpinned(block.raw, block.blockBytes);
            {
                std::lock_guard lock(shard.lock);
                block = validatedBlockLocked(shard, pointer);
            }
            std::memset(pointer, fill, block.requestedBytes);
            mutation.Remove(block.raw);
            {
                std::lock_guard lock(shard.lock);
                shard.entries.erase(pointer);
            }
        }
        shrink(usage().inUse, block.blockBytes);
        notifyFreeObserver(pointer);
        ArenaHeap::Get().FreeDirect(block.raw, block.blockBytes);
        return;
    }
    if (!block.directRegistered) {
        std::memset(pointer, fill, block.requestedBytes);
        shrink(usage().inUse, block.blockBytes);
        notifyFreeObserver(pointer);
        rawFree(block.raw, block.blockBytes, false, block.arenaBacked);
        return;
    }
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(pointer);
        mutation.RequireUnpinned(pointer, range.bytes);
        std::memset(pointer, fill, range.bytes);
        block = eraseDirectBlock(mutation, pointer);
    }
    notifyFreeObserver(pointer);
    rawFree(block.raw, block.blockBytes, true, block.arenaBacked);
}

void* GuestHeapReallocate_nid_postfix(void* pointer, std::size_t bytes) {
    if (pointer == nullptr) return GuestHeapAllocate_nid_postfix(bytes);
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    bool resizedInPlace = false;
    bool tryInPlace = false;
    {
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        if (!block.directRegistered) {
            if (bytes == 0 || keepsBlockSize(block, pointer, MinimumAlignment, bytes)) {
                tryInPlace = true;
            }
        }
    }
    if (tryInPlace) {
        prepareResizeObserver(pointer);
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        if (!block.directRegistered && (bytes == 0 || keepsBlockSize(block, pointer, MinimumAlignment, bytes))) {
            shard.entries.at(pointer).requestedBytes = bytes;
            resizedInPlace = true;
        }
    }
    if (resizedInPlace) {
        notifyResizeObserver(pointer, bytes, bytes);
        return pointer;
    }
    if (!block.directRegistered) {
        return reallocateMovedCpuBlock(pointer, block, MinimumAlignment, bytes);
    }
    if (block.arenaBacked) ArenaHeap::Get().DrainPendingDirect();
    void* result = nullptr;
    Block oldBlock{};
    Block rollbackBlock{};
    bool rollbackNeeded = false;
    try {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(pointer);
        mutation.RequireUnpinned(pointer, range.bytes);
        {
            std::lock_guard lock(shard.lock);
            block = validatedBlockLocked(shard, pointer);
        }
        if (bytes == 0 || keepsBlockSize(block, pointer, MinimumAlignment, bytes))
            return resizeDirectInPlace(mutation, pointer, bytes, range.gpu);
        result = allocate(&mutation, MinimumAlignment, bytes, range.gpu);
        std::memcpy(result, pointer, std::min(bytes, range.bytes));
        try {
            oldBlock = eraseDirectBlock(mutation, pointer);
        } catch (...) {
            auto& resultShard = BlockTable::Get().ShardFor(result);
            {
                std::lock_guard lock(resultShard.lock);
                const auto found = resultShard.entries.find(result);
                if (found != resultShard.entries.end()) {
                    rollbackBlock = found->second;
                    resultShard.entries.erase(found);
                    rollbackNeeded = true;
                }
            }
            if (rollbackNeeded) {
                if (rollbackBlock.directRegistered) {
                    mutation.RollbackRemove(result);
                }
                shrink(usage().inUse, rollbackBlock.blockBytes);
            }
            throw;
        }
    } catch (...) {
        if (rollbackNeeded) {
            rawFree(rollbackBlock.raw, rollbackBlock.blockBytes, rollbackBlock.directRegistered, rollbackBlock.arenaBacked);
        }
        throw;
    }
    notifyFreeObserver(pointer);
    rawFree(oldBlock.raw, oldBlock.blockBytes, true, oldBlock.arenaBacked);
    return result;
}

void* GuestHeapRealign_nid_postfix(void* pointer, std::size_t bytes, std::size_t alignment) {
    if (pointer == nullptr) return GuestHeapAlign_nid_postfix(alignment, bytes);
    auto& shard = BlockTable::Get().ShardFor(pointer);
    Block block{};
    bool resizedInPlace = false;
    bool tryInPlace = false;
    std::size_t resizedBytes = 0;
    {
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        if (!block.directRegistered) {
            if (bytes == 0) {
                if (alignment == 0 || (alignment & (alignment - 1)) != 0) throw std::invalid_argument("invalid guest heap alignment");
                if (reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0) {
                    tryInPlace = true;
                    resizedBytes = 0;
                }
            } else if (alignment != 0 && (alignment & (alignment - 1)) == 0 && reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0 && keepsBlockSize(block, pointer, alignment, bytes)) {
                tryInPlace = true;
                resizedBytes = bytes;
            }
        }
    }
    if (tryInPlace) {
        prepareResizeObserver(pointer);
        std::lock_guard lock(shard.lock);
        block = validatedBlockLocked(shard, pointer);
        if (!block.directRegistered &&
            ((bytes == 0 && reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0) ||
             (bytes != 0 && reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0 && keepsBlockSize(block, pointer, alignment, bytes)))) {
            shard.entries.at(pointer).requestedBytes = resizedBytes;
            resizedInPlace = true;
        }
    }
    if (resizedInPlace) {
        notifyResizeObserver(pointer, resizedBytes, resizedBytes);
        return pointer;
    }
    if (!block.directRegistered) {
        if (bytes == 0) return allocate(nullptr, alignment, 0, false);
        return reallocateMovedCpuBlock(pointer, block, alignment, bytes);
    }
    if (block.arenaBacked) ArenaHeap::Get().DrainPendingDirect();
    void* result = nullptr;
    Block oldBlock{};
    Block rollbackBlock{};
    bool rollbackNeeded = false;
    try {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(pointer);
        mutation.RequireUnpinned(pointer, range.bytes);
        {
            std::lock_guard lock(shard.lock);
            block = validatedBlockLocked(shard, pointer);
        }
        if (bytes == 0) {
            if (alignment == 0 || (alignment & (alignment - 1)) != 0) throw std::invalid_argument("invalid guest heap alignment");
            if (reinterpret_cast<std::uintptr_t>(pointer) % alignment != 0) return allocate(&mutation, alignment, 0, range.gpu);
            return resizeDirectInPlace(mutation, pointer, 0, range.gpu);
        }
        if (alignment != 0 && (alignment & (alignment - 1)) == 0 && reinterpret_cast<std::uintptr_t>(pointer) % alignment == 0 && keepsBlockSize(block, pointer, alignment, bytes))
            return resizeDirectInPlace(mutation, pointer, bytes, range.gpu);
        result = allocate(&mutation, alignment, bytes, range.gpu);
        std::memcpy(result, pointer, std::min(bytes, range.bytes));
        try {
            oldBlock = eraseDirectBlock(mutation, pointer);
        } catch (...) {
            auto& resultShard = BlockTable::Get().ShardFor(result);
            {
                std::lock_guard lock(resultShard.lock);
                const auto found = resultShard.entries.find(result);
                if (found != resultShard.entries.end()) {
                    rollbackBlock = found->second;
                    resultShard.entries.erase(found);
                    rollbackNeeded = true;
                }
            }
            if (rollbackNeeded) {
                if (rollbackBlock.directRegistered) {
                    mutation.RollbackRemove(result);
                }
                shrink(usage().inUse, rollbackBlock.blockBytes);
            }
            throw;
        }
    } catch (...) {
        if (rollbackNeeded) {
            rawFree(rollbackBlock.raw, rollbackBlock.blockBytes, rollbackBlock.directRegistered, rollbackBlock.arenaBacked);
        }
        throw;
    }
    notifyFreeObserver(pointer);
    rawFree(oldBlock.raw, oldBlock.blockBytes, true, oldBlock.arenaBacked);
    return result;
}

std::size_t GuestHeapUsableSize_nid_postfix(const void* pointer) {
    if (pointer == nullptr) return 0;
    auto& shard = BlockTable::Get().ShardFor(pointer);
    std::lock_guard lock(shard.lock);
    const auto found = shard.entries.find(pointer);
    if (found == shard.entries.end()) throw std::runtime_error("guest heap allocation metadata is missing");
    return found->second.requestedBytes;
}

void* GuestHeapAlign_nid_postfix(std::size_t alignment, std::size_t bytes) {
    return allocate(nullptr, alignment, bytes, false);
}

void* GuestHeapAlignForGpu_nid_postfix(std::size_t alignment, std::size_t bytes) {
    return allocate(nullptr, alignment, bytes, true);
}

int GuestHeapStatsFast_nid_postfix(void* stats) {
    auto* managed = static_cast<MallocManagedSize*>(stats);
    if (managed == nullptr) throw std::invalid_argument("malloc_stats and malloc_stats_fast with a null block are not measured on the console");
    if (managed->size != sizeof(MallocManagedSize) || managed->version != 1) return 1;
    auto& value = usage();
    managed->maxSystemSize = value.maxSystem.load(std::memory_order_relaxed);
    managed->currentSystemSize = value.system.load(std::memory_order_relaxed);
    managed->maxInuseSize = value.maxInUse.load(std::memory_order_relaxed);
    managed->currentInuseSize = value.inUse.load(std::memory_order_relaxed);
    return 0;
}

void GuestHeapSetFreeObserver_nid_no_patch(void (*observer)(const void*)) noexcept {
    freeObserver().store(observer, std::memory_order_release);
}

void GuestHeapSetResizeObserver_nid_no_patch(void (*observer)(const void*, std::size_t, std::size_t)) noexcept {
    resizeObserver().store(observer, std::memory_order_release);
}

void GuestHeapSetResizePrepareObserver_nid_no_patch(void (*observer)(const void*)) noexcept {
    resizePrepareObserver().store(observer, std::memory_order_release);
}

}
