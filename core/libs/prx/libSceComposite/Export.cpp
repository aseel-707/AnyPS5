#include "prx/libc/include/general/ExportMacros.hpp"
#include "prx/libSceComposite/include/InventoryExports.hpp"
#include "prx/libSceComposite/include/Api.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <new>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int CompositorOk = 0;
constexpr int CompositorErrorInvalidArgument = static_cast<int>(0x80d40001);
constexpr int CompositorErrorInvalidState = static_cast<int>(0x80d40002);
constexpr int CompositorErrorOutOfMemory = static_cast<int>(0x80d40003);
constexpr int CompositorErrorNotSupported = static_cast<int>(0x80d40006);

constexpr std::size_t CompositorDummySize = 0x400;
constexpr std::size_t CompositorMaxAllocationSize = 256u * 1024u * 1024u;
constexpr std::uint32_t CompositorCommandBufferCapacity = 256;
constexpr std::uint32_t CompositorMaxWidth = 7680;
constexpr std::uint32_t CompositorMaxHeight = 4320;
constexpr std::uint32_t CompositorDefaultWidth = 1920;
constexpr std::uint32_t CompositorDefaultHeight = 1080;
constexpr std::uint32_t CompositorCanvasSlotCount = 16;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

struct CompositorState {
    bool initialized = false;
    std::uint32_t processOrder = 0;
    void* systemAddress = nullptr;
    std::size_t systemSize = 0;
    void* videoAddress = nullptr;
    std::size_t videoSize = 0;
    std::int64_t dmemOffset = 0;
    std::vector<std::uint8_t> dummyBuffer;
    std::vector<std::uint8_t> memoryPool;
    std::vector<std::uint8_t> memoryPoolCommitted;
    std::vector<std::uint8_t> permanentMemory;
    std::vector<std::uint8_t> secondaryMemory;
    bool commandBufferLocked = false;
    std::uint32_t commandBufferUsed = 0;
    std::uint32_t commandBufferReserved = 0;
    std::uint32_t commandBufferPendingLock = 0;
    std::uint64_t flushCount = 0;
    std::uint32_t lastRepeatCount = 0;
    bool gpuWorking = false;
    std::uint32_t renderTargetWidth = CompositorDefaultWidth;
    std::uint32_t renderTargetHeight = CompositorDefaultHeight;
    std::array<std::uint32_t, CompositorCanvasSlotCount> canvasHandles{};
};

std::mutex g_indexMutex;
std::uint32_t g_indexBits = 0;
std::mutex g_stateMutex;
CompositorState g_state;

std::uint32_t BuildCanvasHandle(std::uint32_t pid, std::uint32_t canvasId) {
    if (canvasId > 0xffu) return 0;
    const std::uint32_t tag = (pid & 0x7fu) + 1u;
    return (canvasId & 0xffu) | (tag << 8) | ((pid & 0xffffu) << 16);
}

int InitializeCompositor(void* systemMem, std::size_t systemMemSize, void* videoMem, std::size_t videoMemSize, std::uint32_t processOrder) {
    if ((systemMem == nullptr) != (systemMemSize == 0)) return CompositorErrorInvalidArgument;
    if ((videoMem == nullptr) != (videoMemSize == 0)) return CompositorErrorInvalidArgument;

    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (g_state.initialized) return CompositorErrorInvalidState;

    try {
        g_state.dummyBuffer.assign(CompositorDummySize, 0);
    } catch (const std::bad_alloc&) {
        return CompositorErrorOutOfMemory;
    }

    g_state.initialized = true;
    g_state.processOrder = processOrder;
    g_state.systemAddress = systemMem;
    g_state.systemSize = systemMemSize;
    g_state.videoAddress = videoMem;
    g_state.videoSize = videoMemSize;
    g_state.dmemOffset = videoMem != nullptr ? static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(videoMem)) : 0;
    g_state.memoryPool.clear();
    g_state.memoryPoolCommitted.clear();
    g_state.permanentMemory.clear();
    g_state.secondaryMemory.clear();
    g_state.commandBufferLocked = false;
    g_state.commandBufferUsed = 0;
    g_state.commandBufferReserved = 0;
    g_state.commandBufferPendingLock = 0;
    g_state.flushCount = 0;
    g_state.lastRepeatCount = 0;
    g_state.gpuWorking = false;
    g_state.renderTargetWidth = CompositorDefaultWidth;
    g_state.renderTargetHeight = CompositorDefaultHeight;
    for (std::uint32_t i = 0; i < CompositorCanvasSlotCount; ++i) {
        g_state.canvasHandles[i] = BuildCanvasHandle(1, i);
    }
    return CompositorOk;
}

}

