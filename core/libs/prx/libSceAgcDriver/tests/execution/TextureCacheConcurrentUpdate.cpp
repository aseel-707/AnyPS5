#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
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
using AgcDriver::Graphics::CachedStorageSurface;
using AgcDriver::Graphics::ClearCachedTextures;
using AgcDriver::Graphics::FlushCachedTextures;
using AgcDriver::Graphics::GuestTextureResource;
using AgcDriver::Graphics::OverrideCacheBudgetForTest;
using AgcDriver::Graphics::ReleaseTextureCaches;
using AgcDriver::Graphics::RepeatStorageSurface;
using AgcDriver::Graphics::Require;
using AgcDriver::Graphics::SampledFromStorageForTest;
using AgcDriver::Graphics::SetStorageHitHookForTest;
using AgcDriver::Graphics::StorageImageCached;
using AgcDriver::Graphics::StorageTexture;
using AgcDriver::Graphics::Texture;
using AgcDriver::Graphics::TextureCacheUsage;
using AgcDriver::Graphics::TextureDimension;
using AgcDriver::Graphics::TextureTileMode;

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

GuestTextureResource StorageResource(std::uint64_t address, std::uint64_t dccAddress, bool dccPipeAligned = false) {
    GuestTextureResource resource{};
    resource.baseAddress = address;
    resource.width = Side;
    resource.height = Side;
    resource.depthOrLastArray = 0;
    resource.mipCount = 1;
    resource.tileMode = TextureTileMode::kR64KBX;
    resource.dimension = TextureDimension::k2D;
    resource.format = Format32UInt;
    resource.dccAddress = dccAddress;
    resource.dccPipeAligned = dccPipeAligned;
    return resource;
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
    bool pausePublish = false;
    bool publishObserved = false;
    bool publishEntered = false;
    bool publishRelease = false;
    bool pauseLookup = false;
    bool lookupEntered = false;
    bool lookupRelease = false;
    bool reclaimOnFlush = false;
    bool reclaimRan = false;
    std::thread::id countedThread{};
    std::size_t countedHits = 0;
};

RendezvousState& Rendezvous() {
    static RendezvousState state;
    return state;
}

void TestFlushHook(std::uint64_t address, std::size_t bytes) {
    auto& state = Rendezvous();
    void (*previous)(std::uint64_t, std::size_t) = nullptr;
    bool runReclaim = false;
    {
        std::unique_lock lock(state.mutex);
        previous = state.previousHook;
        const bool matches = (state.targetA != 0 && address == state.targetA) || (state.targetB != 0 && address == state.targetB);
        if (matches && state.countedThread != std::thread::id{} && std::this_thread::get_id() == state.countedThread) {
            ++state.countedHits;
        }
        if (state.reclaimOnFlush && state.targetA != 0 && address == state.targetA) {
            state.reclaimOnFlush = false;
            runReclaim = true;
        }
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
    if (runReclaim) {
        static_cast<void>(ReleaseTextureCaches(1ull << 30u, true));
        std::lock_guard lock(state.mutex);
        state.reclaimRan = true;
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

void TestPublishHook() {
    auto& state = Rendezvous();
    std::unique_lock lock(state.mutex);
    state.publishObserved = true;
    state.cv.notify_all();
    if (!state.pausePublish) return;
    state.pausePublish = false;
    state.publishEntered = true;
    state.cv.notify_all();
    const bool ok = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.publishRelease; });
    if (!ok) state.timedOut = true;
}

class PublishHookScope {
public:
    PublishHookScope() { StorageTexture::SetPublishHookForTest(&TestPublishHook); }

    ~PublishHookScope() {
        {
            auto& state = Rendezvous();
            std::lock_guard lock(state.mutex);
            state.pausePublish = false;
            state.publishRelease = true;
            state.cv.notify_all();
        }
        StorageTexture::SetPublishHookForTest(nullptr);
    }

    PublishHookScope(const PublishHookScope&) = delete;
    PublishHookScope& operator=(const PublishHookScope&) = delete;
};

void TestStorageHitHook() {
    auto& state = Rendezvous();
    std::unique_lock lock(state.mutex);
    if (!state.pauseLookup) return;
    state.pauseLookup = false;
    state.lookupEntered = true;
    state.cv.notify_all();
    const bool ok = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.lookupRelease; });
    if (!ok) state.timedOut = true;
}

