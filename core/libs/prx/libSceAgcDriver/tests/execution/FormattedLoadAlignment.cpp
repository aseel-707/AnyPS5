#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;

constexpr std::size_t BlockBytes = 65536;
constexpr std::uint32_t Lanes = 32;
constexpr std::uint32_t Records = 64;
constexpr std::uint32_t ResultWords = 4;
constexpr std::uint32_t InputBytes = 2048;
constexpr std::uint32_t OutputBytes = Lanes * ResultWords * 4u;
constexpr std::uint32_t Fill = 0xdeadbeefu;
constexpr std::uint32_t SwizzleGroup = 8;

enum class Path { Typed, Untyped, GpuDescriptor };

constexpr std::array<std::pair<Path, const char*>, 3> Paths{{{Path::Typed, "typed"}, {Path::Untyped, "untyped"}, {Path::GpuDescriptor, "GPU descriptor"}}};

struct Load {
    const char* name;
    std::uint32_t format;
    std::uint32_t width;
    std::uint32_t channels;
    std::uint32_t stride;
    std::uint32_t offset;
    std::uint32_t soffset;
    bool swizzled;
};

constexpr std::array<Load, 14> Loads{{
    {"16_16_16_16_UINT stride 6", 69, 2, 4, 6, 0, 0, false},
    {"16_16_16_16_UINT stride 8 offset 2", 69, 2, 4, 8, 2, 0, false},
    {"16_16_16_16_UINT stride 6 soffset 2", 69, 2, 4, 6, 0, 2, false},
    {"16_16_16_16_UINT stride 6 offset 3 soffset 3", 69, 2, 4, 6, 3, 3, false},
    {"16_16_UINT stride 6", 27, 2, 2, 6, 0, 0, false},
    {"16_UINT stride 6", 11, 2, 1, 6, 0, 0, false},
    {"16_UINT stride 5", 11, 2, 1, 5, 0, 0, false},
    {"8_8_8_8_UINT stride 5", 60, 1, 4, 5, 0, 0, false},
    {"8_8_UINT stride 3", 18, 1, 2, 3, 0, 0, false},
    {"8_UINT stride 3", 5, 1, 1, 3, 0, 0, false},
    {"32_UINT stride 6", 20, 4, 1, 6, 0, 0, false},
    {"16_16_16_16_UINT swizzled stride 16 offset 2", 69, 2, 4, 16, 2, 0, true},
    {"16_16_16_16_UINT swizzled stride 16 offset 2 soffset 2", 69, 2, 4, 16, 2, 2, true},
    {"32_32_UINT swizzled stride 16 offset 4", 62, 4, 2, 16, 4, 0, true},
}};