extern "C" {

int APS5_VABI sceCompositorAllocateIndex() {
    std::lock_guard<std::mutex> lock(g_indexMutex);
    for (int i = 0; i < 16; ++i) {
        const std::uint32_t bit = 1u << i;
        if ((g_indexBits & bit) == 0) {
            g_indexBits |= bit;
            return i;
        }
    }
    return -1;
}

int APS5_VABI sceCompositorCheckCrash() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    return CompositorOk;
}

int APS5_VABI sceCompositorCommandGpuPerfBegin() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorCommandGpuPerfEnd() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorCreateIndirectRenderTarget() {
    return CompositorErrorNotSupported;
}

int APS5_VABI sceCompositorDeleteIndirectRenderTarget() {
    return CompositorErrorNotSupported;
}

int APS5_VABI sceCompositorFlush() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.commandBufferLocked) return CompositorErrorInvalidState;
    g_state.commandBufferUsed = 0;
    g_state.commandBufferReserved = 0;
    ++g_state.flushCount;
    g_state.lastRepeatCount = 1;
    g_state.gpuWorking = true;
    return CompositorOk;
}

int APS5_VABI sceCompositorFlushWithRepeat(std::uint32_t repeatCount) {
    if (repeatCount == 0) return CompositorErrorInvalidArgument;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.commandBufferLocked) return CompositorErrorInvalidState;
    g_state.commandBufferUsed = 0;
    g_state.commandBufferReserved = 0;
    ++g_state.flushCount;
    g_state.lastRepeatCount = repeatCount;
    g_state.gpuWorking = true;
    return CompositorOk;
}

int APS5_VABI sceCompositorGetAnotherProcessSystemAddress() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorGetAnotherProcessSystemSize() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorGetAnotherProcessVideoAddress() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorGetAnotherProcessVideoSize() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

std::uint32_t APS5_VABI sceCompositorGetCanvasHandle(std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || index >= CompositorCanvasSlotCount) return 0;
    return g_state.canvasHandles[index];
}

int APS5_VABI sceCompositorGetClientList() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

std::int64_t APS5_VABI sceCompositorGetDmemOffset() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return g_state.dmemOffset;
}

void* APS5_VABI sceCompositorGetDummyAddress() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.dummyBuffer.empty()) return nullptr;
    return g_state.dummyBuffer.data();
}

int APS5_VABI sceCompositorGetDummySize() {
    return static_cast<int>(CompositorDummySize);
}

std::uint32_t APS5_VABI sceCompositorGetRemainedCommandNum() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    const std::uint32_t occupied = g_state.commandBufferUsed + g_state.commandBufferPendingLock;
    return occupied >= CompositorCommandBufferCapacity ? 0 : CompositorCommandBufferCapacity - occupied;
}

int APS5_VABI sceCompositorGetRenderTargetResolution(std::uint32_t* width, std::uint32_t* height) {
    if (width == nullptr || height == nullptr) return CompositorErrorInvalidArgument;
    std::uint32_t currentWidth = 0;
    std::uint32_t currentHeight = 0;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        if (!g_state.initialized) return CompositorErrorInvalidState;
        currentWidth = g_state.renderTargetWidth;
        currentHeight = g_state.renderTargetHeight;
    }
    ErrnoGuard errnoGuard;
    if (!GuestWritable_nid_no_patch(width, sizeof(currentWidth)) || !GuestWritable_nid_no_patch(height, sizeof(currentHeight))) {
        return CompositorErrorInvalidArgument;
    }
    if (!GuestCopyOut_nid_no_patch(width, &currentWidth, sizeof(currentWidth))) return CompositorErrorInvalidArgument;
    if (!GuestCopyOut_nid_no_patch(height, &currentHeight, sizeof(currentHeight))) return CompositorErrorInvalidArgument;
    return CompositorOk;
}