class StorageHitHookScope {
public:
    StorageHitHookScope() { SetStorageHitHookForTest(&TestStorageHitHook); }

    ~StorageHitHookScope() {
        {
            auto& state = Rendezvous();
            std::lock_guard lock(state.mutex);
            state.pauseLookup = false;
            state.lookupRelease = true;
            state.cv.notify_all();
        }
        SetStorageHitHookForTest(nullptr);
    }

    StorageHitHookScope(const StorageHitHookScope&) = delete;
    StorageHitHookScope& operator=(const StorageHitHookScope&) = delete;
};

void ReleaseAllHooks() {
    auto& state = Rendezvous();
    std::lock_guard lock(state.mutex);
    state.active = false;
    state.released = true;
    state.pauseSingle = false;
    state.singleRelease = true;
    state.pausePublish = false;
    state.publishRelease = true;
    state.pauseLookup = false;
    state.lookupRelease = true;
    state.cv.notify_all();
}

class ScopedWorker {
public:
    ScopedWorker() = default;
    template <typename Fn>
    explicit ScopedWorker(Fn&& fn) : thread(std::forward<Fn>(fn)) {}

    ~ScopedWorker() {
        if (thread.joinable()) {
            ReleaseAllHooks();
            thread.join();
        }
    }

    void Join() {
        if (thread.joinable()) thread.join();
    }

    ScopedWorker(const ScopedWorker&) = delete;
    ScopedWorker& operator=(const ScopedWorker&) = delete;

private:
    std::thread thread;
};

class SampledFromStorageScope {
public:
    SampledFromStorageScope() { SampledFromStorageForTest(false); }
    ~SampledFromStorageScope() { SampledFromStorageForTest(true); }
    SampledFromStorageScope(const SampledFromStorageScope&) = delete;
    SampledFromStorageScope& operator=(const SampledFromStorageScope&) = delete;
};

class BudgetOverrideScope {
public:
    explicit BudgetOverrideScope(std::uint64_t bytes) { OverrideCacheBudgetForTest(bytes); }
    ~BudgetOverrideScope() { OverrideCacheBudgetForTest(0); }
    BudgetOverrideScope(const BudgetOverrideScope&) = delete;
    BudgetOverrideScope& operator=(const BudgetOverrideScope&) = delete;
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
        std::vector<std::uint8_t> backing(SurfaceStride * 3u + Alignment, 0u);
        const auto alignedBase = (reinterpret_cast<std::uintptr_t>(backing.data()) + Alignment - 1u) & ~std::uintptr_t{Alignment - 1u};
        auto* surfaceA = reinterpret_cast<void*>(alignedBase);
        auto* surfaceB = reinterpret_cast<void*>(alignedBase + SurfaceStride);
        auto* dccRegion = reinterpret_cast<std::uint8_t*>(alignedBase + SurfaceStride * 2u);
        std::memset(dccRegion, 0xff, SurfaceStride);
        const auto addressA = static_cast<std::uint64_t>(alignedBase);
        const auto addressB = static_cast<std::uint64_t>(alignedBase + SurfaceStride);
        const auto dccAddressA = static_cast<std::uint64_t>(alignedBase + SurfaceStride * 2u);

        {
            GuestAllocations::Mutation mutation;
            mutation.Add(surfaceA, SurfaceStride * 3u, true, true, true);
        }

        struct AllocationCleanup {
            void* base;
            ~AllocationCleanup() {
                GuestAllocations::Mutation mutation;
                mutation.Remove(base);
            }
        } allocationCleanup{surfaceA};

        SampledFromStorageScope noStorage;

