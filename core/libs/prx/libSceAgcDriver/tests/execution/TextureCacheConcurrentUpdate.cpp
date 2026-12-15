#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ShaderResources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "VulkanTestDevice.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using AgcDriver::Graphics::CachedSampledTexture;
using AgcDriver::Graphics::ClearCachedTextures;
using AgcDriver::Graphics::Require;
using AgcDriver::Graphics::SampledFromStorageForTest;
using AgcDriver::Graphics::Texture;
using AgcDriver::Graphics::TextureCacheUsage;

constexpr std::uint32_t Side = 64u;
constexpr std::uint32_t Format32UInt = 20u;
constexpr std::uint32_t TileR64KBX = 0x1bu;
constexpr std::uint32_t Type2D = 9u;
constexpr std::size_t Alignment = 65536u;
constexpr std::size_t SurfaceBytes = std::size_t{Side} * Side * 4u;
constexpr std::size_t SurfaceStride = Alignment;

std::array<std::uint32_t, 8> TextureDescriptor(std::uint64_t address) {
    return {
        static_cast<std::uint32_t>(address >> 8u),
        static_cast<std::uint32_t>((address >> 40u) & 0xffu) | (Format32UInt << 20u) | (((Side - 1u) & 3u) << 30u),
        ((Side - 1u) >> 2u) | ((Side - 1u) << 14u),
        0xfacu | (TileR64KBX << 20u) | (Type2D << 28u),
        0u,
        0u,
        0u,
        0u,
    };
}

struct RendezvousState {
    std::mutex mutex;
    std::condition_variable cv;
    void (*previousHook)(std::uint64_t, std::size_t) = nullptr;
    std::uint64_t targetA = 0;
    std::uint64_t targetB = 0;
    std::size_t expected = 0;
    std::size_t arrived = 0;
    bool active = false;
    bool released = false;
    bool timedOut = false;
    bool pauseSingle = false;
    bool singleEntered = false;
    bool singleRelease = false;
};

RendezvousState& Rendezvous() {
    static RendezvousState state;
    return state;
}

void TestFlushHook(std::uint64_t address, std::size_t bytes) {
    auto& state = Rendezvous();
    void (*previous)(std::uint64_t, std::size_t) = nullptr;
    {
        std::unique_lock lock(state.mutex);
        previous = state.previousHook;
        const bool matches = (state.targetA != 0 && address == state.targetA) || (state.targetB != 0 && address == state.targetB);
        if (state.active && matches) {
            ++state.arrived;
            if (state.arrived >= state.expected) {
                state.released = true;
                state.cv.notify_all();
            } else {
                const bool ok = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.released; });
                if (!ok) {
                    state.timedOut = true;
                    state.released = true;
                    state.cv.notify_all();
                }
            }
        } else if (state.pauseSingle && state.targetA != 0 && address == state.targetA) {
            state.singleEntered = true;
            state.cv.notify_all();
            const bool ok = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleRelease; });
            if (!ok) state.timedOut = true;
        }
    }
    if (previous != nullptr) previous(address, bytes);
}

class FlushHookScope {
public:
    FlushHookScope() {
        auto& state = Rendezvous();
        std::lock_guard lock(state.mutex);
        state.previousHook = AgcDriver::GuestMemory::CurrentFlushHook();
        AgcDriver::GuestMemory::SetFlushHook(&TestFlushHook);
    }

    ~FlushHookScope() {
        auto& state = Rendezvous();
        void (*previous)(std::uint64_t, std::size_t) = nullptr;
        {
            std::lock_guard lock(state.mutex);
            state.active = false;
            state.pauseSingle = false;
            state.released = true;
            state.singleRelease = true;
            state.cv.notify_all();
            previous = state.previousHook;
            state.previousHook = nullptr;
        }
        AgcDriver::GuestMemory::SetFlushHook(previous);
    }

    FlushHookScope(const FlushHookScope&) = delete;
    FlushHookScope& operator=(const FlushHookScope&) = delete;
};

class SampledFromStorageScope {
public:
    SampledFromStorageScope() { SampledFromStorageForTest(false); }
    ~SampledFromStorageScope() { SampledFromStorageForTest(true); }
    SampledFromStorageScope(const SampledFromStorageScope&) = delete;
    SampledFromStorageScope& operator=(const SampledFromStorageScope&) = delete;
};