void* APS5_VABI sceCompositorGetSystemAddress() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return nullptr;
    return g_state.systemAddress;
}

std::size_t APS5_VABI sceCompositorGetSystemSize() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return g_state.systemSize;
}

void* APS5_VABI sceCompositorGetVideoAddress() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return nullptr;
    return g_state.videoAddress;
}

std::size_t APS5_VABI sceCompositorGetVideoSize() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return g_state.videoSize;
}

int APS5_VABI sceCompositorHandleProcessEvents() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorInit(void* systemMem, std::size_t systemMemSize, void* videoMem, std::size_t videoMemSize) {
    return InitializeCompositor(systemMem, systemMemSize, videoMem, videoMemSize, 0);
}

int APS5_VABI sceCompositorInitWithProcessOrder(void* systemMem, std::size_t systemMemSize, void* videoMem, std::size_t videoMemSize, std::uint32_t processOrder) {
    return InitializeCompositor(systemMem, systemMemSize, videoMem, videoMemSize, processOrder);
}

int APS5_VABI sceCompositorInsertThreadTraceMarker() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorIsDebugCaptureEnabled() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorIsReady4K() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return (g_state.renderTargetWidth >= 3840 && g_state.renderTargetHeight >= 2160) ? 1 : 0;
}

int APS5_VABI sceCompositorLockCommandBuffer(std::uint32_t commandNum) {
    if (commandNum == 0) return CompositorErrorInvalidArgument;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.commandBufferLocked) return CompositorErrorInvalidState;
    const std::uint32_t occupied = g_state.commandBufferUsed + g_state.commandBufferPendingLock;
    if (occupied >= CompositorCommandBufferCapacity || commandNum > CompositorCommandBufferCapacity - occupied) {
        return CompositorErrorOutOfMemory;
    }
    g_state.commandBufferLocked = true;
    g_state.commandBufferPendingLock = commandNum;
    return CompositorOk;
}

std::uint32_t APS5_VABI sceCompositorMakeCanvasHandle(std::uint32_t pid, std::uint32_t canvasId) {
    return BuildCanvasHandle(pid, canvasId);
}

int APS5_VABI sceCompositorMapAnotherProcess() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorMemoryPoolDecommit(std::size_t offset, std::size_t size) {
    if (size == 0) return CompositorErrorInvalidArgument;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.memoryPool.empty()) return CompositorErrorInvalidState;
    if (offset > g_state.memoryPool.size() || size > g_state.memoryPool.size() - offset) return CompositorErrorInvalidArgument;
    std::fill_n(g_state.memoryPool.data() + offset, size, std::uint8_t{0});
    std::fill_n(g_state.memoryPoolCommitted.data() + offset, size, std::uint8_t{0});
    return CompositorOk;
}

int APS5_VABI sceCompositorPrivacyMaskPushArea() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorQuit() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    g_state = CompositorState{};
    return CompositorOk;
}

int APS5_VABI sceCompositorReleaseCommandBuffer() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || !g_state.commandBufferLocked) return CompositorErrorInvalidState;
    if (g_state.commandBufferPendingLock > CompositorCommandBufferCapacity - g_state.commandBufferUsed) {
        return CompositorErrorOutOfMemory;
    }
    g_state.commandBufferUsed += g_state.commandBufferPendingLock;
    g_state.commandBufferPendingLock = 0;
    g_state.commandBufferLocked = false;
    return CompositorOk;
}

void APS5_VABI sceCompositorReleaseIndex(std::uint32_t index) {
    if (index >= 16) return;
    std::lock_guard<std::mutex> lock(g_indexMutex);
    g_indexBits &= ~(1u << index);
}

