#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/OrderedTurnProbe.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include "tests/TemporaryFile.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t MaxThreads = 64;
constexpr std::uint32_t Results = 4;
constexpr std::uint32_t Counters = 4;
constexpr std::uint32_t CounterOffset = 0x10;
constexpr std::array<std::uint32_t, Counters> Starts{1000, 2000, 3000, 4000};
constexpr std::uint32_t UntouchedAppend = 0x5eed0001u;
constexpr std::uint32_t UntouchedConsume = 0x5eed0002u;
constexpr std::uint32_t UntouchedOrdered = 0x5eed0003u;
constexpr std::size_t ActiveLanesLiteral = 12;
constexpr std::size_t OrderedWaveMaskLiteral = 5;
constexpr std::size_t OrderedM0Literal = 7;
constexpr std::size_t OrderedFirstLaneLiteral = 9;
constexpr std::size_t OrderedOperationLiteral = 10;
constexpr std::uint32_t OrderedAdd = 0xd8fe0310u;
constexpr std::uint32_t OrderedSwap = 0xd8fe1310u;
constexpr std::uint32_t OrderedAddHeld = 0xd8fe0210u;
constexpr std::uint32_t OrderedTurnReads = AgcDriver::OrderedTurnReads;
alignas(256) std::array<std::uint32_t, MaxThreads * Results> Output{};
alignas(16) std::array<std::uint32_t, Counters> CounterReadback{};

alignas(256) auto Code = std::to_array<std::uint32_t>({
    0x34060082,
    0x7e0c02ff, UntouchedAppend, 0x7e0e02ff, UntouchedConsume,
    0xbefc03ff, 0x0000ffff,
    0xd8fa0010, 0x04000000,
    0xd8f60014, 0x05000000,
    0x7da800ff, 0,
    0xd8fa0018, 0x06000000,
    0xd8f6001c, 0x07000000,
    0xbefe04c1,
    0xbf8cc07f,
    0xe0702000, 0x80000403, 0xe0702004, 0x80000503, 0xe0702008, 0x80000603, 0xe070200c, 0x80000703,
    0xbf810000,
});

alignas(256) auto OrderedCode = std::to_array<std::uint32_t>({
    0x34060082,
    0x4a020083,
    0x7e0a02ff, UntouchedOrdered,
    0x360400ff, 0x0000003f,
    0xbefc03ff, 0x0000ffff,
    0x7da604ff, 0x00000000,
    OrderedAdd, 0x05000001,
    0xbefe04c1,
    0xbf8cc07f,
    0xe0702000, 0x80000503,
    0xbf810000,
});

constexpr std::uint32_t OrderedGroups = 64;
constexpr std::size_t OrderedGroupsOperationLiteral = 16;
constexpr std::uint32_t ManyOrderedGroups = 2560;
constexpr std::uint32_t EmitterGroups = 8;
alignas(256) std::array<std::uint32_t, ManyOrderedGroups * MaxThreads * 2u> GroupOutput{};
alignas(256) std::array<std::uint32_t, 64> GroupProgramCode{};
alignas(16) std::array<std::uint32_t, 3> GroupArguments{OrderedGroups, 1, 1};

alignas(256) auto OrderedGroupsCode = std::to_array<std::uint32_t>({
    0x34060081,
    0x8f058704,
    0x4a060605,
    0x80068104,
    0x7e020206,
    0xbe880304,
    0x808704c0,
    0x8f078a07,
    0x93080708,
    0x80080708,
    0x80878107,
    0xbf078007,
    0xbf85fffb,
    0x7e0c0208,
    0xbefc0380,
    0xbf8cc07f,
    OrderedAdd, 0x05000001,
    0xbf8cc07f,
    0xe0702000, 0x80000503,
    0xe0702004, 0x80000603,
    0xbf810000,
});

alignas(256) constexpr std::array<std::uint32_t, 22> FaultAppendCode{
    0x34040084, 0x4a0404ff, 0x00010800, 0x34080081, 0x36080882, 0x4a040504, 0x34060083, 0x4a0606ff, 0x00008000,
    0xdc388ff8, 0x04000002, 0xbf8c3f70, 0xbf8a0000,
    0xbefc03ff, 0x0000ffff, 0xd8fa0010, 0x04000000,
    0xdc708000, 0x00000503, 0xdc708004, 0x00000703, 0xbf810000,
};

struct OrderedRun {
    std::uint32_t m0;
    std::uint32_t firstLaneEighths;
};

constexpr std::array<OrderedRun, 4> OrderedRuns{{{0, 0}, {7, 0}, {7, 2}, {7, 5}}};

struct Workgroup {
    std::uint32_t threads;
    std::uint32_t waveSize;
    std::uint32_t activeLanes;

