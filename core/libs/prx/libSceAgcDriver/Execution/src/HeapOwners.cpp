#include "prx/libSceAgcDriver/Execution/include/HeapOwners.hpp"
#include <array>
#include <cstdio>

namespace AgcDriver {

std::atomic<std::uint64_t>& HeapOwnerBytes(HeapOwner owner) {
    static constinit std::array<std::atomic<std::uint64_t>, static_cast<std::size_t>(HeapOwner::Count)> bytes{};
    return bytes[static_cast<std::size_t>(owner)];
}

HeapOwnerReport ReadHeapOwners() {
    const auto held = [](HeapOwner owner) { return HeapOwnerBytes(owner).load(std::memory_order_relaxed); };
    HeapOwnerReport report;
    report.dispatchCache = held(HeapOwner::DispatchCache);
    report.storageImageCopies = held(HeapOwner::StorageImageCopies);
    report.depthPlaneCopies = held(HeapOwner::DepthPlaneCopies);
    report.stencilPlaneCopies = held(HeapOwner::StencilPlaneCopies);
    return report;
}

std::string FormatHeapOwners(const HeapOwnerReport& report, std::optional<std::uint64_t> processHeap) {
    const auto mib = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    char buffer[512];
    std::snprintf(buffer, sizeof(buffer), "[heap-owners] dispatch cache %.1f MiB, storage image copies %.1f, depth plane copies %.1f, stencil plane copies %.1f, shader results %.1f, shader result tables %.1f, resource plans %.1f; ",
        mib(report.dispatchCache), mib(report.storageImageCopies), mib(report.depthPlaneCopies), mib(report.stencilPlaneCopies), mib(report.shaderResults), mib(report.shaderResultTables), mib(report.resourcePlans));
    std::string text = buffer;
    const auto listed = report.dispatchCache + report.storageImageCopies + report.depthPlaneCopies + report.stencilPlaneCopies + report.shaderResults + report.shaderResultTables + report.resourcePlans;
    if (processHeap) std::snprintf(buffer, sizeof(buffer), "listed %.1f of %.1f MiB committed by the process heap", mib(listed), mib(*processHeap));
    else std::snprintf(buffer, sizeof(buffer), "listed %.1f MiB, process heap size unavailable", mib(listed));
    return text + buffer;
}

}
