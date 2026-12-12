#include "prx/libSceComposite/libSceComposite.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int CompositorOk = 0;
constexpr int CompositorErrorInvalidArgument = static_cast<int>(0x80d40001);
constexpr int CompositorErrorInvalidState = static_cast<int>(0x80d40002);
constexpr int CompositorErrorOutOfMemory = static_cast<int>(0x80d40003);

void Require(bool value) { if (!value) std::abort(); }

void CheckUninitializedState() {
    Require(sceCompositorQuit() == CompositorErrorInvalidState);
    Require(sceCompositorCheckCrash() == CompositorErrorInvalidState);
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetSystemSize() == 0);
    Require(sceCompositorGetVideoAddress() == nullptr);
    Require(sceCompositorGetVideoSize() == 0);
    Require(sceCompositorGetDummyAddress() == nullptr);
    Require(sceCompositorGetDmemOffset() == 0);
    Require(sceCompositorGetMemoryPoolAddress() == nullptr);
    Require(sceCompositorGetMemoryPoolSize() == 0);
    Require(sceCompositorGetSecondaryMemoryAddress() == nullptr);
    Require(sceCompositorGetSecondaryMemorySize() == 0);
    Require(sceCompositorGetCanvasHandle(0) == 0);
    Require(sceCompositorGetVirtualCanvasHandle(0) == 0);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorIsReady4K() == 0);
    Require(sceCompositorMemoryPoolCreate(4096) == CompositorErrorInvalidState);
    Require(sceCompositorMemoryPoolCommit(0, 64) == CompositorErrorInvalidState);
    Require(sceCompositorMemoryPoolDecommit(0, 64) == CompositorErrorInvalidState);
    Require(sceCompositorPermanentMemoryCreate(4096) == CompositorErrorInvalidState);
    Require(sceCompositorSecondaryMemoryCreate(4096) == CompositorErrorInvalidState);
    Require(sceCompositorSecondaryMemoryRelease() == CompositorErrorInvalidState);
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorInvalidState);
    Require(sceCompositorReleaseCommandBuffer() == CompositorErrorInvalidState);
    Require(sceCompositorReserveCommandBuffer(1) == CompositorErrorInvalidState);
    Require(sceCompositorFlush() == CompositorErrorInvalidState);
    Require(sceCompositorFlushWithRepeat(1) == CompositorErrorInvalidState);
    Require(sceCompositorWaitEndOfRendering() == CompositorErrorInvalidState);
    Require(sceCompositorWaitEndOfRenderingIfGpuWorking() == CompositorErrorInvalidState);
    Require(sceCompositorSetResolutionCommand(1920, 1080) == CompositorErrorInvalidState);

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    Require(sceCompositorGetRenderTargetResolution(&width, &height) == CompositorErrorInvalidState);
}

void CheckLifecycleAndMemoryRegions() {
    std::array<std::uint8_t, 256> systemBuf{};
    std::array<std::uint8_t, 512> videoBuf{};

    Require(sceCompositorInit(nullptr, 16, nullptr, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(systemBuf.data(), 0, nullptr, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(nullptr, 0, nullptr, 16) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(nullptr, 0, videoBuf.data(), 0) == CompositorErrorInvalidArgument);

    Require(sceCompositorInit(systemBuf.data(), systemBuf.size(), videoBuf.data(), videoBuf.size()) == CompositorOk);
    Require(sceCompositorInit(systemBuf.data(), systemBuf.size(), videoBuf.data(), videoBuf.size()) == CompositorErrorInvalidState);
    Require(sceCompositorCheckCrash() == CompositorOk);

    Require(sceCompositorGetSystemAddress() == systemBuf.data());
    Require(sceCompositorGetSystemSize() == systemBuf.size());
    Require(sceCompositorGetVideoAddress() == videoBuf.data());
    Require(sceCompositorGetVideoSize() == videoBuf.size());
    Require(sceCompositorGetDmemOffset() == static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(videoBuf.data())));

    void* dummy = sceCompositorGetDummyAddress();
    Require(dummy != nullptr);
    const int dummySize = sceCompositorGetDummySize();
    Require(dummySize == 0x400);
    std::memset(dummy, 0x5a, static_cast<std::size_t>(dummySize));

    Require(sceCompositorQuit() == CompositorOk);
    Require(sceCompositorQuit() == CompositorErrorInvalidState);
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetDummyAddress() == nullptr);

    Require(sceCompositorInitWithProcessOrder(nullptr, 0, nullptr, 0, 3) == CompositorOk);
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetSystemSize() == 0);
    Require(sceCompositorGetVideoAddress() == nullptr);
    Require(sceCompositorGetVideoSize() == 0);
    Require(sceCompositorGetDmemOffset() == 0);
    Require(sceCompositorGetDummyAddress() != nullptr);
    Require(sceCompositorQuit() == CompositorOk);
}