void ArmRendezvous(std::uint64_t targetA, std::uint64_t targetB, std::size_t expected) {
    auto& state = Rendezvous();
    std::lock_guard lock(state.mutex);
    state.targetA = targetA;
    state.targetB = targetB;
    state.expected = expected;
    state.arrived = 0;
    state.active = true;
    state.released = false;
    state.timedOut = false;
    state.pauseSingle = false;
    state.singleEntered = false;
    state.singleRelease = false;
}

void CheckRendezvous(const char* phase) {
    auto& state = Rendezvous();
    std::lock_guard lock(state.mutex);
    const bool timedOut = state.timedOut;
    const std::size_t arrived = state.arrived;
    const std::size_t expected = state.expected;
    state.active = false;
    Require(!timedOut && arrived >= expected, std::string(phase) + ": threads did not enter texture update concurrently (arrived " + std::to_string(arrived) + " of " + std::to_string(expected) + ")");
}

void FillSurface(void* address, std::uint32_t pattern) {
    auto* words = static_cast<std::uint32_t*>(address);
    for (std::size_t i = 0; i < SurfaceBytes / sizeof(std::uint32_t); ++i) words[i] = pattern ^ static_cast<std::uint32_t>(i);
}

}

int main() {
    try {
#ifdef _WIN32
        _putenv_s("APS5_SYNC_TEXTURE_UPLOAD", "1");
#else
        setenv("APS5_SYNC_TEXTURE_UPLOAD", "1", 1);
#endif
        const auto deviceA = OpenVulkanTestDevice();
        if (!deviceA) return VulkanTestSkipped;
        const auto deviceB = OpenVulkanTestDevice();
        if (!deviceB) return VulkanTestSkipped;

        const auto contextA = AgcDriver::VulkanDeviceTestAccess::ContextOf(*deviceA);
        const auto contextB = AgcDriver::VulkanDeviceTestAccess::ContextOf(*deviceB);

        std::vector<std::uint8_t> backing(SurfaceStride * 2u + Alignment, 0u);
        const auto alignedBase = (reinterpret_cast<std::uintptr_t>(backing.data()) + Alignment - 1u) & ~std::uintptr_t{Alignment - 1u};
        auto* surfaceA = reinterpret_cast<void*>(alignedBase);
        auto* surfaceB = reinterpret_cast<void*>(alignedBase + SurfaceStride);
        const auto addressA = static_cast<std::uint64_t>(alignedBase);
        const auto addressB = static_cast<std::uint64_t>(alignedBase + SurfaceStride);

        {
            GuestAllocations::Mutation mutation;
            mutation.Add(surfaceA, SurfaceStride * 2u, true, true, true);
        }

        struct Cleanup {
            VkDevice devA;
            VkDevice devB;
            void* base;
            ~Cleanup() {
                ClearCachedTextures(devA);
                ClearCachedTextures(devB);
                GuestAllocations::Mutation mutation;
                mutation.Remove(base);
            }
        } cleanup{contextA.device, contextB.device, surfaceA};

        SampledFromStorageScope noStorage;
        FlushHookScope hookScope;

        const auto wordsA = TextureDescriptor(addressA);
        const auto wordsB = TextureDescriptor(addressB);

        FillSurface(surfaceA, 0x11110001u);
        FillSurface(surfaceB, 0x22220002u);

        ClearCachedTextures(contextA.device);
        ClearCachedTextures(contextB.device);

        ArmRendezvous(addressA, addressB, 2u);
        std::shared_ptr<Texture> firstA;
        std::shared_ptr<Texture> firstB;
        std::exception_ptr errorA;
        std::exception_ptr errorB;
        {
            std::thread threadA([&] {
                try {
                    firstA = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            std::thread threadB([&] {
                try {
                    firstB = CachedSampledTexture(contextB, wordsB);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            threadA.join();
            threadB.join();
        }
        if (errorA) std::rethrow_exception(errorA);
        if (errorB) std::rethrow_exception(errorB);
        CheckRendezvous("initial concurrent update");
        Require(firstA != nullptr && firstB != nullptr, "concurrent initial texture updates returned null");
        Require(firstA != firstB, "distinct texture updates returned the same texture object");
        Require(TextureCacheUsage().sampledEntries >= 2u, "both updated textures were not cached");

        FillSurface(surfaceA, 0x33330003u);
        FillSurface(surfaceB, 0x44440004u);

        ArmRendezvous(addressA, addressB, 2u);
        std::shared_ptr<Texture> secondA;
        std::shared_ptr<Texture> secondB;
        errorA = nullptr;
        errorB = nullptr;
        {
            std::thread threadA([&] {
                try {
                    secondA = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            std::thread threadB([&] {
                try {
                    secondB = CachedSampledTexture(contextB, wordsB);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            threadA.join();
            threadB.join();
        }
        if (errorA) std::rethrow_exception(errorA);
        if (errorB) std::rethrow_exception(errorB);
        CheckRendezvous("stale concurrent update");
        Require(secondA != nullptr && secondB != nullptr, "concurrent stale texture updates returned null");
        Require(secondA != firstA && secondB != firstB, "mutated guest surfaces reused stale textures");

        FillSurface(surfaceA, 0x33330003u);
        ArmRendezvous(addressA, 0, 2u);
        std::shared_ptr<Texture> compare1;
        std::shared_ptr<Texture> compare2;
        errorA = nullptr;
        errorB = nullptr;
        {
            std::thread thread1([&] {
                try {
                    compare1 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            std::thread thread2([&] {
                try {
                    compare2 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            thread1.join();
            thread2.join();
        }
        if (errorA) std::rethrow_exception(errorA);
        if (errorB) std::rethrow_exception(errorB);
        CheckRendezvous("concurrent same-texture compare");
        Require(compare1 == secondA && compare2 == secondA, "concurrent identical-byte compares did not reuse the cached texture");

        ClearCachedTextures(contextA.device);
        {
            auto& state = Rendezvous();
            std::lock_guard lock(state.mutex);
            state.targetA = addressA;
            state.targetB = 0;
            state.active = false;
            state.pauseSingle = true;
            state.singleEntered = false;
            state.singleRelease = false;
            state.timedOut = false;
        }
        std::shared_ptr<Texture> clearedUpdate;
        errorA = nullptr;
        std::thread updater([&] {
            try {
                clearedUpdate = CachedSampledTexture(contextA, wordsA);
            } catch (...) {
                errorA = std::current_exception();
            }
        });
        {
            auto& state = Rendezvous();
            std::unique_lock lock(state.mutex);
            const bool entered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
            Require(entered, "updater thread did not reach readSnapshot");
        }
        const auto usageWhileUpdating = TextureCacheUsage();
        static_cast<void>(usageWhileUpdating);
        ClearCachedTextures(contextB.device);
        {
            auto& state = Rendezvous();
            std::lock_guard lock(state.mutex);
            state.singleRelease = true;
            state.cv.notify_all();
        }
        updater.join();
        if (errorA) std::rethrow_exception(errorA);
        {
            auto& state = Rendezvous();
            std::lock_guard lock(state.mutex);
            state.pauseSingle = false;
            Require(!state.timedOut, "cache operations blocked while another thread updated a texture");
        }
        Require(clearedUpdate != nullptr, "texture update during concurrent cache operation returned null");

        ClearCachedTextures(contextA.device);
        ClearCachedTextures(contextB.device);
        FillSurface(surfaceA, 0x55550005u);
        ArmRendezvous(addressA, 0, 2u);
        std::shared_ptr<Texture> sameKey1;
        std::shared_ptr<Texture> sameKey2;
        errorA = nullptr;
        errorB = nullptr;
        {
            std::thread thread1([&] {
                try {
                    sameKey1 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            std::thread thread2([&] {
                try {
                    sameKey2 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            thread1.join();
            thread2.join();
        }
        if (errorA) std::rethrow_exception(errorA);
        if (errorB) std::rethrow_exception(errorB);
        CheckRendezvous("concurrent same-key build");
        Require(sameKey1 != nullptr && sameKey2 != nullptr, "concurrent same-key build returned null");
        Require(sameKey1 != sameKey2, "concurrent same-key build did not build distinct textures");
        Require(sameKey1->View() != VK_NULL_HANDLE && sameKey2->View() != VK_NULL_HANDLE, "evicted texture from concurrent same-key build lost its Vulkan view");
        Require(sameKey1->Released() != sameKey2->Released(), "concurrent same-key build did not mark exactly the evicted texture as released");
        Require(TextureCacheUsage().sampledEntries == 1u, "concurrent same-key build left duplicate cache entries");

        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
