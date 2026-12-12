#include "prx/libSceVideoOut/include/Buffer.hpp"
#include "prx/libSceVideoOut/include/Event.hpp"
#include "prx/libSceVideoOut/include/InventoryExports.hpp"
#include "prx/libSceVideoOut/include/LaterExports.hpp"
#include "prx/libSceVideoOut/include/Output.hpp"
#include "prx/libSceVideoOut/include/VideoOut.hpp"
#include "prx/libkernel/Equeue/Equeue.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "SceTypes.hpp"
#include "tests/VideoOutTestEnvironment.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr auto Unmapped = static_cast<std::uintptr_t>(1);
constexpr int InvalidValue = static_cast<int>(0x80290001u);
constexpr int InvalidAddress = static_cast<int>(0x80290002u);
constexpr int InvalidHandle = static_cast<int>(0x8029000bu);
constexpr int InvalidEventQueue = static_cast<int>(0x8029000cu);
constexpr int PipelineDeviceFailure = static_cast<int>(0x802900ffu);
constexpr KernelEqueue NullEqueue = 0;

void Require(bool value, const char* message) {
    if (value) return;
    std::fprintf(stderr, "VideoOut Slice 1 exports: %s\n", message);
    std::abort();
}

void TestConfigureOptionsInitialize() {
    alignas(16) std::array<std::uint8_t, 48> guarded{};
    guarded.fill(0xA5u);

    errno = EAGAIN;
    Require(sceVideoOutConfigureOptionsInitialize_(guarded.data() + 16, 16) == 0, "ConfigureOptionsInitialize_ failed on valid 16-byte buffer");
    Require(errno == EAGAIN, "ConfigureOptionsInitialize_ clobbered errno on success");
    for (std::size_t i = 0; i < 16; ++i) {
        Require(guarded[i] == 0xA5u, "ConfigureOptionsInitialize_ corrupted leading guard bytes");
        Require(guarded[16 + i] == 0x00u, "ConfigureOptionsInitialize_ did not zero option bytes");
        Require(guarded[32 + i] == 0xA5u, "ConfigureOptionsInitialize_ corrupted trailing guard bytes");
    }

    errno = ENOENT;
    Require(sceVideoOutConfigureOptionsInitialize_(nullptr, 16) == InvalidAddress, "ConfigureOptionsInitialize_ accepted nullptr");
    Require(errno == ENOENT, "ConfigureOptionsInitialize_ clobbered errno on nullptr");

    Require(sceVideoOutConfigureOptionsInitialize_(nullptr, 0) == InvalidAddress, "ConfigureOptionsInitialize_ did not reject nullptr before size");

    guarded.fill(0x5Au);
    for (const std::uint32_t badSize : {0u, 1u, 8u, 15u, 17u, 32u, 64u}) {
        errno = EPERM;
        Require(sceVideoOutConfigureOptionsInitialize_(guarded.data() + 16, badSize) == InvalidValue, "ConfigureOptionsInitialize_ accepted invalid size");
        Require(errno == EPERM, "ConfigureOptionsInitialize_ clobbered errno on invalid size");
        for (const auto byte : guarded) {
            Require(byte == 0x5Au, "ConfigureOptionsInitialize_ modified buffer on invalid size");
        }
    }

    auto* const unmapped = reinterpret_cast<void*>(Unmapped);
    errno = EINVAL;
    Require(sceVideoOutConfigureOptionsInitialize_(unmapped, 16) == InvalidAddress, "ConfigureOptionsInitialize_ accepted unmapped pointer");
    Require(errno == EINVAL, "ConfigureOptionsInitialize_ clobbered errno on unmapped pointer");
}

void TestSysGetPipelineStatus() {
    std::array<std::uint32_t, 8> out{};
    out.fill(0xCAFEBABEu);

    Require(sceVideoOutSysGetPipelineStatus(nullptr, 0) == InvalidAddress, "SysGetPipelineStatus accepted nullptr");
    Require(sceVideoOutSysGetPipelineStatus(out.data(), 1) == InvalidAddress, "SysGetPipelineStatus accepted non-zero reserved");
    Require(sceVideoOutSysGetPipelineStatus(out.data(), 0) == PipelineDeviceFailure, "SysGetPipelineStatus returned unexpected status");
    for (const auto word : out) {
        Require(word == 0xCAFEBABEu, "SysGetPipelineStatus modified output buffer on failure");
    }
}