void CheckMemoryPools() {
    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);

    Require(sceCompositorMemoryPoolCreate(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolCreate(static_cast<std::size_t>(512u) * 1024u * 1024u) == CompositorErrorOutOfMemory);
    Require(sceCompositorMemoryPoolCommit(0, 64) == CompositorErrorInvalidState);
    Require(sceCompositorMemoryPoolDecommit(0, 64) == CompositorErrorInvalidState);

    Require(sceCompositorMemoryPoolCreate(4096) == CompositorOk);
    Require(sceCompositorMemoryPoolCreate(4096) == CompositorErrorInvalidState);
    auto* pool = static_cast<std::uint8_t*>(sceCompositorGetMemoryPoolAddress());
    Require(pool != nullptr);
    Require(sceCompositorGetMemoryPoolSize() == 4096);

    Require(sceCompositorMemoryPoolCommit(0, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolCommit(4096, 1) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolCommit(4000, 100) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolCommit(static_cast<std::size_t>(-16), 32) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolCommit(64, 256) == CompositorOk);

    std::memset(pool + 64, 0xab, 256);
    Require(sceCompositorMemoryPoolDecommit(0, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolDecommit(4000, 100) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolDecommit(static_cast<std::size_t>(-16), 32) == CompositorErrorInvalidArgument);
    Require(sceCompositorMemoryPoolDecommit(64, 128) == CompositorOk);
    for (std::size_t i = 0; i < 128; ++i) Require(pool[64 + i] == 0);
    for (std::size_t i = 128; i < 256; ++i) Require(pool[64 + i] == 0xab);

    Require(sceCompositorPermanentMemoryCreate(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorPermanentMemoryCreate(static_cast<std::size_t>(512u) * 1024u * 1024u) == CompositorErrorOutOfMemory);
    Require(sceCompositorPermanentMemoryCreate(2048) == CompositorOk);
    Require(sceCompositorPermanentMemoryCreate(2048) == CompositorErrorInvalidState);

    Require(sceCompositorSecondaryMemoryCreate(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorSecondaryMemoryCreate(static_cast<std::size_t>(512u) * 1024u * 1024u) == CompositorErrorOutOfMemory);
    Require(sceCompositorSecondaryMemoryRelease() == CompositorErrorInvalidState);
    Require(sceCompositorSecondaryMemoryCreate(1024) == CompositorOk);
    Require(sceCompositorSecondaryMemoryCreate(1024) == CompositorErrorInvalidState);
    Require(sceCompositorGetSecondaryMemoryAddress() != nullptr);
    Require(sceCompositorGetSecondaryMemorySize() == 1024);

    Require(sceCompositorSecondaryMemoryRelease() == CompositorOk);
    Require(sceCompositorSecondaryMemoryRelease() == CompositorErrorInvalidState);
    Require(sceCompositorGetSecondaryMemoryAddress() == nullptr);
    Require(sceCompositorGetSecondaryMemorySize() == 0);
    Require(sceCompositorSecondaryMemoryCreate(2048) == CompositorOk);
    Require(sceCompositorGetSecondaryMemorySize() == 2048);

    Require(sceCompositorQuit() == CompositorOk);
    Require(sceCompositorGetMemoryPoolAddress() == nullptr);
    Require(sceCompositorGetMemoryPoolSize() == 0);
    Require(sceCompositorGetSecondaryMemoryAddress() == nullptr);
    Require(sceCompositorGetSecondaryMemorySize() == 0);
}

void CheckCanvasHandlesAndGuestPointers() {
    Require(sceCompositorMakeCanvasHandle(1, 0x100) == 0);
    const std::uint32_t built = sceCompositorMakeCanvasHandle(42, 7);
    Require(built != 0);
    Require(!sceCompositorIsVirtualCanvasHandle(built));
    Require((built & 0xffu) == 7u);

    std::uint32_t handle = built;
    errno = ENOENT;
    Require(sceCompositorSetCanvasIdToCanvasHandle(&handle, 0x55) == CompositorOk);
    Require(errno == ENOENT);
    Require((handle & 0xffu) == 0x55u);
    Require((handle & ~0xffu) == (built & ~0xffu));

    Require(sceCompositorSetMetaIdToCanvasHandle(&handle, 0x1234) == CompositorOk);
    Require(errno == ENOENT);
    Require((handle >> 16) == 0x1234u);
    Require((handle & 0xffu) == 0x55u);

    Require(sceCompositorSetCanvasIdToCanvasHandle(nullptr, 1) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetCanvasIdToCanvasHandle(&handle, 0x100) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetMetaIdToCanvasHandle(nullptr, 1) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetMetaIdToCanvasHandle(&handle, 0x10000) == CompositorErrorInvalidArgument);

    auto* unmapped = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(0x10));
    errno = EINVAL;
    Require(sceCompositorSetCanvasIdToCanvasHandle(unmapped, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(unmapped, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);

    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);
    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint32_t regular = sceCompositorGetCanvasHandle(i);
        Require(regular != 0);
        Require(!sceCompositorIsVirtualCanvasHandle(regular));
        Require((regular & 0xffu) == i);
    }
    Require(sceCompositorGetCanvasHandle(16) == 0);

    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint32_t virt = sceCompositorGetVirtualCanvasHandle(i);
        Require(virt != 0);
        Require(sceCompositorIsVirtualCanvasHandle(virt));
        Require((virt & 0xffu) == i);
    }
    Require(sceCompositorGetVirtualCanvasHandle(256) == 0);
    Require(sceCompositorQuit() == CompositorOk);
}

void CheckCommandBufferAndResolution() {
    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);

    const std::uint32_t initialCapacity = sceCompositorGetRemainedCommandNum();
    Require(initialCapacity == 256);

    Require(sceCompositorReserveCommandBuffer(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorReserveCommandBuffer(initialCapacity + 1) == CompositorErrorOutOfMemory);
    Require(sceCompositorReserveCommandBuffer(8) == CompositorOk);

    Require(sceCompositorLockCommandBuffer(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorLockCommandBuffer(initialCapacity + 1) == CompositorErrorOutOfMemory);
    Require(sceCompositorReleaseCommandBuffer() == CompositorErrorInvalidState);

    Require(sceCompositorLockCommandBuffer(10) == CompositorOk);
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorInvalidState);
    Require(sceCompositorFlush() == CompositorErrorInvalidState);
    Require(sceCompositorFlushWithRepeat(2) == CompositorErrorInvalidState);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity - 10);

    Require(sceCompositorFlushWithRepeat(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorFlush() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity);
    Require(sceCompositorWaitEndOfRendering() == CompositorOk);
    Require(sceCompositorWaitEndOfRenderingIfGpuWorking() == CompositorOk);

    Require(sceCompositorLockCommandBuffer(4) == CompositorOk);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorFlushWithRepeat(3) == CompositorOk);
    Require(sceCompositorWaitEndOfRenderingIfGpuWorking() == CompositorOk);

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    errno = EAGAIN;
    Require(sceCompositorGetRenderTargetResolution(&width, &height) == CompositorOk);
    Require(errno == EAGAIN);
    Require(width == 1920 && height == 1080);
    Require(sceCompositorIsReady4K() == 0);

    Require(sceCompositorGetRenderTargetResolution(nullptr, &height) == CompositorErrorInvalidArgument);
    Require(sceCompositorGetRenderTargetResolution(&width, nullptr) == CompositorErrorInvalidArgument);
    auto* unmapped = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(0x10));
    width = 111;
    height = 222;
    Require(sceCompositorGetRenderTargetResolution(unmapped, &height) == CompositorErrorInvalidArgument);
    Require(height == 222);
    Require(errno == EAGAIN);
    Require(sceCompositorGetRenderTargetResolution(&width, unmapped) == CompositorErrorInvalidArgument);
    Require(width == 111);
    Require(errno == EAGAIN);

    Require(sceCompositorSetResolutionCommand(0, 1080) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetResolutionCommand(1920, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetResolutionCommand(8000, 1080) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetResolutionCommand(1920, 5000) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetResolutionCommand(3840, 2160) == CompositorOk);
    Require(sceCompositorIsReady4K() == 1);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity - 1);

    Require(sceCompositorGetRenderTargetResolution(&width, &height) == CompositorOk);
    Require(width == 3840 && height == 2160);

    Require(sceCompositorFlush() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity);
    Require(sceCompositorLockCommandBuffer(initialCapacity) == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorSetResolutionCommand(1920, 1080) == CompositorErrorOutOfMemory);
    Require(sceCompositorReserveCommandBuffer(1) == CompositorErrorOutOfMemory);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorOutOfMemory);
    Require(sceCompositorGetRenderTargetResolution(&width, &height) == CompositorOk);
    Require(width == 3840 && height == 2160);

    Require(sceCompositorFlush() == CompositorOk);
    Require(sceCompositorLockCommandBuffer(initialCapacity - 1) == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 1);
    Require(sceCompositorSetResolutionCommand(1920, 1080) == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorSetResolutionCommand(1280, 720) == CompositorErrorOutOfMemory);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorGetRenderTargetResolution(&width, &height) == CompositorOk);
    Require(width == 1920 && height == 1080);

    Require(sceCompositorQuit() == CompositorOk);
}

}

int main() {
    CheckUninitializedState();
    CheckLifecycleAndMemoryRegions();
    CheckMemoryPools();
    CheckCanvasHandlesAndGuestPointers();
    CheckCommandBufferAndResolution();
    return 0;
}