int APS5_VABI sceCompositorReleaseLocalStall() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorReserveCommandBuffer(std::uint32_t commandNum) {
    if (commandNum == 0) return CompositorErrorInvalidArgument;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    const std::uint32_t occupied = g_state.commandBufferUsed + g_state.commandBufferPendingLock;
    if (occupied >= CompositorCommandBufferCapacity || commandNum > CompositorCommandBufferCapacity - occupied) {
        return CompositorErrorOutOfMemory;
    }
    g_state.commandBufferReserved = commandNum;
    return CompositorOk;
}

int APS5_VABI sceCompositorResetZoomCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetAgcCompositeCanvasCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetAgcContextCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetCompositeCanvasCommandInC() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetCursorImageAddress() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetDebugPositionCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetEndOfFrameCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetEventCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetFilterType() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetFlipCommand2() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetGameSufaceControlCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetGnmContextCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetIndirectCanvasCommand() {
    return 0;
}

int APS5_VABI sceCompositorSetIndirectCompositionCommand() {
    return 0;
}

int APS5_VABI sceCompositorSetIndirectRenderTargetConfigCommand() {
    return 0;
}

int APS5_VABI sceCompositorSetInvisibleCanvasCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetKeepDisplayBufferCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetLocalStallCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetMemoryCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetPatchCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetPostEventCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetRepeatCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetResolutionCommand(std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || width > CompositorMaxWidth || height > CompositorMaxHeight) {
        return CompositorErrorInvalidArgument;
    }
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    if (g_state.commandBufferUsed + g_state.commandBufferPendingLock >= CompositorCommandBufferCapacity) {
        return CompositorErrorOutOfMemory;
    }
    ++g_state.commandBufferUsed;
    g_state.renderTargetWidth = width;
    g_state.renderTargetHeight = height;
    return CompositorOk;
}

int APS5_VABI sceCompositorSetScalingLayoutInfo() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetSeparateContextCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetSystemConfigWithMask() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetVideoOutMode() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetVirtualCanvasAgcContextCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetVirtualCanvasCommandFooter() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetVirtualCanvasPatchCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetVrMode() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSetZoomCommand() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorSystemConfig() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorWaitEndOfRendering() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    g_state.gpuWorking = false;
    return CompositorOk;
}

int APS5_VABI sceCompositorWaitEvent() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompositorWaitPostEvent() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompsoitorGetGpuClock() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompsoitorGetProcessRenderingTime() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceCompsoitorGetRenderingTime() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

void* APS5_VABI sceCompositorGetMemoryPoolAddress() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.memoryPool.empty()) return nullptr;
    return g_state.memoryPool.data();
}

std::size_t APS5_VABI sceCompositorGetMemoryPoolSize() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return g_state.memoryPool.size();
}

int APS5_VABI sceCompositorGetNullCanvasHandle() {
    return 0;
}

void* APS5_VABI sceCompositorGetSecondaryMemoryAddress() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.secondaryMemory.empty()) return nullptr;
    return g_state.secondaryMemory.data();
}

std::size_t APS5_VABI sceCompositorGetSecondaryMemorySize() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return 0;
    return g_state.secondaryMemory.size();
}

int APS5_VABI sceCompositorGetTFRing() {
    NotImplemented_nid_no_patch(__func__);
}

std::uint32_t APS5_VABI sceCompositorGetVirtualCanvasHandle(std::uint32_t index) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || index > 0xffu) return 0;
    return 0xff00u | (index & 0xffu);
}

bool APS5_VABI sceCompositorIsVirtualCanvasHandle(std::uint32_t handle) {
    return (handle & 0xff00) == 0xff00;
}

int APS5_VABI sceCompositorMemoryPoolCommit(std::size_t offset, std::size_t size) {
    if (size == 0) return CompositorErrorInvalidArgument;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.memoryPool.empty()) return CompositorErrorInvalidState;
    if (offset > g_state.memoryPool.size() || size > g_state.memoryPool.size() - offset) return CompositorErrorInvalidArgument;
    std::fill_n(g_state.memoryPoolCommitted.data() + offset, size, std::uint8_t{1});
    return CompositorOk;
}

