#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestTextureResource.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RuntimeSwitches.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "VulkanTestDevice.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::DescribeSurface;
using AgcDriver::Graphics::GuestTextureResource;
using AgcDriver::Graphics::Require;
using AgcDriver::Graphics::RuntimeSwitch;
using AgcDriver::Graphics::StorageTexture;
using AgcDriver::Graphics::TextureDetiler;
using AgcDriver::Graphics::TextureDimension;
using AgcDriver::Graphics::TextureTileMode;

constexpr std::uint32_t Width = 1024;
constexpr std::uint32_t Height = 1024;
constexpr std::uint32_t Format32Float = 22;
constexpr std::size_t UnitBytes = 65536;
constexpr std::uint32_t FirstBits = 0x3f000000u;
constexpr std::uint32_t RewrittenBits = 0x3e000000u;

std::uint64_t AddressOf(const void* data) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
}

class GuestBlock {
public:
    GuestBlock(std::size_t bytes, bool watched) : bytes(bytes), watched(watched) {
#ifdef _WIN32
        block = static_cast<std::uint8_t*>(GuestArena::GuestArenaAllocate_nid_postfix(bytes, UnitBytes));
        if (block != nullptr) GuestArena::GuestArenaCommit_nid_postfix(block, bytes, PAGE_READWRITE, bytes);
#else
        void* mapped = mmap(nullptr, bytes + UnitBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapped != MAP_FAILED) {
            const auto begin = reinterpret_cast<std::uintptr_t>(mapped);
            const auto aligned = (begin + UnitBytes - 1) & ~(static_cast<std::uintptr_t>(UnitBytes) - 1);
            if (aligned != begin) munmap(mapped, aligned - begin);
            if (aligned + bytes != begin + bytes + UnitBytes) munmap(reinterpret_cast<void*>(aligned + bytes), begin + UnitBytes - aligned);
            block = reinterpret_cast<std::uint8_t*>(aligned);
            if (watched && AgcDriver::GuestMemory::WriteWatched()) GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(block, bytes);
        }
#endif
        Require(block != nullptr, "storage save compact: cannot allocate the guest block");
        GuestAllocations::Mutation().Add(block, bytes, true, true, true);
    }

    ~GuestBlock() {
        GuestAllocations::Mutation().Remove(block);
#ifdef _WIN32
        GuestArena::GuestArenaReset_nid_postfix(block, bytes);
        GuestArena::GuestArenaRelease_nid_postfix(block, bytes);
#else
        munmap(block, bytes);
        if (watched && AgcDriver::GuestMemory::WriteWatched()) GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(block, bytes);
#endif
    }

    GuestBlock(const GuestBlock&) = delete;
    GuestBlock& operator=(const GuestBlock&) = delete;

    std::uint8_t* Data() { return block; }

private:
    std::uint8_t* block = nullptr;
    std::size_t bytes = 0;
    bool watched = false;
};

GuestTextureResource Surface(std::uint64_t address) {
    GuestTextureResource resource{};
    resource.baseAddress = address;
    resource.width = Width;
    resource.height = Height;
    resource.mipCount = 1;
    resource.tileMode = TextureTileMode::kStandard64KB;
    resource.dimension = TextureDimension::k2D;
    resource.format = Format32Float;
    resource.dstSelX = 4;
    resource.dstSelY = 5;
    resource.dstSelZ = 6;
    resource.dstSelW = 7;
    return resource;
}

std::size_t SurfaceBytes() {
    return static_cast<std::size_t>(DescribeSurface(Surface(0)).guestBytes);
}

struct SwitchScope {
    explicit SwitchScope(bool set) : previous(AgcDriver::Graphics::RuntimeSwitches::Set(RuntimeSwitch::CompactWriteBackSaves)) {
        AgcDriver::Graphics::RuntimeSwitches::Assign(RuntimeSwitch::CompactWriteBackSaves, set);
    }
    ~SwitchScope() { AgcDriver::Graphics::RuntimeSwitches::Assign(RuntimeSwitch::CompactWriteBackSaves, previous); }
    SwitchScope(const SwitchScope&) = delete;
    SwitchScope& operator=(const SwitchScope&) = delete;
    bool previous;
};