void TestCursorExportsInvalidHandles() {
    alignas(16) std::array<std::uint8_t, 64> image{};
    auto* const unmapped = reinterpret_cast<const void*>(Unmapped);

    for (const std::int32_t handle : {-1, 0, 99}) {
        errno = EAGAIN;
        Require(sceVideoOutCursorEnable(handle, 0, nullptr) == InvalidHandle, "CursorEnable did not reject invalid handle before nullptr");
        Require(errno == EAGAIN, "CursorEnable clobbered errno");
        Require(sceVideoOutCursorEnable(handle, 0, unmapped) == InvalidHandle, "CursorEnable did not reject invalid handle before unmapped address");
        Require(sceVideoOutCursorEnable(handle, 2, image.data()) == InvalidHandle, "CursorEnable did not reject invalid handle before index");
        Require(sceVideoOutCursorDisable(handle, 0) == InvalidHandle, "CursorDisable did not reject invalid handle");
        Require(sceVideoOutCursorDisable(handle, -1) == InvalidHandle, "CursorDisable did not reject invalid handle before index");
        Require(sceVideoOutCursorSetImageAddress(handle, 0, nullptr) == InvalidHandle, "CursorSetImageAddress did not reject invalid handle");
        Require(sceVideoOutCursorSetImageAddress(handle, 0, unmapped) == InvalidHandle, "CursorSetImageAddress did not reject invalid handle before unmapped address");
        Require(sceVideoOutCursorSetImageAddress(handle, 0, image.data()) == InvalidHandle, "CursorSetImageAddress accepted invalid handle");
        Require(sceVideoOutCursorSetPosition(handle, 0, 100, 200) == InvalidHandle, "CursorSetPosition did not reject invalid handle");
        Require(sceVideoOutCursorSetHotSpot(handle, 0, 4, 8) == InvalidHandle, "CursorSetHotSpot did not reject invalid handle");
        Require(sceVideoOutCursorSet2xMagnify(handle, 0, 1) == InvalidHandle, "CursorSet2xMagnify did not reject invalid handle");
        Require(sceVideoOutCursorIsUpdatePending(handle, 0) == InvalidHandle, "CursorIsUpdatePending did not reject invalid handle");

        Require(sceVideoOutSysCursorEnable(handle, 0, nullptr) == InvalidHandle, "SysCursorEnable did not reject invalid handle");
        Require(sceVideoOutSysCursorEnable(handle, 0, unmapped) == InvalidHandle, "SysCursorEnable did not reject invalid handle before unmapped address");
        Require(sceVideoOutSysCursorEnable(handle, 0, image.data()) == InvalidHandle, "SysCursorEnable accepted invalid handle");
        Require(sceVideoOutSysCursorDisable(handle, 0) == InvalidHandle, "SysCursorDisable did not reject invalid handle");
        Require(sceVideoOutSysCursorSetPosition(handle, 0, 10, 20) == InvalidHandle, "SysCursorSetPosition did not reject invalid handle");
        Require(sceVideoOutSysCursorIsUpdatePending(handle, 0) == InvalidHandle, "SysCursorIsUpdatePending did not reject invalid handle");
        Require(errno == EAGAIN, "Cursor exports clobbered errno");
    }
}

