#include "prx/libSceAgcDriver/Graphics/include/MemoryBudget.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace AgcDriver::Graphics {

DeviceLocalBudgetCap ParseDeviceLocalBudgetCap(const char* text) {
    if (text == nullptr || *text == '\0') return {};
    constexpr auto Largest = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t mebibytes = 0;
    bool saturated = false;
    for (const char* digit = text; *digit != '\0'; ++digit) {
        if (*digit < '0' || *digit > '9') return {0, true};
        const auto value = static_cast<std::uint64_t>(*digit - '0');
        if (mebibytes > (Largest - value) / 10u) {
            saturated = true;
        } else {
            mebibytes = mebibytes * 10u + value;
        }
    }
    if (saturated || mebibytes > Largest >> 20u) return {Largest, false};
    return {mebibytes << 20u, false};
}

std::uint64_t DeviceLocalBudgetCapBytes() {
    static const std::uint64_t bytes = [] {
        const char* text = std::getenv("APS5_DEVICE_LOCAL_BUDGET_MIB");
        const auto cap = ParseDeviceLocalBudgetCap(text);
        if (cap.invalid) std::fprintf(stderr, "[gpu] APS5_DEVICE_LOCAL_BUDGET_MIB=%s is not a whole number of MiB; the device-local budget is not capped\n", text);
        return cap.bytes;
    }();
    return bytes;
}

void CapDeviceLocalBudget(const VkPhysicalDeviceMemoryProperties& memory, VkPhysicalDeviceMemoryBudgetPropertiesEXT& reported, std::uint64_t cap) {
    if (cap == 0) return;
    for (std::uint32_t heap = 0; heap < std::min<std::uint32_t>(memory.memoryHeapCount, VK_MAX_MEMORY_HEAPS); ++heap) {
        if ((memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) continue;
        if (reported.heapBudget[heap] != 0) {
            reported.heapBudget[heap] = std::min<VkDeviceSize>(reported.heapBudget[heap], cap);
        } else if (memory.memoryHeaps[heap].size > cap) {
            reported.heapBudget[heap] = cap;
        }
    }
}

VkPhysicalDeviceMemoryProperties CappedDeviceLocalHeaps(const VkPhysicalDeviceMemoryProperties& memory, std::uint64_t cap) {
    auto capped = memory;
    if (cap == 0) return capped;
    const auto count = std::min<std::uint32_t>(capped.memoryHeapCount, VK_MAX_MEMORY_HEAPS);
    const auto deviceLocal = [&](std::uint32_t heap) { return (memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0; };
    std::optional<std::uint32_t> largest;
    for (std::uint32_t heap = 0; heap < count; ++heap) {
        if (deviceLocal(heap) && (!largest || memory.memoryHeaps[heap].size > memory.memoryHeaps[*largest].size)) largest = heap;
    }
    for (std::uint32_t heap = 0; heap < count; ++heap) {
        if (deviceLocal(heap)) capped.memoryHeaps[heap].size = std::min<VkDeviceSize>(capped.memoryHeaps[heap].size, cap);
    }
    if (largest) {
        const auto top = capped.memoryHeaps[*largest].size;
        for (std::uint32_t heap = 0; heap < *largest; ++heap) {
            if (deviceLocal(heap) && top != 0 && capped.memoryHeaps[heap].size >= top) capped.memoryHeaps[heap].size = top - 1u;
        }
    }
    return capped;
}

VkPhysicalDeviceMemoryBudgetPropertiesEXT ReadMemoryBudget(PFN_vkGetPhysicalDeviceMemoryProperties2 query, VkPhysicalDevice physical, const VkPhysicalDeviceMemoryProperties& memory, std::uint64_t cap) {
    VkPhysicalDeviceMemoryBudgetPropertiesEXT reported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &reported};
    query(physical, &properties);
    CapDeviceLocalBudget(memory, reported, cap);
    return reported;
}

namespace {

std::atomic<const HostCommitReport*> hostCommitForTest{nullptr};

void reportCommitBound(const VkPhysicalDeviceMemoryProperties& memory, const VkPhysicalDeviceMemoryBudgetPropertiesEXT& before, const VkPhysicalDeviceMemoryBudgetPropertiesEXT& after, std::uint64_t available, std::uint64_t reserve) {
    static std::atomic<std::int64_t> next{0};
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto due = next.load(std::memory_order_relaxed);
    if (now < due || !next.compare_exchange_strong(due, now + 10000, std::memory_order_relaxed)) return;
    for (std::uint32_t heap = 0; heap < std::min<std::uint32_t>(memory.memoryHeapCount, VK_MAX_MEMORY_HEAPS); ++heap) {
        if (after.heapBudget[heap] == before.heapBudget[heap]) continue;
        std::fprintf(stderr, "[gpu] texture cache budget of device-local heap %u bound to %llu of %llu MiB (%llu MiB in use): Windows can commit %llu MiB more and %llu MiB stay reserved (APS5_COMMIT_RESERVE_MIB)\n", heap,
            static_cast<unsigned long long>(after.heapBudget[heap] >> 20u), static_cast<unsigned long long>(before.heapBudget[heap] >> 20u), static_cast<unsigned long long>(before.heapUsage[heap] >> 20u),
            static_cast<unsigned long long>(available >> 20u), static_cast<unsigned long long>(reserve >> 20u));
    }
}

}

void OverrideHostCommitForTest(const HostCommitReport* report) {
    hostCommitForTest.store(report, std::memory_order_release);
}

std::optional<HostCommitReport> ReadHostCommit() {
    if (const auto* report = hostCommitForTest.load(std::memory_order_acquire); report != nullptr) return *report;
#ifdef _WIN32
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) == 0) return std::nullopt;
    return HostCommitReport{status.ullAvailPageFile, status.ullTotalPhys};