bool Case(AgcDriver::VulkanDevice& device, bool compact) {
    const SwitchScope scope(compact);
    const std::string what = compact ? "compact" : "whole-image";
    const auto bytes = SurfaceBytes();
    Require(bytes == Width * Height * sizeof(std::uint32_t) && bytes / UnitBytes == 64, "storage save compact: the surface is not 64 units");
    GuestBlock block(bytes, true);
    const auto resource = Surface(AddressOf(block.Data()));
    auto* words = reinterpret_cast<std::uint32_t*>(block.Data());
    for (std::size_t index = 0; index < bytes / sizeof(std::uint32_t); ++index) words[index] = FirstBits + static_cast<std::uint32_t>(index);
    AgcDriver::GuestMemory::CollectWrites(resource.baseAddress, bytes);
    AgcDriver::GuestMemory::BumpCollectEpoch();

    auto context = device.graphicsContext();
    TextureDetiler detiler(context);
    context.detiler = &detiler;
    if (AgcDriver::Graphics::HostImportFor(context, resource.baseAddress, bytes) == nullptr) {
        std::printf("storage save compact: the guest block cannot be imported on this device; skipped\n");
        return false;
    }
    const auto texture = StorageTexture::Create(context, detiler, resource, 0);
    device.WaitIdle();
    std::vector<std::byte> seen(bytes);
    texture->SetWriteBackObserver([&seen, base = resource.baseAddress](std::uint64_t address, std::span<const std::byte> stored) {
        Require(address >= base && address - base <= seen.size() && stored.size() <= seen.size() - (address - base), "storage save compact: an observed range lies outside the surface");
        std::ranges::copy(stored, seen.begin() + static_cast<std::ptrdiff_t>(address - base));
    });
    const auto store = [&](std::size_t first, std::size_t count) {
        std::ranges::fill(seen, std::byte{});
        Require(StorageTexture::FlushPending(resource.baseAddress + first * UnitBytes, count * UnitBytes, nullptr, "test"), "storage save compact: the pending units were not listed by their flush");
        device.WaitIdle();
        Require(texture->AwaitWriteBackSnapshot(), "storage save compact: the observed store did not finish");
    };
    const auto expect = [&](const std::vector<std::size_t>& units, const char* step) {
        for (std::size_t unit = 0; unit < bytes / UnitBytes; ++unit) {
            const auto observed = std::span(seen).subspan(unit * UnitBytes, UnitBytes);
            const bool stored = std::ranges::find(units, unit) != units.end();
            const bool matches = stored ? std::memcmp(observed.data(), block.Data() + unit * UnitBytes, UnitBytes) == 0 : std::ranges::all_of(observed, [](std::byte byte) { return byte == std::byte{}; });
            Require(matches, "storage save compact: " + what + ": " + step + ": the observer saw wrong bytes for unit " + std::to_string(unit));
        }
        const auto size = compact ? units.size() * UnitBytes : bytes;
        Require(texture->SaveBufferBytes() == size, "storage save compact: " + what + ": " + step + ": the save buffer holds " + std::to_string(texture->SaveBufferBytes()) + " bytes instead of " + std::to_string(size));
    };

    texture->MarkWholeWritten();
    store(5, 2);
    expect({5, 6}, "one range");

    texture->MarkWholeWritten();
    for (std::size_t index = 0; index < UnitBytes / sizeof(std::uint32_t); ++index) words[22 * UnitBytes / sizeof(std::uint32_t) + index] = RewrittenBits + static_cast<std::uint32_t>(index);
    store(20, 5);
    expect({20, 21, 23, 24}, "two ranges around a unit the CPU rewrote");
    for (std::size_t index = 0; index < bytes / sizeof(std::uint32_t); ++index) {
        const bool rewritten = index / (UnitBytes / sizeof(std::uint32_t)) == 22;
        const auto expected = rewritten ? RewrittenBits + static_cast<std::uint32_t>(index % (UnitBytes / sizeof(std::uint32_t))) : FirstBits + static_cast<std::uint32_t>(index);
        Require(words[index] == expected, "storage save compact: " + what + ": a store left wrong guest bytes at word " + std::to_string(index));
    }
    std::printf("storage save compact: %s case passed (%zu bytes)\n", what.c_str(), bytes);
    return true;
}

}

int main() {
    try {
        if (!AgcDriver::GuestMemory::WriteWatched()) {
            std::puts("skipped, guest memory has no write watch");
            return VulkanTestSkipped;
        }
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        if (!Case(*device, false) || !Case(*device, true)) return VulkanTestSkipped;
        std::printf("storage save compact tests passed\n");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