void TestSysEventExports() {
    KernelEqueue eq = NullEqueue;
    Require(sceKernelCreateEqueue(&eq, "videoout_slice1") == 0 && eq != NullEqueue, "failed to create test equeue");

    for (const int handle : {-1, 0, 99}) {
        Require(sceVideoOutSysAddSetModeEvent(eq, handle, nullptr) == InvalidHandle, "SysAddSetModeEvent accepted invalid handle");
        Require(sceVideoOutSysAddFlipEvent(eq, handle, nullptr) == InvalidHandle, "SysAddFlipEvent accepted invalid handle");
        Require(sceVideoOutSysDeleteFlipEvent(eq, handle) == InvalidHandle, "SysDeleteFlipEvent accepted invalid handle");
        Require(sceVideoOutSysAddVblankEvent(eq, handle, nullptr) == InvalidHandle, "SysAddVblankEvent accepted invalid handle");
        Require(sceVideoOutSysDeleteVblankEvent(eq, handle) == InvalidHandle, "SysDeleteVblankEvent accepted invalid handle");
    }

    Require(sceVideoOutSysAddSetModeEvent(NullEqueue, -1, nullptr) == InvalidHandle, "SysAddSetModeEvent checked equeue before handle");
    Require(sceVideoOutSysAddFlipEvent(NullEqueue, -1, nullptr) == InvalidHandle, "SysAddFlipEvent checked equeue before handle");
    Require(sceVideoOutSysDeleteFlipEvent(NullEqueue, -1) == InvalidHandle, "SysDeleteFlipEvent checked equeue before handle");
    Require(sceVideoOutSysAddVblankEvent(NullEqueue, -1, nullptr) == InvalidHandle, "SysAddVblankEvent checked equeue before handle");
    Require(sceVideoOutSysDeleteVblankEvent(NullEqueue, -1) == InvalidHandle, "SysDeleteVblankEvent checked equeue before handle");

    for (const int badIndex : {-1, 2, 99}) {
        Require(sceVideoOutSysAddVblankEvent2(eq, badIndex, nullptr) == InvalidValue, "SysAddVblankEvent2 accepted invalid index");
        Require(sceVideoOutSysDeleteVblankEvent2(eq, badIndex) == InvalidValue, "SysDeleteVblankEvent2 accepted invalid index");
        Require(sceVideoOutSysAddVblankEvent2(NullEqueue, badIndex, nullptr) == InvalidValue, "SysAddVblankEvent2 checked equeue before index");
        Require(sceVideoOutSysDeleteVblankEvent2(NullEqueue, badIndex) == InvalidValue, "SysDeleteVblankEvent2 checked equeue before index");
    }

    for (const int validIndex : {0, 1}) {
        const int addRes = sceVideoOutSysAddVblankEvent2(eq, validIndex, nullptr);
        const int delRes = sceVideoOutSysDeleteVblankEvent2(eq, validIndex);
        Require(addRes == InvalidHandle, "SysAddVblankEvent2 did not reject unopened port");
        Require(delRes == InvalidHandle, "SysDeleteVblankEvent2 did not reject unopened port");
        const int nullAddRes = sceVideoOutSysAddVblankEvent2(NullEqueue, validIndex, nullptr);
        const int nullDelRes = sceVideoOutSysDeleteVblankEvent2(NullEqueue, validIndex);
        Require(nullAddRes == InvalidHandle || nullAddRes == InvalidEventQueue, "SysAddVblankEvent2 returned unexpected error for null equeue");
        Require(nullDelRes == InvalidHandle || nullDelRes == InvalidEventQueue, "SysDeleteVblankEvent2 returned unexpected error for null equeue");
    }

    Require(sceKernelDeleteEqueue(eq) == 0, "failed to delete test equeue");
}

