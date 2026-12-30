#include "prx/libSceAgcDriver/Execution/include/HeapOwners.hpp"
#include <array>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace AgcDriver;

namespace {

constexpr std::uint64_t MiB = 1ull << 20u;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void counting() {
    using Bytes = OwnedBytes<HeapOwner::StorageImageCopies>;
    const auto held = [] { return HeapOwnerBytes(HeapOwner::StorageImageCopies).load(); };
    Require(held() == 0, "the counter does not start at zero");
    {
        Bytes bytes(3 * MiB);
        Require(held() == bytes.capacity() && bytes.front() == std::byte{} && bytes.back() == std::byte{}, "a new buffer is not counted or not zeroed");
        bytes.resize(5 * MiB);
        Require(held() == bytes.capacity(), "growing a buffer did not move its count");
        bytes.clear();
        Require(held() == bytes.capacity() && held() >= 5 * MiB, "clearing a buffer that keeps its memory changed its count");
        Bytes moved = std::move(bytes);
        Require(held() == moved.capacity(), "moving a buffer changed the count");
        Bytes other(MiB);
        moved.swap(other);
        Require(held() == moved.capacity() + other.capacity(), "swapping buffers changed the count");
        Bytes().swap(other);
        Require(held() == moved.capacity(), "swapping with an empty buffer did not release the count");
        OwnedBytes<HeapOwner::DepthPlaneCopies> depth(2 * MiB);
        Require(held() == moved.capacity() && HeapOwnerBytes(HeapOwner::DepthPlaneCopies).load() == depth.capacity(), "one owner's buffer was counted for another");
        const auto report = ReadHeapOwners();
        Require(report.storageImageCopies == held() && report.depthPlaneCopies == depth.capacity() && report.stencilPlaneCopies == 0 && report.dispatchCache == 0 && report.drawCache == 0, "the report does not hold each owner's count");
    }
    Require(held() == 0 && HeapOwnerBytes(HeapOwner::DepthPlaneCopies).load() == 0, "destroyed buffers are still counted");
}

void threads() {
    std::vector<std::thread> workers;
    for (unsigned worker = 0; worker < 4; ++worker) {
        workers.emplace_back([] {
            for (std::size_t round = 1; round <= 2000; ++round) OwnedBytes<HeapOwner::StencilPlaneCopies> bytes(round);
        });
    }
    for (auto& worker : workers) worker.join();
    Require(HeapOwnerBytes(HeapOwner::StencilPlaneCopies).load() == 0, "concurrent buffers left a count behind");
}

void sites() {
    std::array<HostAllocationSite, 2> held{};
    held[0] = {{0x1234, 0xabcdef}, 3, 96 * MiB};
    held[1] = {{0x10}, 1, 3 * MiB / 2};
    Require(FormatHostAllocationSites(held) == "[heap-sites] 96.0 MiB in 3: +0x1234 +0xabcdef; 1.5 MiB in 1: +0x10", "the allocation site line differs: " + FormatHostAllocationSites(held));
    Require(FormatHostAllocationSites({}) == "[heap-sites]", "the empty allocation site line differs");
}

void format() {
    const HeapOwnerReport report{1024 * MiB, 250 * MiB, 592 * MiB, 596 * MiB, 3 * MiB / 2, 208 * MiB, MiB, 41 * MiB, std::nullopt};
    const std::string owners = "[heap-owners] dispatch cache 1024.0 MiB, draw cache 250.0, storage image copies 592.0, depth plane copies 596.0, stencil plane copies 1.5, shader results 208.0, shader result tables 1.0, resource plans 41.0; ";
    Require(FormatHeapOwners(report, 4116 * MiB) == owners + "listed 2713.5 of 4116.0 MiB committed by the process heap", "the report line differs: " + FormatHeapOwners(report, 4116 * MiB));
    Require(FormatHeapOwners(report, std::nullopt) == owners + "listed 2713.5 MiB, process heap size unavailable", "the report line without a heap size differs: " + FormatHeapOwners(report, std::nullopt));
    auto traced = report;
    traced.operatorNew = HostAllocatorHeldBytes{700 * MiB, 900 * MiB, 1400 * MiB + MiB / 2};
    Require(FormatHeapOwners(traced, 4116 * MiB) == owners + "listed 2713.5 of 4116.0 MiB committed by the process heap; operator new of the driver library holds 3000.5 MiB: 700.0 in blocks up to 4 KiB, 900.0 up to 1 MiB, 1400.5 larger", "the report line with the allocator's bytes differs: " + FormatHeapOwners(traced, 4116 * MiB));
}

}

int main() {
    try {
        sites();
        counting();
        threads();
        format();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAILED: %s\n", error.what());
        return 1;
    }
    std::puts("heap owner tests passed");
    return 0;
}