class GuestBlock {
public:
    GuestBlock() {
#ifdef _WIN32
        block = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, BlockBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
        block = static_cast<std::uint8_t*>(std::aligned_alloc(BlockBytes, BlockBytes));
#endif
        Require(block != nullptr, "formatted load alignment: cannot allocate guest memory");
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
    std::uint32_t* Descriptor() { return reinterpret_cast<std::uint32_t*>(block); }
    std::uint32_t* Output() { return reinterpret_cast<std::uint32_t*>(block + 4096); }
    std::uint8_t* Input() { return block + 8192; }

private:
    std::uint8_t* block = nullptr;
};

std::array<std::uint32_t, 4> RawDescriptor(const void* data, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

std::array<std::uint32_t, 4> InputDescriptor(const void* data, const Load& load) {
    auto descriptor = RawDescriptor(data, Records);
    descriptor[1] |= (load.stride << 16u) | (load.swizzled ? 0x80000000u : 0u);
    descriptor[3] = 0x10000facu | (load.format << 12u);
    return descriptor;
}

std::vector<std::uint32_t> Program(const Load& load, Path path) {
    std::vector<std::uint32_t> code{0x34020084u};
    if (path == Path::GpuDescriptor) code.insert(code.end(), {0xe0340000u, 0x80010200u, 0xbf8c3f70u, 0x7e140502u, 0x7e160503u});
    const auto operands = 0x00020200u | ((0x80u + load.soffset) << 24u);
    if (path == Path::Typed) code.insert(code.end(), {0xe8002000u | (load.format << 19u) | ((load.channels - 1u) << 16u) | load.offset, operands});
    else code.insert(code.end(), {0xe0002000u | ((load.channels - 1u) << 18u) | load.offset, operands});
    code.insert(code.end(), {0xbf8c0000u, load.channels == 1u ? 0xe0701000u : load.channels == 2u ? 0xe0741000u : 0xe0781000u, 0x80030201u, 0xbf810000u});
    return code;
}

std::uint32_t ByteAddress(const Load& load, std::uint32_t lane, std::uint32_t component) {
    const auto alignment = std::min(load.width * load.channels, 4u);
    const auto down = [&](std::uint32_t value) { return value - value % alignment; };
    if (!load.swizzled) return down(lane * load.stride + load.offset + load.soffset) + component * load.width;
    const auto offset = down(load.offset);
    const auto cell = (lane / SwizzleGroup * load.stride + offset / 4u * 4u) * SwizzleGroup + lane % SwizzleGroup * 4u + offset % 4u;
    return cell + down(load.offset % alignment + load.soffset) + component * load.width;
}

void Run(AgcDriver::VulkanDevice& device, GuestBlock& guest, const Load& load, Path path, const char* pathName) {
    const auto context = std::string("formatted load alignment: ") + load.name + " " + pathName;
    std::fill_n(guest.Output(), OutputBytes / 4u, Fill);
    const auto input = InputDescriptor(guest.Input(), load);
    std::copy(input.begin() + 2, input.end(), guest.Descriptor());
    std::array<std::uint32_t, 16> userData{};
    const auto source = RawDescriptor(guest.Descriptor(), 8u);
    const auto output = RawDescriptor(guest.Output(), OutputBytes);
    std::copy(source.begin(), source.end(), userData.begin() + 4);
    std::copy(input.begin(), input.end(), userData.begin() + 8);
    std::copy(output.begin(), output.end(), userData.begin() + 12);
    const auto code = Program(load, path);
    const std::span<const std::uint32_t> words(code);
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Lanes, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0u, {}},
        {Lanes, 0u, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(), {0u, 0u, 0u, 128u},
    };
    request.useCache = false;
    device.Dispatch(ShaderRecompiler::Recompile(request), 1u, 1u, 1u);
    device.WaitIdle();
    for (std::uint32_t lane = 0; lane < Lanes; ++lane) {
        for (std::uint32_t component = 0; component < load.channels; ++component) {
            std::uint32_t expected = 0;
            std::memcpy(&expected, guest.Input() + ByteAddress(load, lane, component), load.width);
            const auto actual = guest.Output()[lane * ResultWords + component];
            Require(actual == expected, context + " lane " + std::to_string(lane) + " component " + std::to_string(component) + " is " + std::to_string(actual) + ", expected " + std::to_string(expected));
        }
    }
}

void CheckPackedPositions(const std::uint32_t* output, const char* pathName) {
    for (std::uint32_t vertex = 0; vertex < Lanes; ++vertex) {
        for (std::uint32_t axis = 0; axis < 3u; ++axis) {
            const auto actual = output[vertex * ResultWords + axis + (vertex & 1u)];
            const auto expected = 0x0100u + vertex * 3u + axis;
            Require(actual == expected, std::string("formatted load alignment: packed position ") + pathName + " vertex " + std::to_string(vertex) + " axis " + std::to_string(axis) + " is " + std::to_string(actual) + ", expected " + std::to_string(expected));
        }
    }
}

void CheckSwizzledPairs(const std::uint32_t* output, const char* pathName) {
    constexpr std::array<std::array<std::uint32_t, 3>, 4> Rows{{{0u, 32u, 36u}, {1u, 36u, 40u}, {7u, 60u, 64u}, {8u, 160u, 164u}}};
    for (const auto& [lane, first, second] : Rows) {
        for (std::uint32_t component = 0; component < 2u; ++component) {
            const auto half = 0x0100u + (component == 0u ? first : second) / 2u;
            const auto expected = half | ((half + 1u) << 16u);
            const auto actual = output[lane * ResultWords + component];
            Require(actual == expected, std::string("formatted load alignment: swizzled pair ") + pathName + " lane " + std::to_string(lane) + " component " + std::to_string(component) + " is " + std::to_string(actual) + ", expected " + std::to_string(expected));
        }
    }
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        GuestBlock guest;
        for (std::uint32_t half = 0; half < InputBytes / 2u; ++half) {
            const auto value = static_cast<std::uint16_t>(0x0100u + half);
            std::memcpy(guest.Input() + half * 2u, &value, sizeof(value));
        }
        for (const auto& [path, pathName] : Paths) {
            for (const auto& load : Loads) {
                Run(*device, guest, load, path, pathName);
                if (&load == &Loads.front()) CheckPackedPositions(guest.Output(), pathName);
                if (&load == &Loads.back()) CheckSwizzledPairs(guest.Output(), pathName);
            }
        }
        std::puts("formatted load alignment: 14 loads through 3 paths passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
