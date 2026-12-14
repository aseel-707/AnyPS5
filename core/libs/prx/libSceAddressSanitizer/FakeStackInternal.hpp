#pragma once

#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/HostThreadLocal.hpp"

extern "C" int GuestThreadStackSlotState_nid_no_patch(const void* pointer, std::size_t bytes);

namespace AsanFakeStack {

constexpr std::size_t NumSizeClasses = 11;
constexpr std::size_t SweepBudget = 8;

constexpr std::size_t FrameSizeForClass(std::size_t classId) noexcept {
    return std::size_t{64} << classId;
}

struct ErrnoGuard {
    int savedErrno;
    ErrnoGuard() noexcept : savedErrno(errno) {}
    ~ErrnoGuard() noexcept { errno = savedErrno; }
    ErrnoGuard(const ErrnoGuard&) = delete;
    ErrnoGuard& operator=(const ErrnoGuard&) = delete;
};

struct FakeFrame {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    std::size_t classId = 0;
    void* rawAllocation = nullptr;
    std::unique_ptr<std::uint8_t> releaseFlag;
};

struct FakeStack {
    void* handle = nullptr;
    std::mutex mutex;
    std::map<std::uintptr_t, FakeFrame> frames;
    std::uintptr_t sweepCursor = 0;
};

struct FakeStackRegistry {
    std::mutex mutex;
    std::unordered_map<void*, std::shared_ptr<FakeStack>> stacks;

    static FakeStackRegistry& Instance() {
        static auto* instance = new FakeStackRegistry();
        return *instance;
    }

    std::shared_ptr<FakeStack> Find(void* handle) {
        if (handle == nullptr) return nullptr;
        std::lock_guard lock(mutex);
        const auto it = stacks.find(handle);
        if (it == stacks.end()) return nullptr;
        return it->second;
    }

    void Register(const std::shared_ptr<FakeStack>& stack) {
        std::lock_guard lock(mutex);
        stacks.emplace(stack->handle, stack);
    }

    void Unregister(void* handle) {
        if (handle == nullptr) return;
        std::lock_guard lock(mutex);
        stacks.erase(handle);
    }
};

inline bool IsGuestOwned(const void* pointer, std::size_t bytes) noexcept {
    if (pointer == nullptr || bytes == 0) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    if (bytes > std::numeric_limits<std::uintptr_t>::max() - address) return false;
    if (!GuestArena::GuestArenaContains_nid_postfix(pointer, bytes)) return false;
#ifdef _WIN32
    return !GuestArena::GuestArenaHostRegionOverlaps_nid_postfix(address, bytes);
#else
    return !GuestArena::GuestArenaOverlapsHostRegion_nid_no_patch(address, bytes);
#endif
}

inline bool IsGuestOutputSlot(const void* pointer, std::size_t bytes) noexcept {
    if (pointer == nullptr || bytes == 0) return false;
    try {
        const int stackState = GuestThreadStackSlotState_nid_no_patch(pointer, bytes);
        if (stackState == 1) return true;
        if (stackState == 2) return false;
    } catch (...) {
        return false;
    }
    return IsGuestOwned(pointer, bytes);
}

inline void* SafeAllocateGuest(std::size_t bytes) noexcept {
    try {
        return GuestHeap::GuestHeapAllocate_nid_postfix(bytes);
    } catch (...) {
        return nullptr;
    }
}

inline void* SafeAlignGuest(std::size_t alignment, std::size_t bytes) noexcept {
    try {
        return GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
    } catch (...) {
        return nullptr;
    }
}

inline void SafeFreeGuest(void* ptr) noexcept {
    if (ptr == nullptr) return;
    try {
        GuestHeap::GuestHeapFree_nid_postfix(ptr);
    } catch (...) {
    }
}

inline bool IsFrameReleased(const FakeFrame& frame) noexcept {
    if (!frame.releaseFlag) return true;
    return std::atomic_ref<std::uint8_t>(*frame.releaseFlag).load(std::memory_order_acquire) == 0;
}

inline void ReleaseFakeStack(const std::shared_ptr<FakeStack>& stack) {
    if (!stack) return;
    void* handle = nullptr;
    std::map<std::uintptr_t, FakeFrame> toFree;
    {
        std::lock_guard lock(stack->mutex);
        handle = stack->handle;
        stack->handle = nullptr;
        stack->sweepCursor = 0;
        toFree.swap(stack->frames);
    }
    FakeStackRegistry::Instance().Unregister(handle);
    for (const auto& entry : toFree) {
        SafeFreeGuest(entry.second.rawAllocation);
    }
    SafeFreeGuest(handle);
}

struct ThreadFakeStackSlot {
    std::shared_ptr<FakeStack> stack;