    std::string Name() const {
        return "wave" + std::to_string(waveSize) + " " + std::to_string(threads) + " threads, " + std::to_string(activeLanes) + " active";
    }
};

constexpr std::array<Workgroup, 4> Workgroups{{{32, 32, 32}, {32, 32, 20}, {64, 32, 40}, {64, 64, 40}}};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t count) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (4u << 16u), count, 0x11016facu};
}

std::vector<std::uint32_t> Packet(std::uint32_t opcode, std::initializer_list<std::uint32_t> payload) {
    std::vector<std::uint32_t> result{0xc0000000u | (static_cast<std::uint32_t>(payload.size() - 1) << 16u) | (opcode << 8u)};
    result.insert(result.end(), payload);
    return result;
}

void Execute(AgcDriver::QueueState& queue, const std::vector<std::uint32_t>& packet) {
    AgcDriver::Pm4::Validate(packet, 0);
    AgcDriver::Pm4::Execute(packet, queue);
}

void SetCounters(AgcDriver::QueueState& queue) {
    for (std::uint32_t counter = 0; counter < Counters; ++counter) Execute(queue, Packet(0x50, {0x40100000u, Starts[counter], 0, CounterOffset + counter * 4u, 0, 4}));
}

std::array<std::uint32_t, Counters> ReadCounters(AgcDriver::QueueState& queue) {
    CounterReadback.fill(0xdeadbeefu);
    const auto address = reinterpret_cast<std::uintptr_t>(CounterReadback.data());
    Execute(queue, Packet(0x50, {0x20000000u, CounterOffset, 0, static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u), Counters * 4u}));
    return CounterReadback;
}