#else
    return std::nullopt;
#endif
}

std::uint64_t HostCommitReserve(const char* text, std::uint64_t physical) {
    const auto parsed = ParseDeviceLocalBudgetCap(text);
    if (text == nullptr || *text == '\0' || parsed.invalid) return physical / 8u;
    return parsed.bytes;
}

bool BoundDeviceLocalBudgetByCommit(const VkPhysicalDeviceMemoryProperties& memory, VkPhysicalDeviceMemoryBudgetPropertiesEXT& reported, std::uint64_t available, std::uint64_t reserve) {
    if (reserve == 0) return false;
    bool bound = false;
    for (std::uint32_t heap = 0; heap < std::min<std::uint32_t>(memory.memoryHeapCount, VK_MAX_MEMORY_HEAPS); ++heap) {
        auto& budget = reported.heapBudget[heap];
        const auto usage = reported.heapUsage[heap];
        if ((memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0 || budget == 0) continue;
        std::uint64_t affordable = 0;
        if (available >= reserve) {
            const auto room = available - reserve;
            affordable = usage <= std::numeric_limits<std::uint64_t>::max() - room ? usage + room : std::numeric_limits<std::uint64_t>::max();
        } else {
            affordable = usage - std::min<std::uint64_t>(usage, reserve - available);
        }
        affordable = std::max<std::uint64_t>(affordable, 1u);
        if (affordable >= budget) continue;
        budget = affordable;
        bound = true;
    }
    return bound;
}

VkPhysicalDeviceMemoryBudgetPropertiesEXT ReadCacheMemoryBudget(PFN_vkGetPhysicalDeviceMemoryProperties2 query, VkPhysicalDevice physical, const VkPhysicalDeviceMemoryProperties& memory) {
    auto reported = ReadMemoryBudget(query, physical, memory);
    const auto commit = ReadHostCommit();
    if (!commit) return reported;
    static const char* const text = [] {
        const char* value = std::getenv("APS5_COMMIT_RESERVE_MIB");
        if (ParseDeviceLocalBudgetCap(value).invalid) std::fprintf(stderr, "[gpu] APS5_COMMIT_RESERVE_MIB=%s is not a whole number of MiB; an eighth of the physical memory stays reserved\n", value);
        return value;
    }();
    const auto reserve = HostCommitReserve(text, commit->physical);
    const auto before = reported;
    if (BoundDeviceLocalBudgetByCommit(memory, reported, commit->available, reserve)) reportCommitBound(memory, before, reported, commit->available, reserve);
    return reported;
}

}
