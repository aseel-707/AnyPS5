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
        Require(block != nullptr, "storage digest copy: cannot allocate the guest block");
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

bool Case(AgcDriver::VulkanDevice& device, bool imported) {
    const auto bytes = SurfaceBytes();
    GuestBlock block(bytes, false);
    auto resource = Surface(AddressOf(block.Data()));
    std::memset(block.Data(), Sentinel, bytes);
    AgcDriver::GuestMemory::CollectWrites(resource.baseAddress, bytes);
    AgcDriver::GuestMemory::BumpCollectEpoch();
    if (AgcDriver::GuestMemory::Watched(resource.baseAddress, bytes)) {
        std::printf("storage digest copy: every guest block is write-watched on this host; skipped\n");
        return false;
    }

    auto context = device.graphicsContext();
    TextureDetiler detiler(context);
    context.detiler = &detiler;
    const bool hasImport = AgcDriver::Graphics::HostImportFor(context, resource.baseAddress, bytes) != nullptr;
    Require(imported || !hasImport, "storage digest copy: the guest block was imported although imports are off");
    if (imported && !hasImport) {
        std::printf("storage digest copy: the guest block cannot be imported on this device; skipped\n");
        return false;
    }
    const auto texture = StorageTexture::Create(context, detiler, resource, 0);
    Require(texture->TrackedUnits() > 2, "storage digest copy: the fixture has fewer than three 64 KiB units");
    const auto digestBytes = bytes / AgcDriver::GuestMemory::DigestPageBytes * sizeof(std::uint64_t);
    const auto held = [&](const char* when) {
        Require(texture->GuestCopyCapacity() == bytes, std::string("storage digest copy: no baseline covers the surface ") + when);
        Require(texture->GuestCopyHeldBytes() == digestBytes, std::string("storage digest copy: ") + std::to_string(texture->GuestCopyHeldBytes()) + " bytes are held " + when + ", not " + std::to_string(digestBytes));
    };
    const auto fill = [&](std::uint32_t value) {
        const std::array<std::uint32_t, 4> pattern{value, value, value, value};
        const char* refusal = nullptr;
        Require(texture->FillClear(pattern, StorageTexture::WholeImage, refusal), "storage digest copy: the image could not be cleared");
    };
    const auto flush = [&] {
        Require(StorageTexture::FlushPending(resource.baseAddress, bytes, nullptr, "test"), "storage digest copy: the cleared image was not listed by its flush");
        device.WaitIdle();
    };
    held("after the upload");
    auto* words = reinterpret_cast<std::uint32_t*>(block.Data());
    const auto count = bytes / sizeof(std::uint32_t);
    fill(HalfBits);
    flush();
    Require(std::all_of(words, words + count, [](std::uint32_t word) { return word == HalfBits; }), "storage digest copy: the first store did not reach guest memory");
    held("after the first store");

    fill(HalfBits + 1);
    constexpr std::size_t unitWords = UnitBytes / sizeof(std::uint32_t);
    constexpr std::size_t written = unitWords + 5;
    constexpr std::uint32_t cpuValue = 0x40490fdbu;
    words[written] = cpuValue;
    flush();
    for (std::size_t index = 0; index < count; ++index) {
        const auto expected = index == written ? cpuValue : index / unitWords == 1 ? HalfBits : HalfBits + 1;
        if (words[index] != expected) throw std::runtime_error("storage digest copy: word " + std::to_string(index) + " holds " + std::to_string(words[index]) + ", not " + std::to_string(expected) + ", after a store over a CPU write outside the write watch");
    }

    fill(HalfBits + 2);
    flush();
    Require(std::all_of(words, words + count, [](std::uint32_t word) { return word == HalfBits + 2; }), "storage digest copy: the last store did not reach guest memory");
    held("after the last store");
    std::printf("storage digest copy: %s case passed (%zu bytes, %zu held)\n", imported ? "imported" : "CPU store", bytes, digestBytes);
    return true;
}

}

int main(int argc, char** argv) {
    const bool imported = argc < 2 || std::strcmp(argv[1], "cpu") != 0;
    if (!imported) {
#ifdef _WIN32
        _putenv_s("APS5_NO_HOST_IMPORT", "1");
#else
        setenv("APS5_NO_HOST_IMPORT", "1", 1);
#endif
    }
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device || !Case(*device, imported)) return VulkanTestSkipped;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