void Run(AgcDriver::VulkanDevice& device, const Workgroup& workgroup, std::span<const std::uint32_t> code) {
    Output.fill(0xdeadbeefu);
    std::vector<std::uint32_t> userData(4, 0u);
    const auto output = BufferDescriptor(Output.data(), static_cast<std::uint32_t>(Output.size()));
    std::copy(output.begin(), output.end(), userData.begin());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{workgroup.threads, 1, 1}, 0, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {workgroup.waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    device.Dispatch(result, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
}

int RunGroups(AgcDriver::VulkanDevice& device, std::uint32_t threads, bool indirect) {
    GroupOutput.fill(0xdeadbeefu);
    std::vector<std::uint32_t> userData(4, 0u);
    const auto output = BufferDescriptor(GroupOutput.data(), static_cast<std::uint32_t>(GroupOutput.size()));
    std::copy(output.begin(), output.end(), userData.begin());
    const std::span<const std::uint32_t> code(OrderedGroupsCode);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{threads, 1, 1}, 0, {true, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {threads, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    Require(result.orderedWaves, "a program with ds_ordered_count is not marked as counting in wave order");
    int reason = 0;
    if (indirect) reason = device.DispatchIndirect(result, reinterpret_cast<std::uintptr_t>(GroupArguments.data()), {}, reinterpret_cast<std::uintptr_t>(code.data())).cpuReason;
    else device.Dispatch(result, OrderedGroups, 1, 1, {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    return reason;
}

void CheckGroups(std::uint32_t threads, bool swap, bool indirect, const std::array<std::uint32_t, Counters>& counters) {
    const auto what = "wave" + std::to_string(threads) + (indirect ? " indirect" : "") + " ds_ordered_count" + (swap ? " swap" : "") + " over " + std::to_string(OrderedGroups) + " workgroups";
    auto expected = Starts[0];
    for (std::uint32_t group = 0; group < OrderedGroups; ++group) {
        for (std::uint32_t lane = 0; lane < threads; ++lane) {
            const auto actual = GroupOutput[group * 128u + lane * 2u];
            Require(actual == expected, what + ": lane " + std::to_string(lane) + " of workgroup " + std::to_string(group) + " returned " + std::to_string(actual) + ", expected " + std::to_string(expected));
        }
        expected = swap ? group + 1u : expected + group + 1u;
    }
    Require(counters[0] == expected, what + ": GDS counter 0 is " + std::to_string(counters[0]) + ", expected " + std::to_string(expected));
}

struct GroupJob {
    std::string name;
    std::uint32_t threads = 64;
    std::uint32_t waveSize = 64;
    std::array<std::uint32_t, 3> groups{OrderedGroups, 1, 1};
    bool emitters = false;
    bool idleEvenGroups = false;
    std::uint32_t delayShift = 10;
    std::uint32_t turnReads = 0;
    std::uint32_t add = OrderedAdd;

    std::uint32_t Groups() const { return groups[0] * groups[1] * groups[2]; }
    std::uint32_t LaneShift() const { return threads > 64u ? 8u : 7u; }
    std::string Name() const { return name + ", wave" + std::to_string(waveSize) + " with " + std::to_string(threads) + " threads" + (turnReads != 0u ? " taking turns" : ""); }
};

std::span<const std::uint32_t> BuildGroupProgram(const GroupJob& job) {
    std::vector<std::uint32_t> code;
    const auto add = [&](std::initializer_list<std::uint32_t> words) { code.insert(code.end(), words); };
    if (job.groups[1] * job.groups[2] != 1u) add({0x93060006u | (0x80u + job.groups[1]) << 8u, 0x80050506u, 0x93050005u | (0x80u + job.groups[0]) << 8u, 0x80040504u});
    add({0x34060081u, 0x8f050004u | (0x80u + job.LaneShift()) << 8u, 0x4a060605u, 0x80068104u, 0x7e020206u});
    add({0xbe880304u, 0x8707bf04u, 0x808707c0u, 0x8f070007u | (0x80u + job.delayShift) << 8u, 0x93080708u, 0x80080708u, 0x80878107u, 0xbf078007u, 0xbf85fffbu, 0x7e0c0208u});
    add({0xbefc0380u, 0xbf8cc07fu});
    if (job.idleEvenGroups) add({0xbf0d8004u, 0x85fe80c1u});
    if (job.emitters) add({0x87098704u, 0xbf068709u, 0xbf850003u, job.add, 0x05000001u, 0xbf820003u, 0x7e020280u, OrderedSwap, 0x05000001u});
    else add({job.add, 0x05000001u});
    if (job.idleEvenGroups) add({0xbefe04c1u});
    add({0xbf8cc07fu, 0xe0702000u, 0x80000503u, 0xe0702004u, 0x80000603u, 0xbf810000u});
    Require(code.size() <= GroupProgramCode.size(), "the workgroup program does not fit its buffer");
    std::copy(code.begin(), code.end(), GroupProgramCode.begin());
    return std::span<const std::uint32_t>(GroupProgramCode).first(code.size());
}

std::uint32_t CheckGroupJob(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue, const GroupJob& job) {
    const auto code = BuildGroupProgram(job);
    GroupOutput.fill(0xdeadbeefu);
    SetCounters(queue);
    std::vector<std::uint32_t> userData(4, 0u);
    const auto output = BufferDescriptor(GroupOutput.data(), static_cast<std::uint32_t>(GroupOutput.size()));
    std::copy(output.begin(), output.end(), userData.begin());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const bool volume = job.groups[1] * job.groups[2] != 1u;
    const ShaderRecompiler::ShaderComputeStageInfo compute{{job.threads, 1, 1}, 0, {true, volume, volume}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {job.waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    request.target.orderedTurnReads = job.turnReads;
    const auto result = ShaderRecompiler::Recompile(request);
    Require(job.turnReads != 0u || result.orderedTurnWaves == 0u, job.Name() + ": the program takes turns without being asked to");
    device.Dispatch(result, job.groups[0], job.groups[1], job.groups[2], {}, reinterpret_cast<std::uintptr_t>(code.data()));
    device.WaitIdle();
    const auto counters = ReadCounters(queue);
    const auto waves = job.threads / job.waveSize;
    auto counter = Starts[0];
    for (std::uint32_t group = 0; group < job.Groups(); ++group) {
        if (job.idleEvenGroups && group % 2u == 0u) continue;
        const bool resets = job.emitters && group % EmitterGroups == EmitterGroups - 1u;
        std::vector<std::uint32_t> expected(waves);
        for (auto& value : expected) {
            value = counter;
            counter = resets ? 0u : counter + group + 1u;
        }
        std::vector<std::uint32_t> values(waves);
        for (std::uint32_t lane = 0; lane < job.threads; ++lane) {
            const auto actual = GroupOutput[(group << job.LaneShift()) + lane * 2u];
            if (lane % job.waveSize == 0u) values[lane / job.waveSize] = actual;
            Require(actual == values[lane / job.waveSize], job.Name() + ": the lanes of a wave of workgroup " + std::to_string(group) + " returned " + std::to_string(actual) + " and " + std::to_string(values[lane / job.waveSize]));
        }
        if (result.orderedTurnWaves == 0u) {
            std::sort(expected.begin(), expected.end());
            std::sort(values.begin(), values.end());
        }
        for (std::uint32_t wave = 0; wave < waves; ++wave) Require(values[wave] == expected[wave], job.Name() + ": workgroup " + std::to_string(group) + " returned " + std::to_string(values[wave]) + ", expected " + std::to_string(expected[wave]));
    }
    Require(counters[0] == counter, job.Name() + ": GDS counter 0 is " + std::to_string(counters[0]) + ", expected " + std::to_string(counter));
    return result.orderedTurnWaves;
}

void CheckGroupJobs(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue) {
    for (const std::uint32_t waveSize : {32u, 64u}) {
        const std::array<GroupJob, 7> jobs{{
            {.name = "one workgroup", .threads = waveSize, .waveSize = waveSize, .groups = {1, 1, 1}},
            {.name = "emitters that reset the counter", .threads = waveSize, .waveSize = waveSize, .emitters = true},
            {.name = "even workgroups without an active lane", .threads = waveSize, .waveSize = waveSize, .idleEvenGroups = true},
            {.name = "5x3x2 workgroups", .threads = waveSize, .waveSize = waveSize, .groups = {5, 3, 2}},
            {.name = "more workgroups than wave IDs", .threads = waveSize, .waveSize = waveSize, .groups = {ManyOrderedGroups, 1, 1}, .emitters = true, .delayShift = 5},
            {.name = "workgroups of two waves", .threads = waveSize * 2u, .waveSize = waveSize, .groups = {32, 1, 1}},
            {.name = "emitters of two-wave workgroups", .threads = waveSize * 2u, .waveSize = waveSize, .groups = {32, 1, 1}, .emitters = true},
        }};
        for (auto job : jobs) {
            CheckGroupJob(device, queue, job);
            job.turnReads = OrderedTurnReads;
            const auto waves = CheckGroupJob(device, queue, job);
            std::cout << job.Name() << ": " << waves << " waves per workgroup take turns" << std::endl;
            Require(waves == job.threads / waveSize || device.Target().subgroupSize != 32u, job.Name() + ": " + std::to_string(waves) + " waves per workgroup take turns on a device with 32-lane subgroups");
        }
        Require(CheckGroupJob(device, queue, {.name = "waves that keep their turn", .threads = waveSize, .waveSize = waveSize, .turnReads = OrderedTurnReads, .add = OrderedAddHeld}) == 0u, "a program that does not release its wave takes turns");
    }
}

void CheckMissedTurn(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue) {
    GroupJob job{.name = "a missed turn", .threads = 32, .waveSize = 32, .delayShift = 12, .turnReads = 1};
    std::string failure;
    std::uint32_t waves = 0;
    try {
        waves = CheckGroupJob(device, queue, job);
    } catch (const std::exception& error) {
        failure = error.what();
    }
    if (failure.empty() && waves == 0u) return;
    Require(failure.find("waited too long for its turn") != std::string::npos, "a wave that misses its turn does not stop the driver: " + (failure.empty() ? std::string("no error") : failure));
    job.name = "a dispatch after a missed turn";
    job.turnReads = OrderedTurnReads;
    CheckGroupJob(device, queue, job);
}

void CheckSelectedMode(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue, bool turns, const std::string& what) {
    for (const std::uint32_t waveSize : {32u, 64u}) {
        const auto reads = device.ComputeTarget(waveSize).orderedTurnReads;
        Require((reads != 0u) == turns, what + ": a wave" + std::to_string(waveSize) + " program is compiled with " + std::to_string(reads) + " turn reads");
        CheckGroupJob(device, queue, {.name = what, .threads = waveSize, .waveSize = waveSize, .emitters = true, .turnReads = reads});
    }
}

void CheckModeSelection(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue) {
    const bool startup = device.ComputeTarget(32).orderedTurnReads != 0u;
    std::cout << "the startup check selected " << (startup ? "16 waves at a time" : "one workgroup at a time") << std::endl;
    CheckSelectedMode(device, queue, startup, "the mode of the startup check");
    SetCounters(queue);
    device.WaitIdle();
    const auto* gds = reinterpret_cast<const std::uint8_t*>(AgcDriver::Pm4::GdsAddress());
    const std::vector<std::uint8_t> before(gds, gds + AgcDriver::Pm4::GdsBytes);
    Require(!device.SelectOrderedTurns(1), "a device whose waves miss their turn in the check is still selected to take turns");
    Require(std::memcmp(before.data(), gds, before.size()) == 0, "the check changed the global data share");
    CheckSelectedMode(device, queue, false, "a device that failed the check");
    Require(device.SelectOrderedTurns(OrderedTurnReads) == startup, "a second check of the same device gives another result");
    CheckSelectedMode(device, queue, startup, "a device checked again");
}

void CheckOrderedBase(AgcDriver::VulkanDevice& device, AgcDriver::QueueState& queue, const Workgroup& workgroup, std::uint32_t operation) {
    OrderedCode[OrderedWaveMaskLiteral] = workgroup.waveSize - 1u;
    OrderedCode[OrderedFirstLaneLiteral] = 0;
    for (std::uint32_t target = 0; target < Counters; ++target) {
        for (const std::uint32_t offset : {0u, 4u}) {
            const auto base = CounterOffset + target * 4u - offset;
            const auto what = workgroup.Name() + " ds_ordered_count" + (operation == OrderedSwap ? " swap" : "") + " with GDS base " + std::to_string(base) + " and offset " + std::to_string(offset);
            SetCounters(queue);
            OrderedCode[OrderedM0Literal] = base << 16u | 7u;
            OrderedCode[OrderedOperationLiteral] = (operation & ~0xffu) | offset;
            Run(device, workgroup, OrderedCode);
            const auto counters = ReadCounters(queue);
            for (std::uint32_t counter = 0; counter < Counters; ++counter) {
                Require((counters[counter] != Starts[counter]) == (counter == target), what + ": GDS counter " + std::to_string(counter) + " is " + std::to_string(counters[counter]) + " after starting at " + std::to_string(Starts[counter]) + ", but the program counts in counter " + std::to_string(target));
            }
            bool returned = false;
            for (std::uint32_t lane = 0; lane < workgroup.threads; ++lane) returned |= Output[lane * Results] == Starts[target];
            Require(returned, what + ": no wave got the counter's start value");
        }
    }
    OrderedCode[OrderedM0Literal] = 0x0000ffffu;
}

class GuestBlock {
public:
    GuestBlock() {
#ifdef _WIN32
        block = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, BlockBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
        block = static_cast<std::uint8_t*>(std::aligned_alloc(BlockBytes, BlockBytes));
#endif
        Require(block != nullptr, "gds append consume: cannot allocate the guest block");
        GuestAllocations::Mutation().Add(block, BlockBytes, true, true, true);
    }

    ~GuestBlock() {
        GuestAllocations::Mutation().Remove(block);
#ifdef _WIN32
        VirtualFree(block, 0, MEM_RELEASE);
#else
        std::free(block);
#endif
    }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    std::uint64_t Address() const { return reinterpret_cast<std::uintptr_t>(block); }

private:
    static constexpr std::size_t BlockBytes = 65536;
    std::uint8_t* block = nullptr;
};

class StderrCapture {
public:
    StderrCapture() {
        std::fflush(stderr);
        file = TemporaryFile::Open();
        Require(file != nullptr, "gds append consume: cannot capture the fault report");
#ifdef _WIN32
        saved = _dup(_fileno(stderr));
        _dup2(_fileno(file), _fileno(stderr));
#else
        saved = dup(fileno(stderr));
        dup2(fileno(file), fileno(stderr));
#endif
    }

    std::string Finish() {
        std::fflush(stderr);
#ifdef _WIN32
        _dup2(saved, _fileno(stderr));
        _close(saved);
#else
        dup2(saved, fileno(stderr));
        close(saved);
#endif
        std::rewind(file);
        std::string text;
        std::array<char, 4096> buffer{};
        for (std::size_t read = 0; (read = std::fread(buffer.data(), 1, buffer.size(), file)) != 0;) text.append(buffer.data(), read);
        std::fclose(file);
        std::fwrite(text.data(), 1, text.size(), stderr);
        return text;
    }

private:
    std::FILE* file = nullptr;
    int saved = -1;
};

bool GdsImported(const AgcDriver::VulkanDevice& device) {
    AgcDriver::Graphics::Context probe{};
    probe.device = device.Device();
    probe.hostImportAlignment = 1;
    return AgcDriver::Graphics::HostImportCovers(probe, AgcDriver::Pm4::GdsAddress(), AgcDriver::Pm4::GdsBytes);
}

void FaultBallotTests(AgcDriver::VulkanDevice& device) {
    auto target = device.Target();
    target.subgroupSize = 32;
    target.spannedWaves = false;
    target.spannedAnySubgroup = false;
    GuestBlock guest;
    const std::span<const std::uint32_t> code(FaultAppendCode);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{64, 1, 1}, 0, {false, false, false}, false, 1};
    const std::array<std::uint32_t, 2> userData{static_cast<std::uint32_t>(guest.Address()), static_cast<std::uint32_t>(guest.Address() >> 32u)};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {64, 0, userData, compute, std::nullopt, std::nullopt, memory},
        target,
        {0, 0, 0, 128}
    };
    request.useCache = false;
    const auto words = ShaderRecompiler::Recompile(request).spirv.Copy();
    std::unordered_set<std::uint32_t> negated;
    std::unordered_set<std::uint32_t> masked;
    std::unordered_map<std::uint32_t, std::uint32_t> copies;
    const auto resolve = [&](std::uint32_t id) {
        while (copies.contains(id)) id = copies[id];
        return id;
    };
    std::uint32_t ballots = 0;
    std::uint32_t maskedBallots = 0;
    std::uint32_t atomics = 0;
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t header = words[at];
        const std::uint32_t count = header >> 16u;
        const std::uint32_t opcode = header & 0xffffu;
        Require(count != 0u && at + count <= words.size(), "gds append consume: malformed SPIR-V in the fault ballot control");
        const auto operand = [&](std::size_t index) { return words[at + 1u + index]; };
        if (opcode == static_cast<std::uint32_t>(spv::OpCopyObject)) {
            copies[operand(1)] = operand(2);
        } else if (opcode == static_cast<std::uint32_t>(spv::OpLogicalNot)) {
            negated.insert(operand(1));
        } else if (opcode == static_cast<std::uint32_t>(spv::OpLogicalAnd)) {
            if (negated.contains(resolve(operand(2))) || negated.contains(resolve(operand(3)))) masked.insert(operand(1));
        } else if (opcode == static_cast<std::uint32_t>(spv::OpSubgroupBallotKHR)) {
            ++ballots;
            const auto predicate = resolve(operand(2));
            maskedBallots += (masked.contains(predicate) || negated.contains(predicate)) ? 1u : 0u;
        } else if (opcode == static_cast<std::uint32_t>(spv::OpGroupNonUniformBallot)) {
            ++ballots;
            const auto predicate = resolve(operand(3));
            maskedBallots += (masked.contains(predicate) || negated.contains(predicate)) ? 1u : 0u;
        } else if (opcode == static_cast<std::uint32_t>(spv::OpAtomicIAdd)) {
            ++atomics;
        }
        at += count;
    }
    Require(ballots >= 2u, "gds append consume: the fault ballot control has " + std::to_string(ballots) + " ballots, expected the low and high words");
    Require(maskedBallots >= 2u, "gds append consume: only " + std::to_string(maskedBallots) + " of " + std::to_string(ballots) + " ballots mask the faulted lanes out of the exec predicate, expected the append low and high ballots to be masked");
    Require(atomics >= 1u, "gds append consume: the fault ballot control has no counter atomic");
    if (device.Target().subgroupSize < 32u) {
        std::printf("skipped, the fault append dispatch controls need subgroup size 32 or more, device reports %u\n", device.Target().subgroupSize);
        return;
    }
    struct FaultRun {
        const char* name;
        std::uint32_t loadLiteral;
        std::uint32_t healthyLanes;
    };
    for (const auto run : {FaultRun{"all lanes fault", 0x00010800u, 0u}, FaultRun{"lanes 32-63 fault", 65024u, 32u}, FaultRun{"lane 63 faults", 64528u, 63u}}) {
        auto faultCode = FaultAppendCode;
        faultCode[2] = run.loadLiteral;
        const std::span<const std::uint32_t> faultSpan(faultCode);
        const std::array<ShaderRecompiler::MemoryRegion, 1> faultMemory{{{reinterpret_cast<std::uintptr_t>(faultSpan.data()), std::as_bytes(faultSpan)}}};
        ShaderRecompiler::RecompileRequest faultRequest{
            {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(faultSpan.data()), faultSpan, 0, {}},
            {64, 0, userData, compute, std::nullopt, std::nullopt, faultMemory},
            device.Target(),
            {0, 0, 0, 128}
        };
        faultRequest.useCache = false;
        AgcDriver::QueueState queue;
        SetCounters(queue);
        Require(ReadCounters(queue) == Starts, "gds append consume: the GDS counters did not read back as set for the fault dispatch control");
        const auto faultResult = ShaderRecompiler::Recompile(faultRequest);
        std::string failure;
        StderrCapture log;
        try {
            device.Dispatch(faultResult, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(faultSpan.data()));
            device.WaitIdle();
        } catch (const std::exception& error) {
            failure = error.what();
        }
        const auto deferred = log.Finish();
        if (failure.empty()) failure = deferred;
        Require(failure.find("BDA access failed:") != std::string::npos && failure.find("reason=1") != std::string::npos, std::string("gds append consume: no unmapped fault report for the ") + run.name + " control: " + failure);
        if (!GdsImported(device)) {
            std::printf("fault append %s count not tested: the GDS is copied, not imported, and a dispatch that faults does not write its copies back\n", run.name);
            continue;
        }
        auto expected = Starts;
        expected[0] += run.healthyLanes;
        const auto counters = ReadCounters(queue);
        std::printf("fault append %s counter0=%u healthy=%u\n", run.name, counters[0], run.healthyLanes);
        Require(counters == expected, std::string("gds append consume: ") + run.name + " counter 0 is " + std::to_string(counters[0]) + ", expected " + std::to_string(expected[0]) + " after counting only the healthy lanes");
    }
}

void CheckWaves(const Workgroup& workgroup, std::uint32_t result, std::uint32_t start, bool append, bool masked) {
    const auto waves = workgroup.threads / workgroup.waveSize;
    std::vector<std::uint32_t> values(waves);
    std::vector<std::uint32_t> counts(waves);
    const auto what = workgroup.Name() + (masked ? " masked" : "") + (append ? " ds_append" : " ds_consume");
    for (std::uint32_t wave = 0; wave < waves; ++wave) {
        const auto first = wave * workgroup.waveSize;
        for (std::uint32_t lane = first; lane < first + workgroup.waveSize; ++lane) {
            const bool active = !masked || lane < workgroup.activeLanes;
            const auto actual = Output[lane * Results + result];
            if (!active) {
                const auto untouched = append ? UntouchedAppend : UntouchedConsume;
                Require(actual == untouched, what + ": inactive lane " + std::to_string(lane) + " was written " + std::to_string(actual));
                continue;
            }
            if (counts[wave]++ == 0) values[wave] = actual;
            Require(actual == values[wave], what + ": lane " + std::to_string(lane) + " returned " + std::to_string(actual) + ", its wave's first active lane " + std::to_string(values[wave]));
        }
    }
    std::vector<std::uint32_t> order(waves);
    for (std::uint32_t wave = 0; wave < waves; ++wave) order[wave] = wave;
    std::sort(order.begin(), order.end(), [&](std::uint32_t left, std::uint32_t right) { return append ? values[left] < values[right] : values[left] > values[right]; });
    auto expected = start;
    for (const auto wave : order) {
        if (counts[wave] == 0) continue;
        Require(values[wave] == expected, what + ": wave " + std::to_string(wave) + " returned " + std::to_string(values[wave]) + ", expected " + std::to_string(expected));
        expected = append ? expected + counts[wave] : expected - counts[wave];
    }
}

void CheckOrdered(const Workgroup& workgroup, std::uint32_t m0, std::uint32_t firstLane, const std::array<std::uint32_t, Counters>& counters) {
    const auto waves = workgroup.threads / workgroup.waveSize;
    const auto what = workgroup.Name() + " ds_ordered_count with M0 " + std::to_string(m0) + " from lane " + std::to_string(firstLane) + " of each wave";
    std::vector<std::uint32_t> values(waves);
    std::vector<std::uint32_t> order(waves);
    for (std::uint32_t wave = 0; wave < waves; ++wave) {
        order[wave] = wave;
        const auto first = wave * workgroup.waveSize + firstLane;
        values[wave] = Output[first * Results];
        for (std::uint32_t lane = wave * workgroup.waveSize; lane < (wave + 1u) * workgroup.waveSize; ++lane) {
            const auto actual = Output[lane * Results];
            if (lane < first) {
                Require(actual == UntouchedOrdered, what + ": inactive lane " + std::to_string(lane) + " was written " + std::to_string(actual));
                continue;
            }
            Require(actual == values[wave], what + ": lane " + std::to_string(lane) + " returned " + std::to_string(actual) + ", its wave's first active lane " + std::to_string(values[wave]));
        }
    }
    std::sort(order.begin(), order.end(), [&](std::uint32_t left, std::uint32_t right) { return values[left] < values[right]; });
    auto expected = Starts[0];
    for (const auto wave : order) {
        Require(values[wave] == expected, what + ": wave " + std::to_string(wave) + " returned " + std::to_string(values[wave]) + ", expected " + std::to_string(expected));
        expected += wave * workgroup.waveSize + firstLane + 3u;
    }
    Require(counters[0] == expected, what + ": GDS counter 0 is " + std::to_string(counters[0]) + ", expected " + std::to_string(expected));
}

void CheckOrderedSwap(const Workgroup& workgroup, std::uint32_t m0, std::uint32_t firstLane, const std::array<std::uint32_t, Counters>& counters) {
    const auto waves = workgroup.threads / workgroup.waveSize;
    const auto what = workgroup.Name() + " ds_ordered_count swap with M0 " + std::to_string(m0) + " from lane " + std::to_string(firstLane) + " of each wave";
    std::vector<std::uint32_t> seen{counters[0]};
    std::vector<std::uint32_t> expected{Starts[0]};
    for (std::uint32_t wave = 0; wave < waves; ++wave) {
        const auto first = wave * workgroup.waveSize + firstLane;
        for (std::uint32_t lane = wave * workgroup.waveSize; lane < (wave + 1u) * workgroup.waveSize; ++lane) {
            const auto actual = Output[lane * Results];
            if (lane < first) {
                Require(actual == UntouchedOrdered, what + ": inactive lane " + std::to_string(lane) + " was written " + std::to_string(actual));
                continue;
            }
            Require(actual == Output[first * Results], what + ": lane " + std::to_string(lane) + " returned " + std::to_string(actual) + ", its wave's first active lane " + std::to_string(Output[first * Results]));
        }
        seen.push_back(Output[first * Results]);
        expected.push_back(first + 3u);
    }
    std::sort(seen.begin(), seen.end());
    std::sort(expected.begin(), expected.end());
    Require(seen == expected, what + ": the returned values and GDS counter 0 (" + std::to_string(counters[0]) + ") are not the start value and each wave's first active lane value");
}

void Check(const Workgroup& workgroup, std::uint32_t pass, const std::array<std::uint32_t, Counters>& counters) {
    const auto active = std::min(workgroup.activeLanes, workgroup.threads);
    const std::array<std::uint32_t, Counters> steps{workgroup.threads, workgroup.threads, active, active};
    std::array<std::uint32_t, Counters> before{};
    for (std::uint32_t counter = 0; counter < Counters; ++counter) {
        const bool append = counter % 2u == 0u;
        before[counter] = append ? Starts[counter] + pass * steps[counter] : Starts[counter] - pass * steps[counter];
        const auto after = append ? before[counter] + steps[counter] : before[counter] - steps[counter];
        Require(counters[counter] == after, workgroup.Name() + ": GDS counter " + std::to_string(counter) + " after dispatch " + std::to_string(pass + 1u) + " is " + std::to_string(counters[counter]) + ", expected " + std::to_string(after));
    }
    CheckWaves(workgroup, 0, before[0], true, false);
    CheckWaves(workgroup, 1, before[1], false, false);
    CheckWaves(workgroup, 2, before[2], true, true);
    CheckWaves(workgroup, 3, before[3], false, true);
}

}

int main(int argc, char** argv) {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        FaultBallotTests(*device);
        if (device->Target().subgroupSize < 32) {
            std::printf("skipped, the device's subgroups are narrower than a wave32 (%u lanes)\n", device->Target().subgroupSize);
            return VulkanTestSkipped;
        }
        AgcDriver::QueueState queue;
        if (argc > 1 && std::string_view(argv[1]) == "--no-turns") {
            CheckSelectedMode(*device, queue, false, "a device with APS5_NO_ORDERED_TURNS");
            std::puts("gds append consume tests without ordered turns passed");
            return 0;
        }
        for (const auto& workgroup : Workgroups) {
            SetCounters(queue);
            Require(ReadCounters(queue) == Starts, workgroup.Name() + ": the GDS counters did not read back as set");
            Code[ActiveLanesLiteral] = workgroup.activeLanes;
            for (std::uint32_t pass = 0; pass < 2; ++pass) {
                Run(*device, workgroup, Code);
                Check(workgroup, pass, ReadCounters(queue));
            }
            for (const auto& run : OrderedRuns) {
                const auto firstLane = workgroup.waveSize * run.firstLaneEighths / 8u;
                SetCounters(queue);
                OrderedCode[OrderedWaveMaskLiteral] = workgroup.waveSize - 1u;
                OrderedCode[OrderedM0Literal] = run.m0;
                OrderedCode[OrderedFirstLaneLiteral] = firstLane;
                OrderedCode[OrderedOperationLiteral] = OrderedAdd;
                Run(*device, workgroup, OrderedCode);
                CheckOrdered(workgroup, run.m0, firstLane, ReadCounters(queue));
                SetCounters(queue);
                OrderedCode[OrderedOperationLiteral] = OrderedSwap;
                Run(*device, workgroup, OrderedCode);
                CheckOrderedSwap(workgroup, run.m0, firstLane, ReadCounters(queue));
            }
            for (const auto operation : {OrderedAdd, OrderedSwap}) CheckOrderedBase(*device, queue, workgroup, operation);
        }
        for (const std::uint32_t threads : {32u, 64u}) {
            for (const auto operation : {OrderedAdd, OrderedSwap}) {
                for (const bool indirect : {false, true}) {
                    SetCounters(queue);
                    OrderedGroupsCode[OrderedGroupsOperationLiteral] = operation;
                    const auto reason = RunGroups(*device, threads, indirect);
                    CheckGroups(threads, operation == OrderedSwap, indirect, ReadCounters(queue));
                    Require(!indirect || reason != 0, "an indirect dispatch that counts in wave order left its workgroup count to the GPU");
                }
            }
        }
        CheckGroupJobs(*device, queue);
        CheckMissedTurn(*device, queue);
        CheckModeSelection(*device, queue);
        std::puts("gds append consume tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