    ~ThreadFakeStackSlot() {
        if (!stack) return;
        try {
            ReleaseFakeStack(stack);
        } catch (...) {
        }
        stack.reset();
    }
};

struct ThreadFakeStackSlotTag {};

inline ThreadFakeStackSlot& CurrentSlot() {
    return HostThreadLocal<ThreadFakeStackSlot, ThreadFakeStackSlotTag>();
}

inline std::shared_ptr<FakeStack> EnsureCurrentFakeStack() {
    auto& slot = CurrentSlot();
    if (slot.stack) return slot.stack;
    void* handle = SafeAllocateGuest(sizeof(std::uintptr_t));
    if (handle == nullptr) return nullptr;
    try {
        auto created = std::make_shared<FakeStack>();
        created->handle = handle;
        FakeStackRegistry::Instance().Register(created);
        slot.stack = created;
        return created;
    } catch (...) {
        SafeFreeGuest(handle);
        return nullptr;
    }
}

inline bool TryRemoveFrame(const std::shared_ptr<FakeStack>& stack, std::size_t classId, std::uintptr_t ptr, void*& rawOut, std::unique_ptr<std::uint8_t>& flagOut) {
    if (!stack) return false;
    std::lock_guard lock(stack->mutex);
    const auto it = stack->frames.find(ptr);
    if (it == stack->frames.end() || it->second.classId != classId) return false;
    rawOut = it->second.rawAllocation;
    flagOut = std::move(it->second.releaseFlag);
    stack->frames.erase(it);
    return true;
}

inline std::uintptr_t AllocateFrame(std::size_t classId, std::size_t size) {
    const ErrnoGuard errnoGuard;
    if (classId >= NumSizeClasses) return 0;
    const std::size_t frameSize = FrameSizeForClass(classId);
    if (size > frameSize) return 0;

    auto stack = EnsureCurrentFakeStack();
    if (!stack) return 0;

    FakeFrame reusedFrame{};
    std::array<FakeFrame, SweepBudget> reclaimed{};
    std::size_t reclaimedCount = 0;
    {
        std::lock_guard lock(stack->mutex);
        if (stack->handle == nullptr) return 0;
        const std::size_t frameCount = stack->frames.size();
        const std::size_t steps = frameCount < SweepBudget ? frameCount : SweepBudget;
        if (steps > 0) {
            auto it = stack->frames.lower_bound(stack->sweepCursor);
            if (it == stack->frames.end()) it = stack->frames.begin();
            for (std::size_t step = 0; step < steps && !stack->frames.empty(); ++step) {
                if (IsFrameReleased(it->second)) {
                    if (reusedFrame.begin == 0 && it->second.classId == classId && it->second.releaseFlag) {
                        reusedFrame = std::move(it->second);
                        it = stack->frames.erase(it);
                    } else {
                        reclaimed[reclaimedCount++] = std::move(it->second);
                        it = stack->frames.erase(it);
                    }
                } else {
                    ++it;
                }
                if (it == stack->frames.end() && !stack->frames.empty()) {
                    it = stack->frames.begin();
                }
            }
            stack->sweepCursor = (it != stack->frames.end()) ? it->first : 0;
        }
    }

    for (std::size_t i = 0; i < reclaimedCount; ++i) {
        SafeFreeGuest(reclaimed[i].rawAllocation);
    }

    if (reusedFrame.begin != 0) {
        std::atomic_ref<std::uint8_t>(*reusedFrame.releaseFlag).store(1, std::memory_order_release);
        const auto flagAddr = reinterpret_cast<std::uintptr_t>(reusedFrame.releaseFlag.get());
        void* const flagSlot = reinterpret_cast<void*>(reusedFrame.end - sizeof(std::uintptr_t));
        bool copied = false;
        if (IsGuestOwned(flagSlot, sizeof(flagAddr))) {
            try {
                copied = GuestCopyOut_nid_no_patch(flagSlot, &flagAddr, sizeof(flagAddr));
            } catch (...) {
                copied = false;
            }
        }
        if (copied) {
            try {
                std::lock_guard lock(stack->mutex);
                if (stack->handle != nullptr && CurrentSlot().stack.get() == stack.get()) {
                    const std::uintptr_t reusedBegin = reusedFrame.begin;
                    stack->frames.insert_or_assign(reusedBegin, std::move(reusedFrame));
                    return reusedBegin;
                }
            } catch (...) {
            }
        }
        SafeFreeGuest(reusedFrame.rawAllocation);
        return 0;
    }

    void* raw = SafeAlignGuest(frameSize, frameSize);
    if (raw == nullptr) return 0;

    const auto begin = reinterpret_cast<std::uintptr_t>(raw);
    const auto end = begin + frameSize;
    try {
        auto releaseFlag = std::make_unique<std::uint8_t>(1);
        const auto flagAddr = reinterpret_cast<std::uintptr_t>(releaseFlag.get());
        void* const flagSlot = reinterpret_cast<void*>(end - sizeof(std::uintptr_t));
        if (!IsGuestOwned(flagSlot, sizeof(flagAddr)) || !GuestCopyOut_nid_no_patch(flagSlot, &flagAddr, sizeof(flagAddr))) {
            SafeFreeGuest(raw);
            return 0;
        }
        std::lock_guard lock(stack->mutex);
        if (stack->handle == nullptr || CurrentSlot().stack.get() != stack.get()) {
            SafeFreeGuest(raw);
            return 0;
        }
        stack->frames.insert_or_assign(begin, FakeFrame{begin, end, classId, raw, std::move(releaseFlag)});
    } catch (...) {
        SafeFreeGuest(raw);
        return 0;
    }
    return begin;
}

inline void FreeFrame(std::size_t classId, std::uintptr_t ptr, std::size_t) {
    const ErrnoGuard errnoGuard;
    if (ptr == 0 || classId >= NumSizeClasses) return;

    void* rawToFree = nullptr;
    std::unique_ptr<std::uint8_t> flagToFree;
    if (TryRemoveFrame(CurrentSlot().stack, classId, ptr, rawToFree, flagToFree)) {
        SafeFreeGuest(rawToFree);
    }
}

inline void* GetCurrentFakeStack() {
    const ErrnoGuard errnoGuard;
    const auto& stack = CurrentSlot().stack;
    if (!stack) return nullptr;
    std::lock_guard lock(stack->mutex);
    return stack->handle;
}

inline void* AddrIsInFakeStack(void* fakeStack, void* addr, void** beg, void** end, const char* funcName) {
    const ErrnoGuard errnoGuard;
    if (fakeStack == nullptr || addr == nullptr) return nullptr;

    const auto stack = FakeStackRegistry::Instance().Find(fakeStack);
    if (!stack) return nullptr;

    const auto target = reinterpret_cast<std::uintptr_t>(addr);
    bool found = false;
    std::uintptr_t frameBegin = 0;
    std::uintptr_t frameEnd = 0;
    {
        std::lock_guard lock(stack->mutex);
        if (!stack->frames.empty()) {
            auto it = stack->frames.upper_bound(target);
            if (it != stack->frames.begin()) {
                --it;
                if (target >= it->second.begin && target < it->second.end && !IsFrameReleased(it->second)) {
                    found = true;
                    frameBegin = it->second.begin;
                    frameEnd = it->second.end;
                }
            }
        }
    }

    if (!found) return nullptr;

    void* begValue = reinterpret_cast<void*>(frameBegin);
    void* endValue = reinterpret_cast<void*>(frameEnd);

    if (beg != nullptr) {
        if (!IsGuestOutputSlot(beg, sizeof(begValue))) {
            GuestFault_nid_no_patch(funcName);
        }
        const GuestArena::HostWrite guard(beg, sizeof(begValue));
        if (!guard.Open() || !GuestWritable_nid_no_patch(beg, sizeof(begValue))) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (end != nullptr) {
        if (!IsGuestOutputSlot(end, sizeof(endValue))) {
            GuestFault_nid_no_patch(funcName);
        }
        const GuestArena::HostWrite guard(end, sizeof(endValue));
        if (!guard.Open() || !GuestWritable_nid_no_patch(end, sizeof(endValue))) {
            GuestFault_nid_no_patch(funcName);
        }
    }
    if (beg != nullptr && !GuestCopyOut_nid_no_patch(beg, &begValue, sizeof(begValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    if (end != nullptr && !GuestCopyOut_nid_no_patch(end, &endValue, sizeof(endValue))) {
        GuestFault_nid_no_patch(funcName);
    }
    return begValue;
}

inline void DestroyCurrentFakeStack() {
    const ErrnoGuard errnoGuard;
    auto& slot = CurrentSlot();
    auto stack = std::move(slot.stack);
    ReleaseFakeStack(stack);
}

}
