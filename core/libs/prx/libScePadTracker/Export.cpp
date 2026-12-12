#include "prx/libScePadTracker/include/Api.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

namespace {

constexpr int PAD_TRACKER_ERROR_NOT_INITIALIZED = static_cast<int>(0x80c40001u);
constexpr int PAD_TRACKER_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x80c40002u);
constexpr int PAD_TRACKER_ERROR_INVALID_ARG = static_cast<int>(0x80c40003u);
constexpr int PAD_TRACKER_ERROR_HANDLE_NOT_FOUND = static_cast<int>(0x80c40004u);
constexpr std::uintptr_t MemoryAlignment = 0x4000;
constexpr std::size_t UpdateRecordSize = 0x40;
constexpr std::size_t TrackerStateSize = 0x18;
constexpr std::size_t MaxTrackedHandles = 4;
constexpr std::size_t UpdateHandleBytes = MaxTrackedHandles * sizeof(std::int32_t);
static_assert(UpdateHandleBytes + TrackerStateSize <= UpdateRecordSize);

struct TrackedPadSlot {
    bool active = false;
    std::int32_t handle = -1;
    std::array<std::uint8_t, TrackerStateSize> state{};
};

std::mutex trackerMutex;
bool trackerInitialized = false;
std::array<std::uint8_t, UpdateRecordSize> lastUpdateRecord{};
std::uint64_t updateCount = 0;
std::array<TrackedPadSlot, MaxTrackedHandles> trackedHandles{};

bool ValidMemory(const void* memory) {
    return memory != nullptr && (reinterpret_cast<std::uintptr_t>(memory) & (MemoryAlignment - 1)) == 0;
}

bool CopyInGuest(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return copied;
}

bool CopyOutGuest(void* destination, const void* source, std::size_t bytes) {
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return copied;
}

bool IsValidGuestWrite(void* pointer, std::size_t size) {
    if (pointer == nullptr) return false;
    const std::size_t checkedSize = size != 0 ? size : 1;
    const int savedErrno = errno;
    const GuestArena::HostWrite guard(pointer, checkedSize);
    const bool writable = guard.Open() && GuestWritable_nid_no_patch(pointer, checkedSize);
    errno = savedErrno;
    return writable;
}

void ResetTrackerState() {
    lastUpdateRecord.fill(0);
    updateCount = 0;
    for (auto& slot : trackedHandles) {
        slot.active = false;
        slot.handle = -1;
        slot.state.fill(0);
    }
}

}

extern "C" {

int APS5_VABI scePadTrackerCalibrate(void) {
    std::lock_guard lock(trackerMutex);
    return trackerInitialized ? 0 : PAD_TRACKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePadTrackerGetWorkingMemorySize(std::uint32_t* first, std::uint32_t* second) {
    if (first == nullptr || second == nullptr) return PAD_TRACKER_ERROR_INVALID_ARG;
    std::uint32_t originalFirst = 0;
    const int savedErrno = errno;
    const bool readableFirst = GuestCopyIn_nid_no_patch(&originalFirst, first, sizeof(originalFirst));
    const std::uint32_t memorySize = 0x800000;
    const bool copiedFirst = GuestCopyOut_nid_no_patch(first, &memorySize, sizeof(memorySize));
    const bool copiedSecond = copiedFirst ? GuestCopyOut_nid_no_patch(second, &memorySize, sizeof(memorySize)) : false;
    if (copiedFirst && !copiedSecond && readableFirst) {
        GuestCopyOut_nid_no_patch(first, &originalFirst, sizeof(originalFirst));
    }
    errno = savedErrno;
    if (!copiedFirst || !copiedSecond) return PAD_TRACKER_ERROR_INVALID_ARG;
    return 0;
}

int APS5_VABI scePadTrackerInit(void* firstMemory, void* secondMemory, std::int32_t first, std::int32_t second) {
    if (!ValidMemory(firstMemory) || !ValidMemory(secondMemory)) return PAD_TRACKER_ERROR_INVALID_ARG;
    if (first < 0 || first > 6 || second < 0 || second > 7) return PAD_TRACKER_ERROR_INVALID_ARG;
    std::lock_guard lock(trackerMutex);
    if (trackerInitialized) return PAD_TRACKER_ERROR_ALREADY_INITIALIZED;
    ResetTrackerState();
    trackerInitialized = true;
    return 0;
}

int APS5_VABI scePadTrackerReadState(std::int32_t handle, void* state) {
    std::lock_guard lock(trackerMutex);
    if (!trackerInitialized) return PAD_TRACKER_ERROR_NOT_INITIALIZED;
    if (state == nullptr || !IsValidGuestWrite(state, TrackerStateSize)) return PAD_TRACKER_ERROR_INVALID_ARG;
    if (handle > 0) {
        for (const auto& slot : trackedHandles) {
            if (slot.active && slot.handle == handle) {
                return CopyOutGuest(state, slot.state.data(), slot.state.size()) ? 0 : PAD_TRACKER_ERROR_INVALID_ARG;
            }
        }
    }
    return PAD_TRACKER_ERROR_HANDLE_NOT_FOUND;
}

int APS5_VABI scePadTrackerTerm(void) {
    std::lock_guard lock(trackerMutex);
    if (!trackerInitialized) return PAD_TRACKER_ERROR_NOT_INITIALIZED;
    ResetTrackerState();
    trackerInitialized = false;
    return 0;
}

int APS5_VABI scePadTrackerUpdate(const void* data) {
    std::lock_guard lock(trackerMutex);
    if (!trackerInitialized) return PAD_TRACKER_ERROR_NOT_INITIALIZED;
    if (data == nullptr) return PAD_TRACKER_ERROR_INVALID_ARG;
    std::array<std::uint8_t, UpdateRecordSize> record{};
    if (!CopyInGuest(record.data(), data, record.size())) return PAD_TRACKER_ERROR_INVALID_ARG;
    std::array<TrackedPadSlot, MaxTrackedHandles> nextHandles{};
    std::size_t nextCount = 0;
    for (std::size_t i = 0; i < MaxTrackedHandles; ++i) {
        std::int32_t handle = 0;
        std::memcpy(&handle, record.data() + i * sizeof(std::int32_t), sizeof(handle));
        if (handle <= 0) continue;
        bool duplicate = false;
        for (std::size_t j = 0; j < nextCount; ++j) {
            if (nextHandles[j].handle == handle) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        auto& slot = nextHandles[nextCount++];
        slot.active = true;
        slot.handle = handle;
        std::memcpy(slot.state.data(), record.data() + UpdateHandleBytes, slot.state.size());
    }
    lastUpdateRecord = record;
    trackedHandles = nextHandles;
    ++updateCount;
    return 0;
}

}
