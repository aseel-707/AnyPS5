#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_HEAPOWNERS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_HEAPOWNERS_HPP

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace AgcDriver {

enum class HeapOwner : std::uint8_t { DispatchCache, DrawCache, StorageImageCopies, DepthPlaneCopies, StencilPlaneCopies, Count };

std::atomic<std::uint64_t>& HeapOwnerBytes(HeapOwner owner);

template<typename T, HeapOwner Owner>
struct HeapOwnerAllocator {
    using value_type = T;
    using is_always_equal = std::true_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    template<typename U>
    struct rebind {
        using other = HeapOwnerAllocator<U, Owner>;
    };

    HeapOwnerAllocator() = default;
    template<typename U>
    HeapOwnerAllocator(const HeapOwnerAllocator<U, Owner>&) noexcept {}

    T* allocate(std::size_t count) {
        auto* memory = std::allocator<T>{}.allocate(count);
        HeapOwnerBytes(Owner).fetch_add(count * sizeof(T), std::memory_order_relaxed);
        return memory;
    }
    void deallocate(T* memory, std::size_t count) noexcept {
        std::allocator<T>{}.deallocate(memory, count);
        HeapOwnerBytes(Owner).fetch_sub(count * sizeof(T), std::memory_order_relaxed);
    }
    template<typename U>
    bool operator==(const HeapOwnerAllocator<U, Owner>&) const noexcept { return true; }
};

template<HeapOwner Owner>
using OwnedBytes = std::vector<std::byte, HeapOwnerAllocator<std::byte, Owner>>;

struct HostAllocatorHeldBytes {
    std::uint64_t small = 0;
    std::uint64_t medium = 0;
    std::uint64_t large = 0;
};

struct HostAllocationSite {
    static constexpr std::size_t MaxFrames = 12;
    std::array<std::uint32_t, MaxFrames> frames{};
    std::uint64_t blocks = 0;
    std::uint64_t bytes = 0;
};

#ifdef _WIN32
std::optional<HostAllocatorHeldBytes> HostAllocatorHeld() noexcept;
std::size_t HostAllocatorLargeSites(std::span<HostAllocationSite> largest) noexcept;
#endif
std::string FormatHostAllocationSites(std::span<const HostAllocationSite> sites);

struct HeapOwnerReport {
    std::uint64_t dispatchCache = 0;
    std::uint64_t drawCache = 0;
    std::uint64_t storageImageCopies = 0;
    std::uint64_t depthPlaneCopies = 0;
    std::uint64_t stencilPlaneCopies = 0;
    std::uint64_t shaderResults = 0;
    std::uint64_t shaderResultTables = 0;
    std::uint64_t resourcePlans = 0;
    std::optional<HostAllocatorHeldBytes> operatorNew;
};

HeapOwnerReport ReadHeapOwners();
std::string FormatHeapOwners(const HeapOwnerReport& report, std::optional<std::uint64_t> processHeap);

}

#endif