int APS5_VABI sceCompositorMemoryPoolCreate(std::size_t size) {
    if (size == 0) return CompositorErrorInvalidArgument;
    if (size > CompositorMaxAllocationSize) return CompositorErrorOutOfMemory;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || !g_state.memoryPool.empty()) return CompositorErrorInvalidState;
    try {
        std::vector<std::uint8_t> pool(size, 0);
        std::vector<std::uint8_t> committed(size, 0);
        g_state.memoryPool = std::move(pool);
        g_state.memoryPoolCommitted = std::move(committed);
    } catch (const std::bad_alloc&) {
        return CompositorErrorOutOfMemory;
    }
    return CompositorOk;
}

int APS5_VABI sceCompositorPermanentMemoryCreate(std::size_t size) {
    if (size == 0) return CompositorErrorInvalidArgument;
    if (size > CompositorMaxAllocationSize) return CompositorErrorOutOfMemory;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || !g_state.permanentMemory.empty()) return CompositorErrorInvalidState;
    try {
        std::vector<std::uint8_t> permanent(size, 0);
        g_state.permanentMemory = std::move(permanent);
    } catch (const std::bad_alloc&) {
        return CompositorErrorOutOfMemory;
    }
    return CompositorOk;
}

int APS5_VABI sceCompositorSecondaryMemoryCreate(std::size_t size) {
    if (size == 0) return CompositorErrorInvalidArgument;
    if (size > CompositorMaxAllocationSize) return CompositorErrorOutOfMemory;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || !g_state.secondaryMemory.empty()) return CompositorErrorInvalidState;
    try {
        std::vector<std::uint8_t> secondary(size, 0);
        g_state.secondaryMemory = std::move(secondary);
    } catch (const std::bad_alloc&) {
        return CompositorErrorOutOfMemory;
    }
    return CompositorOk;
}

int APS5_VABI sceCompositorSetCanvasIdToCanvasHandle(std::uint32_t* handle, std::uint32_t canvasId) {
    if (handle == nullptr || canvasId > 0xffu) return CompositorErrorInvalidArgument;
    ErrnoGuard errnoGuard;
    std::uint32_t value = 0;
    if (!GuestCopyIn_nid_no_patch(&value, handle, sizeof(value))) return CompositorErrorInvalidArgument;
    value = (value & ~0xffu) | (canvasId & 0xffu);
    if (!GuestCopyOut_nid_no_patch(handle, &value, sizeof(value))) return CompositorErrorInvalidArgument;
    return CompositorOk;
}

int APS5_VABI sceCompositorSetFlipCommand3() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorSetMainPort() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorSetMainPortPixelFormat() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorSetMetaIdToCanvasHandle(std::uint32_t* handle, std::uint32_t metaId) {
    if (handle == nullptr || metaId > 0xffffu) return CompositorErrorInvalidArgument;
    ErrnoGuard errnoGuard;
    std::uint32_t value = 0;
    if (!GuestCopyIn_nid_no_patch(&value, handle, sizeof(value))) return CompositorErrorInvalidArgument;
    value = (value & 0xffffu) | ((metaId & 0xffffu) << 16);
    if (!GuestCopyOut_nid_no_patch(handle, &value, sizeof(value))) return CompositorErrorInvalidArgument;
    return CompositorOk;
}

int APS5_VABI sceCompositorSetNativeVrVideoOutMode() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorSetTFRing() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorSetVirtualCanvasRenderTargetCommand() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorStartSeeThroughBuffer() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorStopSeeThroughBuffer() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceCompositorWaitEndOfRenderingIfGpuWorking() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized) return CompositorErrorInvalidState;
    g_state.gpuWorking = false;
    return CompositorOk;
}

}

extern "C" {

int APS5_VABI sceCompositorSecondaryMemoryRelease() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (!g_state.initialized || g_state.secondaryMemory.empty()) return CompositorErrorInvalidState;
    std::vector<std::uint8_t>{}.swap(g_state.secondaryMemory);
    return CompositorOk;
}