void TestSysOutputAndStatusExports() {
    for (const int handle : {-1, 0, 99}) {
        Require(sceVideoOutSysClose(handle) == InvalidHandle, "SysClose accepted invalid handle");
    }

    VideoOutFlipStatus flipStatus{};
    VideoOutVblankStatus vblankStatus{};
    VideoOutResolutionStatus resolutionStatus{};
    VideoOutOutputStatus outputStatus{};
    VideoOutOutputOptions options{};
    Require(sceVideoOutInitializeOutputOptions(&options) == 0, "InitializeOutputOptions failed");

    Require(sceVideoOutSysGetFlipStatus(-1, nullptr) == InvalidAddress, "SysGetFlipStatus did not reject nullptr");
    Require(sceVideoOutSysGetFlipStatus(-1, &flipStatus) == InvalidHandle, "SysGetFlipStatus accepted invalid handle");

    Require(sceVideoOutSysGetVblankStatus(-1, nullptr) == InvalidAddress, "SysGetVblankStatus did not reject nullptr");
    Require(sceVideoOutSysGetVblankStatus(-1, &vblankStatus) == InvalidHandle, "SysGetVblankStatus accepted invalid handle");

    Require(sceVideoOutSysGetVblankStatus2(0, nullptr) == InvalidAddress, "SysGetVblankStatus2 did not reject nullptr");
    Require(sceVideoOutSysGetVblankStatus2(-1, &vblankStatus) == InvalidValue, "SysGetVblankStatus2 accepted negative index");
    Require(sceVideoOutSysGetVblankStatus2(2, &vblankStatus) == InvalidValue, "SysGetVblankStatus2 accepted out-of-range index");
    Require(sceVideoOutSysGetVblankStatus2(0, &vblankStatus) == InvalidHandle, "SysGetVblankStatus2 accepted unopened port 0");
    Require(sceVideoOutSysGetVblankStatus2(1, &vblankStatus) == InvalidHandle, "SysGetVblankStatus2 accepted unopened port 1");

    Require(sceVideoOutSysGetResolutionStatus(-1, nullptr) == InvalidAddress, "SysGetResolutionStatus did not reject nullptr");
    Require(sceVideoOutSysGetResolutionStatus(-1, &resolutionStatus) == InvalidHandle, "SysGetResolutionStatus accepted invalid handle");

    Require(sceVideoOutSysGetResolutionStatus2(0, nullptr) == InvalidAddress, "SysGetResolutionStatus2 did not reject nullptr");
    Require(sceVideoOutSysGetResolutionStatus2(-1, &resolutionStatus) == InvalidValue, "SysGetResolutionStatus2 accepted negative index");
    Require(sceVideoOutSysGetResolutionStatus2(2, &resolutionStatus) == InvalidValue, "SysGetResolutionStatus2 accepted out-of-range index");
    Require(sceVideoOutSysGetResolutionStatus2(0, &resolutionStatus) == InvalidHandle, "SysGetResolutionStatus2 accepted unopened port 0");
    Require(sceVideoOutSysGetResolutionStatus2(1, &resolutionStatus) == InvalidHandle, "SysGetResolutionStatus2 accepted unopened port 1");

    Require(sceVideoOutSysGetOutputStatus(-1, nullptr) == InvalidAddress, "SysGetOutputStatus did not reject nullptr");
    Require(sceVideoOutSysGetOutputStatus(-1, &outputStatus) == InvalidHandle, "SysGetOutputStatus accepted invalid handle");

    auto* const unmappedOptions = reinterpret_cast<const VideoOutOutputOptions*>(Unmapped);
    Require(sceVideoOutSysIsOutputSupported(-1, 0u, &options, nullptr, 0) == InvalidHandle, "SysIsOutputSupported accepted invalid handle");
    Require(sceVideoOutSysIsOutputSupported(-1, 1u, unmappedOptions, nullptr, 0) == InvalidHandle, "SysIsOutputSupported accepted invalid handle with unmapped options");
    Require(sceVideoOutSysConfigureOutput(-1, 0u, &options, nullptr, 0) == InvalidHandle, "SysConfigureOutput accepted invalid handle");
    Require(sceVideoOutSysConfigureOutput(-1, 1u, unmappedOptions, nullptr, 0) == InvalidHandle, "SysConfigureOutput accepted invalid handle with unmapped options");
}

void TestDriverBufferLabelExports() {
    std::uintptr_t address = 0;
    Require(sceVideoOutDriverGetBufferLabelAddress(-1, nullptr) == InvalidAddress, "DriverGetBufferLabelAddress did not reject nullptr");
    Require(sceVideoOutDriverGetBufferLabelAddress(-1, &address) == InvalidHandle, "DriverGetBufferLabelAddress accepted invalid handle");
    Require(sceVideoOutDriverGetBufferLabelAddress(0, &address) == InvalidHandle, "DriverGetBufferLabelAddress accepted handle 0");

    for (const int handle : {-1, 0, 99}) {
        Require(sceVideoOutDriverIncrementBufferLabel(handle, 0) == InvalidHandle, "DriverIncrementBufferLabel accepted invalid handle");
        Require(sceVideoOutDriverDecrementBufferLabel(handle, 0) == InvalidHandle, "DriverDecrementBufferLabel accepted invalid handle");
        Require(sceVideoOutDriverResetBufferLabel(handle, 0) == InvalidHandle, "DriverResetBufferLabel accepted invalid handle");
        Require(sceVideoOutDriverIncrementBufferLabel(handle, -1) == InvalidHandle, "DriverIncrementBufferLabel checked index before handle");
        Require(sceVideoOutDriverDecrementBufferLabel(handle, 16) == InvalidHandle, "DriverDecrementBufferLabel checked index before handle");
        Require(sceVideoOutDriverResetBufferLabel(handle, 16) == InvalidHandle, "DriverResetBufferLabel checked index before handle");
    }
}

}

int main() {
    VideoOutTestEnvironment environment;
    TestConfigureOptionsInitialize();
    TestSysGetPipelineStatus();
    TestCursorExportsInvalidHandles();
    TestSysEventExports();
    TestSysOutputAndStatusExports();
    TestDriverBufferLabelExports();
    std::puts("VideoOut Slice 1 exports tests passed");
    return 0;
}
