#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestTextureResource.hpp"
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
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::DescribeSurface;
using AgcDriver::Graphics::GuestTextureResource;
using AgcDriver::Graphics::Require;
using AgcDriver::Graphics::StorageTexture;
using AgcDriver::Graphics::TextureDetiler;
using AgcDriver::Graphics::TextureDimension;
using AgcDriver::Graphics::TextureTileMode;

constexpr std::uint32_t Width = 512;
constexpr std::uint32_t Height = 512;
constexpr std::uint32_t Format32Float = 22;
constexpr std::size_t UnitBytes = 65536;
constexpr std::uint8_t Sentinel = 0x3c;
constexpr std::uint32_t HalfBits = 0x3f000000u;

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
        Require(block != nullptr, "storage save release: cannot allocate the guest block");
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

bool Case(AgcDriver::VulkanDevice& device, bool observed) {
    const std::string what = observed ? "observed store" : "store outside the write watch";
    const auto bytes = SurfaceBytes();
    GuestBlock block(bytes, observed);
    auto resource = Surface(AddressOf(block.Data()));
    std::memset(block.Data(), Sentinel, bytes);
    AgcDriver::GuestMemory::CollectWrites(resource.baseAddress, bytes);
    AgcDriver::GuestMemory::BumpCollectEpoch();
    if (!observed && AgcDriver::GuestMemory::Watched(resource.baseAddress, bytes)) {
        std::printf("storage save release: every guest block is write-watched on this host; the %s case is skipped\n", what.c_str());
        return false;
    }

    auto context = device.graphicsContext();
    TextureDetiler detiler(context);
    context.detiler = &detiler;
    if (AgcDriver::Graphics::HostImportFor(context, resource.baseAddress, bytes) == nullptr) {
        std::printf("storage save release: the guest block cannot be imported on this device; skipped\n");
        return false;
    }
    const auto texture = StorageTexture::Create(context, detiler, resource, 0);
    std::vector<std::byte> seen(bytes);
    if (observed) {
        texture->SetWriteBackObserver([&seen, base = resource.baseAddress](std::uint64_t address, std::span<const std::byte> stored) {
            Require(address >= base && address - base <= seen.size() && stored.size() <= seen.size() - (address - base), "storage save release: an observed range lies outside the surface");
            std::ranges::copy(stored, seen.begin() + static_cast<std::ptrdiff_t>(address - base));
        });
    }
    for (std::uint32_t pass = 0; pass < 2; ++pass) {
        const auto value = HalfBits + pass;
        const std::array<std::uint32_t, 4> pattern{value, value, value, value};
        const char* refusal = nullptr;
        Require(texture->FillClear(pattern, StorageTexture::WholeImage, refusal), "storage save release: the image could not be cleared");
        Require(StorageTexture::FlushPending(resource.baseAddress, bytes, nullptr, "test"), "storage save release: the cleared image was not listed by its flush");
        device.WaitIdle();
        Require(texture->AwaitWriteBackSnapshot(), "storage save release: the observed store did not finish");
        Require(!texture->HoldsSaveBuffer(), "storage save release: " + what + ": the image still holds its save buffer after pass " + std::to_string(pass));
        const auto* words = reinterpret_cast<const std::uint32_t*>(block.Data());
        Require(std::all_of(words, words + bytes / sizeof(std::uint32_t), [&](std::uint32_t word) { return word == value; }), "storage save release: " + what + ": the store did not reach guest memory");
        if (observed) Require(std::memcmp(seen.data(), block.Data(), bytes) == 0, "storage save release: the observer did not see the stored bytes");
        else Require(texture->GuestCopyCapacity() == bytes, "storage save release: the stored bytes were not saved for the next comparison");
    }
    std::printf("storage save release: %s case passed (%zu bytes)\n", what.c_str(), bytes);
    return true;
}

}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const bool observed = Case(*device, true);
        const bool unwatched = Case(*device, false);
        if (!observed && !unwatched) return VulkanTestSkipped;
        std::printf("storage save release tests passed\n");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