int APS5_VABI libSceCompositeUnknown__plus_A5zYfomrKo_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("+A5zYfomrKo", libSceCompositeUnknown__plus_A5zYfomrKo_nid_no_patch);

int APS5_VABI libSceCompositeUnknown__plus_DMKcAbpcrQ_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("+DMKcAbpcrQ", libSceCompositeUnknown__plus_DMKcAbpcrQ_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_0hVj7ycuNjY_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("0hVj7ycuNjY", libSceCompositeUnknown_0hVj7ycuNjY_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_3znAWbdvzNo_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("3znAWbdvzNo", libSceCompositeUnknown_3znAWbdvzNo_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_4iL4YvcEKdU_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("4iL4YvcEKdU", libSceCompositeUnknown_4iL4YvcEKdU_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_5vAisOgay3M_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("5vAisOgay3M", libSceCompositeUnknown_5vAisOgay3M_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_8l316W539Zw_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("8l316W539Zw", libSceCompositeUnknown_8l316W539Zw_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_FDHuP_plus_z8KnM_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("FDHuP+z8KnM", libSceCompositeUnknown_FDHuP_plus_z8KnM_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_HXxq9giIX_minus_I_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("HXxq9giIX-I", libSceCompositeUnknown_HXxq9giIX_minus_I_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_KpuS3CIcckw_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("KpuS3CIcckw", libSceCompositeUnknown_KpuS3CIcckw_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_NMGq0MJ2iGo_nid_no_patch() {
    return 0;
}
APS5_EXPORT("NMGq0MJ2iGo", libSceCompositeUnknown_NMGq0MJ2iGo_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_RPdjyM2WKcw_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("RPdjyM2WKcw", libSceCompositeUnknown_RPdjyM2WKcw_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_SpfMcnnpfDA_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("SpfMcnnpfDA", libSceCompositeUnknown_SpfMcnnpfDA_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_UEW01n5qkdA_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("UEW01n5qkdA", libSceCompositeUnknown_UEW01n5qkdA_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_XZzyQX4T5ts_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("XZzyQX4T5ts", libSceCompositeUnknown_XZzyQX4T5ts_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_Yck3L7ExyVc_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Yck3L7ExyVc", libSceCompositeUnknown_Yck3L7ExyVc_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_Z25ikyBUYy0_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Z25ikyBUYy0", libSceCompositeUnknown_Z25ikyBUYy0_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_aczOzib8mzI_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("aczOzib8mzI", libSceCompositeUnknown_aczOzib8mzI_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_asXqPHp3O5g_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("asXqPHp3O5g", libSceCompositeUnknown_asXqPHp3O5g_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_bwXAoMVv94M_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("bwXAoMVv94M", libSceCompositeUnknown_bwXAoMVv94M_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_dTPMTtYqPX4_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("dTPMTtYqPX4", libSceCompositeUnknown_dTPMTtYqPX4_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_gLAJaS1VbsA_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("gLAJaS1VbsA", libSceCompositeUnknown_gLAJaS1VbsA_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_inplO6BVf5k_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("inplO6BVf5k", libSceCompositeUnknown_inplO6BVf5k_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_j2CEWhcK0gc_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("j2CEWhcK0gc", libSceCompositeUnknown_j2CEWhcK0gc_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_lvaCIMhYNh0_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("lvaCIMhYNh0", libSceCompositeUnknown_lvaCIMhYNh0_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_mzPjqJ_plus_unSw_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("mzPjqJ+unSw", libSceCompositeUnknown_mzPjqJ_plus_unSw_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_va_plus_6TiqnE1Y_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("va+6TiqnE1Y", libSceCompositeUnknown_va_plus_6TiqnE1Y_nid_no_patch);

int APS5_VABI libSceCompositeUnknown_yZcGEBwnDAM_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("yZcGEBwnDAM", libSceCompositeUnknown_yZcGEBwnDAM_nid_no_patch);

}
