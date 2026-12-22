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
    report.drawCache = held(HeapOwner::DrawCache);
    report.storageImageCopies = held(HeapOwner::StorageImageCopies);
    report.depthPlaneCopies = held(HeapOwner::DepthPlaneCopies);
    report.stencilPlaneCopies = held(HeapOwner::StencilPlaneCopies);
    return report;
}

std::string FormatHeapOwners(const HeapOwnerReport& report, std::optional<std::uint64_t> processHeap) {
    const auto mib = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    char buffer[512];
    std::snprintf(buffer, sizeof(buffer), "[heap-owners] dispatch cache %.1f MiB, draw cache %.1f, storage image copies %.1f, depth plane copies %.1f, stencil plane copies %.1f, shader results %.1f, shader result tables %.1f, resource plans %.1f; ",
        mib(report.dispatchCache), mib(report.drawCache), mib(report.storageImageCopies), mib(report.depthPlaneCopies), mib(report.stencilPlaneCopies), mib(report.shaderResults), mib(report.shaderResultTables), mib(report.resourcePlans));
    std::string text = buffer;
    const auto listed = report.dispatchCache + report.drawCache + report.storageImageCopies + report.depthPlaneCopies + report.stencilPlaneCopies + report.shaderResults + report.shaderResultTables + report.resourcePlans;
    if (processHeap) std::snprintf(buffer, sizeof(buffer), "listed %.1f of %.1f MiB committed by the process heap", mib(listed), mib(*processHeap));
    else std::snprintf(buffer, sizeof(buffer), "listed %.1f MiB, process heap size unavailable", mib(listed));
    text += buffer;
    if (report.operatorNew) {
        const auto& held = *report.operatorNew;
        std::snprintf(buffer, sizeof(buffer), "; operator new of the driver library holds %.1f MiB: %.1f in blocks up to 4 KiB, %.1f up to 1 MiB, %.1f larger", mib(held.small + held.medium + held.large), mib(held.small), mib(held.medium), mib(held.large));
        text += buffer;
    }
    return text;
}

std::string FormatHostAllocationSites(std::span<const HostAllocationSite> sites) {
    std::string text = "[heap-sites]";
    char buffer[64];
    for (const auto& site : sites) {
        std::snprintf(buffer, sizeof(buffer), "%s %.1f MiB in %llu:", &site == sites.data() ? "" : ";", static_cast<double>(site.bytes) / (1024.0 * 1024.0), static_cast<unsigned long long>(site.blocks));
        text += buffer;
        for (const auto frame : site.frames) {
            if (frame == 0) break;
            std::snprintf(buffer, sizeof(buffer), " +0x%x", frame);
            text += buffer;
        }
    }
    return text;
}

}