        {
            const auto deviceA = OpenVulkanTestDevice();
            if (!deviceA) return VulkanTestSkipped;
            const auto deviceB = OpenVulkanTestDevice();
            if (!deviceB) return VulkanTestSkipped;

            const auto contextA = AgcDriver::VulkanDeviceTestAccess::ContextOf(*deviceA);
            const auto contextB = AgcDriver::VulkanDeviceTestAccess::ContextOf(*deviceB);

            struct Cleanup {
                VkDevice devA;
                VkDevice devB;
                ~Cleanup() {
                    ClearCachedTextures(devA);
                    ClearCachedTextures(devB);
                }
            } cleanup{contextA.device, contextB.device};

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
            ScopedWorker threadA([&] {
                try {
                    firstA = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            ScopedWorker threadB([&] {
                try {
                    firstB = CachedSampledTexture(contextB, wordsB);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            threadA.Join();
            threadB.Join();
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
            ScopedWorker threadA([&] {
                try {
                    secondA = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            ScopedWorker threadB([&] {
                try {
                    secondB = CachedSampledTexture(contextB, wordsB);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            threadA.Join();
            threadB.Join();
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
            ScopedWorker thread1([&] {
                try {
                    compare1 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            ScopedWorker thread2([&] {
                try {
                    compare2 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            thread1.Join();
            thread2.Join();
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
        bool updaterEntered = false;
        {
            ScopedWorker updater([&] {
                try {
                    clearedUpdate = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            {
                auto& state = Rendezvous();
                std::unique_lock lock(state.mutex);
                updaterEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
            }
            if (updaterEntered) {
                const auto usageWhileUpdating = TextureCacheUsage();
                static_cast<void>(usageWhileUpdating);
                ClearCachedTextures(contextB.device);
            }
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.singleRelease = true;
                state.cv.notify_all();
            }
            updater.Join();
        }
        if (errorA) std::rethrow_exception(errorA);
        Require(updaterEntered, "updater thread did not reach readSnapshot");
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
            ScopedWorker thread1([&] {
                try {
                    sameKey1 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorA = std::current_exception();
                }
            });
            ScopedWorker thread2([&] {
                try {
                    sameKey2 = CachedSampledTexture(contextA, wordsA);
                } catch (...) {
                    errorB = std::current_exception();
                }
            });
            thread1.Join();
            thread2.Join();
        }
        if (errorA) std::rethrow_exception(errorA);
        if (errorB) std::rethrow_exception(errorB);
        CheckRendezvous("concurrent same-key build");
        Require(sameKey1 != nullptr && sameKey2 != nullptr, "concurrent same-key build returned null");
        Require(sameKey1 != sameKey2, "concurrent same-key build did not build distinct textures");
        Require(sameKey1->View() != VK_NULL_HANDLE && sameKey2->View() != VK_NULL_HANDLE, "evicted texture from concurrent same-key build lost its Vulkan view");
        Require(sameKey1->Released() != sameKey2->Released(), "concurrent same-key build did not mark exactly the evicted texture as released");
        Require(TextureCacheUsage().sampledEntries == 1u, "concurrent same-key build left duplicate cache entries");
        }

        {
            const auto storageDevice = OpenVulkanTestDevice();
            if (!storageDevice) return VulkanTestSkipped;
            const auto contextA = AgcDriver::VulkanDeviceTestAccess::ContextOf(*storageDevice);
            struct StorageCleanup {
                VkDevice dev;
                ~StorageCleanup() { ClearCachedTextures(dev); }
            } storageCleanup{contextA.device};

            FlushHookScope hookScope;
            std::exception_ptr errorA;
            std::exception_ptr errorB;
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0x66660006u);
        const auto storageDccA = StorageResource(addressA, dccAddressA, false);
        const auto storageDccB = StorageResource(addressA, dccAddressA, true);
        const auto storageNoDcc = StorageResource(addressA, 0, false);

        {
            auto initialStorage = CachedStorageSurface(contextA, storageDccA);
            Require(initialStorage != nullptr, "initial storage surface returned null");
            Require(StorageImageCached(contextA, initialStorage.get()), "initial storage surface was not cached");

            PublishHookScope publishScope;
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = 0;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = false;
                state.pausePublish = true;
                state.publishEntered = false;
                state.publishRelease = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> handOverResult;
            std::shared_ptr<StorageTexture> concurrentHitResult;
            errorA = nullptr;
            errorB = nullptr;
            bool entered = false;
            {
                ScopedWorker handOverThread([&] {
                    try {
                        handOverResult = CachedStorageSurface(contextA, storageDccB);
                    } catch (...) {
                        errorA = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    entered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.publishEntered; });
                }
                if (entered) {
                    ScopedWorker hitThread([&] {
                        try {
                            concurrentHitResult = CachedStorageSurface(contextA, storageNoDcc);
                        } catch (...) {
                            errorB = std::current_exception();
                        }
                    });
                    hitThread.Join();
                }
                {
                    auto& state = Rendezvous();
                    std::lock_guard lock(state.mutex);
                    state.publishRelease = true;
                    state.cv.notify_all();
                }
                handOverThread.Join();
            }
            if (errorA) std::rethrow_exception(errorA);
            if (errorB) std::rethrow_exception(errorB);
            Require(entered, "MetadataMoved hand-over thread did not reach storage creation");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                Require(!state.timedOut, "MetadataMoved hand-over timed out while another thread hit the same key");
            }
            Require(handOverResult != nullptr && concurrentHitResult != nullptr, "concurrent storage hand-over and hit returned null");
            Require(handOverResult != initialStorage, "MetadataMoved hand-over returned the detached storage image");
            Require(concurrentHitResult != initialStorage, "hit during MetadataMoved hand-over returned the detached storage image");
            Require(!StorageImageCached(contextA, initialStorage.get()), "detached storage image remained cached after MetadataMoved");
            Require(StorageImageCached(contextA, handOverResult.get()) || StorageImageCached(contextA, concurrentHitResult.get()), "neither replacement storage image remained cached after hand-over");
        }

        for (int scenario = 0; scenario < 4; ++scenario) {
            const bool useRepeat = (scenario % 2) == 1;
            const bool useClear = scenario >= 2;
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0x77770000u + static_cast<std::uint32_t>(scenario));
            auto initialStorage = CachedStorageSurface(contextA, storageDccA);
            Require(initialStorage != nullptr, "retired-hit initial storage surface returned null");

            StorageHitHookScope lookupScope;
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = false;
                state.pausePublish = false;
                state.pauseLookup = true;
                state.lookupEntered = false;
                state.lookupRelease = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> racerResult;
            std::shared_ptr<StorageTexture> movedResult;
            std::exception_ptr racerError;
            bool lookupEntered = false;
            {
                ScopedWorker racerThread([&] {
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.countedThread = std::this_thread::get_id();
                    }
                    try {
                        if (useRepeat) racerResult = RepeatStorageSurface(contextA, storageNoDcc, initialStorage);
                        else racerResult = CachedStorageSurface(contextA, storageNoDcc);
                    } catch (...) {
                        racerError = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    lookupEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.lookupEntered; });
                }
                if (lookupEntered) {
                    if (useClear) {
                        ClearCachedTextures(contextA.device);
                    } else {
                        movedResult = CachedStorageSurface(contextA, storageDccB);
                    }
                }
                {
                    auto& state = Rendezvous();
                    std::lock_guard lock(state.mutex);
                    state.lookupRelease = true;
                    state.cv.notify_all();
                }
                racerThread.Join();
            }
            if (racerError) std::rethrow_exception(racerError);
            Require(lookupEntered, "racer thread did not capture cached storage entry before retirement");
            std::size_t racerFlushes = 0;
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                racerFlushes = state.countedHits;
                state.countedThread = std::thread::id{};
                Require(!state.timedOut, "retired-hit storage test timed out");
            }
            if (!useClear) {
                Require(movedResult != nullptr && movedResult != initialStorage, "MetadataMoved did not build a replacement storage image");
                Require(StorageImageCached(contextA, movedResult.get()), "MetadataMoved replacement storage image was not cached");
            }
            if (useRepeat) {
                Require(racerResult == nullptr, useClear ? "RepeatStorageSurface did not return null after cache clear retired the entry" : "RepeatStorageSurface did not return null after MetadataMoved retired the entry");
                Require(racerFlushes == 0u, "RepeatStorageSurface refreshed a retired storage entry");
            } else if (useClear) {
                Require(racerResult != nullptr && racerResult != initialStorage, "CachedStorageSurface returned a cleared storage entry instead of retrying");
                Require(StorageImageCached(contextA, racerResult.get()), "CachedStorageSurface retry after cache clear did not cache the replacement entry");
            } else {
                Require(racerResult == movedResult, "CachedStorageSurface did not retry and return the MetadataMoved replacement storage image");
            }
        }

        {
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0x88880008u);
            auto initialStorage = CachedStorageSurface(contextA, storageDccA);
            Require(initialStorage != nullptr, "active-refresh initial storage surface returned null");
            PublishHookScope publishScope;
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = true;
                state.singleEntered = false;
                state.singleRelease = false;
                state.pausePublish = false;
                state.publishObserved = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> holderResult;
            std::shared_ptr<StorageTexture> movedResult;
            std::exception_ptr holderError;
            std::exception_ptr movedError;
            bool holderEntered = false;
            bool evictedWhileHeld = false;
            bool moveCompleted = false;
            bool handOverSkippedWait = false;
            {
                ScopedWorker holderThread([&] {
                    try {
                        holderResult = CachedStorageSurface(contextA, storageNoDcc);
                    } catch (...) {
                        holderError = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    holderEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
                    state.pauseSingle = false;
                }
                if (holderEntered) {
                    ScopedWorker moveThread([&] {
                        try {
                            movedResult = CachedStorageSurface(contextA, storageDccB);
                        } catch (...) {
                            movedError = std::current_exception();
                        }
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        moveCompleted = true;
                        state.cv.notify_all();
                    });
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (std::chrono::steady_clock::now() < deadline) {
                        if (!StorageImageCached(contextA, initialStorage.get())) {
                            evictedWhileHeld = true;
                            break;
                        }
                        std::this_thread::yield();
                    }
                    if (evictedWhileHeld) {
                        auto& state = Rendezvous();
                        std::unique_lock lock(state.mutex);
                        handOverSkippedWait = state.cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return state.publishObserved || moveCompleted; });
                    }
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                    moveThread.Join();
                } else {
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                }
            }
            if (holderError) std::rethrow_exception(holderError);
            if (movedError) std::rethrow_exception(movedError);
            Require(holderEntered, "holder thread did not reach storage refresh");
            Require(evictedWhileHeld, "MetadataMoved did not evict the active storage entry while refresh was in flight");
            Require(!handOverSkippedWait, "MetadataMoved hand-over entered storage creation or completed while refresh was still active");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                Require(!state.timedOut, "active-refresh MetadataMoved test timed out");
                Require(state.publishObserved, "MetadataMoved hand-over did not reach storage creation after refresh finished");
            }
            Require(holderResult == initialStorage, "holder thread did not finish refreshing the initial storage image");
            Require(movedResult != nullptr && movedResult != initialStorage, "MetadataMoved thread did not build a replacement storage image");
            Require(StorageImageCached(contextA, movedResult.get()), "MetadataMoved replacement was not cached after active refresh");
        }

        const auto storageOther = StorageResource(addressB, 0, false);
        for (int scenario = 0; scenario < 2; ++scenario) {
            const bool useClear = scenario == 1;
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0x99990000u + static_cast<std::uint32_t>(scenario));
            FillSurface(surfaceB, 0xaaaa0000u + static_cast<std::uint32_t>(scenario));
            auto initialStorage = CachedStorageSurface(contextA, storageNoDcc);
            Require(initialStorage != nullptr, "active-refresh eviction initial storage surface returned null");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = true;
                state.singleEntered = false;
                state.singleRelease = false;
                state.pausePublish = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> holderResult;
            std::shared_ptr<StorageTexture> evictorResult;
            std::exception_ptr holderError;
            std::exception_ptr evictorError;
            bool holderEntered = false;
            bool evictedWhileHeld = false;
            bool evictorCompleted = false;
            bool evictorSkippedWait = false;
            const auto* activeRecorder = AgcDriver::Graphics::Recorder::Active();
            const bool recorderOwned = !useClear && activeRecorder != nullptr && activeRecorder->Recording();
            {
                ScopedWorker holderThread([&] {
                    try {
                        holderResult = CachedStorageSurface(contextA, storageNoDcc);
                    } catch (...) {
                        holderError = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    holderEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
                    state.pauseSingle = false;
                }
                if (holderEntered) {
                    ScopedWorker evictorThread([&] {
                        try {
                            if (useClear) {
                                ClearCachedTextures(contextA.device);
                            } else {
                                BudgetOverrideScope budgetScope(1u);
                                evictorResult = CachedStorageSurface(contextA, storageOther);
                            }
                        } catch (...) {
                            evictorError = std::current_exception();
                        }
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        evictorCompleted = true;
                        state.cv.notify_all();
                    });
                    if (recorderOwned) {
                        {
                            auto& state = Rendezvous();
                            std::unique_lock lock(state.mutex);
                            evictorSkippedWait = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return evictorCompleted; });
                        }
                        evictedWhileHeld = !StorageImageCached(contextA, initialStorage.get());
                    } else {
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                        while (std::chrono::steady_clock::now() < deadline) {
                            if (!StorageImageCached(contextA, initialStorage.get())) {
                                evictedWhileHeld = true;
                                break;
                            }
                            std::this_thread::yield();
                        }
                        if (evictedWhileHeld) {
                            auto& state = Rendezvous();
                            std::unique_lock lock(state.mutex);
                            evictorSkippedWait = state.cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return evictorCompleted; });
                        }
                    }
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                    evictorThread.Join();
                } else {
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                }
            }
            if (holderError) std::rethrow_exception(holderError);
            if (evictorError) std::rethrow_exception(evictorError);
            Require(holderEntered, "holder thread did not reach storage refresh for eviction test");
            if (recorderOwned) {
                Require(!evictedWhileHeld, "budget admission unlinked a storage entry the recorder still holds while refresh was in flight");
                Require(evictorSkippedWait, "budget admission waited on a storage refresh the recorder still holds");
            } else {
                Require(evictedWhileHeld, useClear ? "ClearCachedTextures did not unlink active storage entry while refresh was in flight" : "budget eviction did not unlink active storage entry while refresh was in flight");
                Require(!evictorSkippedWait, useClear ? "ClearCachedTextures completed while storage refresh was still active" : "budget eviction flushed and completed while storage refresh was still active");
            }
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                Require(!state.timedOut, "active-refresh eviction test timed out");
            }
            Require(holderResult == initialStorage, "holder thread did not finish refreshing the initial storage image during eviction");
            if (recorderOwned) Require(StorageImageCached(contextA, initialStorage.get()), "recorder-held storage image left the cache after active refresh");
            else Require(!StorageImageCached(contextA, initialStorage.get()), "evicted storage image remained cached after active refresh");
            if (!useClear) {
                Require(evictorResult != nullptr, "budget eviction replacement storage surface returned null");
                Require(StorageImageCached(contextA, evictorResult.get()), "budget eviction replacement storage surface was not cached");
            }
        }

        {
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0xbbbb0001u);
            FillSurface(surfaceB, 0xcccc0002u);
            auto storageA = CachedStorageSurface(contextA, storageNoDcc);
            auto storageB = CachedStorageSurface(contextA, storageOther);
            Require(storageA != nullptr && storageB != nullptr, "reentrant reclaim initial storage surfaces returned null");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = false;
                state.pausePublish = false;
                state.pauseLookup = false;
                state.reclaimOnFlush = true;
                state.reclaimRan = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            auto refreshedA = CachedStorageSurface(contextA, storageNoDcc);
            bool reclaimRan = false;
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                reclaimRan = state.reclaimRan;
                state.reclaimOnFlush = false;
            }
            Require(reclaimRan, "reentrant ReleaseTextureCaches hook did not fire during storage refresh");
            Require(refreshedA == storageA, "reentrant ReleaseTextureCaches did not return the refreshed storage surface");
            Require(StorageImageCached(contextA, storageA.get()), "reentrant ReleaseTextureCaches evicted the storage entry currently being refreshed");
            Require(!StorageImageCached(contextA, storageB.get()), "reentrant ReleaseTextureCaches did not reclaim an eligible non-busy storage entry");
        }

        {
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0xdddd0001u);
            FillSurface(surfaceB, 0xeeee0002u);
            auto storageA = CachedStorageSurface(contextA, storageNoDcc);
            auto storageB = CachedStorageSurface(contextA, storageOther);
            Require(storageA != nullptr && storageB != nullptr, "cross-thread reclaim initial storage surfaces returned null");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = true;
                state.singleEntered = false;
                state.singleRelease = false;
                state.pausePublish = false;
                state.pauseLookup = false;
                state.reclaimOnFlush = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> holderResult;
            std::exception_ptr holderError;
            bool holderEntered = false;
            bool busyStayedCached = false;
            bool otherReclaimed = false;
            {
                ScopedWorker holderThread([&] {
                    try {
                        holderResult = CachedStorageSurface(contextA, storageNoDcc);
                    } catch (...) {
                        holderError = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    holderEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
                    state.pauseSingle = false;
                }
                if (holderEntered) {
                    static_cast<void>(ReleaseTextureCaches(1ull << 30u, true));
                    busyStayedCached = StorageImageCached(contextA, storageA.get());
                    otherReclaimed = !StorageImageCached(contextA, storageB.get());
                }
                {
                    auto& state = Rendezvous();
                    std::lock_guard lock(state.mutex);
                    state.singleRelease = true;
                    state.cv.notify_all();
                }
                holderThread.Join();
            }
            if (holderError) std::rethrow_exception(holderError);
            Require(holderEntered, "holder thread did not reach storage refresh for cross-thread reclaim test");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                Require(!state.timedOut, "cross-thread ReleaseTextureCaches blocked waiting on an active refresh");
            }
            Require(busyStayedCached, "cross-thread ReleaseTextureCaches evicted a storage entry whose refresh mutex was busy");
            Require(otherReclaimed, "cross-thread ReleaseTextureCaches did not reclaim an eligible non-busy storage entry");
            Require(holderResult == storageA, "holder thread did not finish refreshing the busy storage entry");
        }

        {
            ClearCachedTextures(contextA.device);
            FillSurface(surfaceA, 0x12340001u);
            FillSurface(surfaceB, 0x56780002u);
            auto storageA = CachedStorageSurface(contextA, storageNoDcc);
            Require(storageA != nullptr, "concurrent FlushCachedTextures initial storage surface returned null");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                state.targetA = addressA;
                state.targetB = 0;
                state.active = false;
                state.pauseSingle = true;
                state.singleEntered = false;
                state.singleRelease = false;
                state.pausePublish = false;
                state.pauseLookup = false;
                state.reclaimOnFlush = false;
                state.timedOut = false;
                state.countedThread = std::thread::id{};
                state.countedHits = 0;
            }
            std::shared_ptr<StorageTexture> holderResult;
            std::shared_ptr<StorageTexture> otherResult;
            std::exception_ptr holderError;
            std::exception_ptr flusherError;
            bool holderEntered = false;
            bool flusherCompleted = false;
            bool flusherSkippedWait = false;
            bool cacheAccessibleDuringFlush = false;
            {
                ScopedWorker holderThread([&] {
                    try {
                        holderResult = CachedStorageSurface(contextA, storageNoDcc);
                    } catch (...) {
                        holderError = std::current_exception();
                    }
                });
                {
                    auto& state = Rendezvous();
                    std::unique_lock lock(state.mutex);
                    holderEntered = state.cv.wait_for(lock, std::chrono::seconds(5), [&] { return state.singleEntered; });
                    state.pauseSingle = false;
                }
                if (holderEntered) {
                    ScopedWorker flusherThread([&] {
                        try {
                            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
                            FlushCachedTextures(contextA.device);
                        } catch (...) {
                            flusherError = std::current_exception();
                        }
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        flusherCompleted = true;
                        state.cv.notify_all();
                    });
                    {
                        auto& state = Rendezvous();
                        std::unique_lock lock(state.mutex);
                        flusherSkippedWait = state.cv.wait_for(lock, std::chrono::milliseconds(50), [&] { return flusherCompleted; });
                    }
                    cacheAccessibleDuringFlush = StorageImageCached(contextA, storageA.get());
                    otherResult = CachedStorageSurface(contextA, storageOther);
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                    flusherThread.Join();
                } else {
                    {
                        auto& state = Rendezvous();
                        std::lock_guard lock(state.mutex);
                        state.singleRelease = true;
                        state.cv.notify_all();
                    }
                    holderThread.Join();
                }
            }
            if (holderError) std::rethrow_exception(holderError);
            if (flusherError) std::rethrow_exception(flusherError);
            Require(holderEntered, "holder thread did not reach storage refresh for FlushCachedTextures test");
            Require(!flusherSkippedWait, "FlushCachedTextures completed without waiting on an active per-entry refresh lock");
            Require(cacheAccessibleDuringFlush, "storage cache query failed while FlushCachedTextures was waiting");
            Require(otherResult != nullptr && StorageImageCached(contextA, otherResult.get()), "storage cache lookup did not proceed while FlushCachedTextures was in flight");
            {
                auto& state = Rendezvous();
                std::lock_guard lock(state.mutex);
                Require(!state.timedOut, "concurrent FlushCachedTextures test timed out");
            }
            Require(holderResult == storageA, "holder thread did not finish refreshing storage surface during FlushCachedTextures");
            Require(flusherCompleted, "FlushCachedTextures did not complete after active refresh finished");
        }
        }

        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
