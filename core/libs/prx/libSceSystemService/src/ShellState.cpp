#include "prx/libSceSystemService/include/SystemService.hpp"
#include "prx/libSceSystemService/SystemService.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/KernelErrors.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {

constexpr std::size_t AppDataMaxStringLength = 4096;

struct AppDisplayState {
    std::uint32_t splashScreenState = 0;
    std::uint32_t psStoreIconLayout = 0;
    std::uint32_t psStoreIconState = 0;
    std::uint32_t systemBgState = 0;
    std::uint32_t systemBgWaveColor = 0;
    std::uint32_t systemBgWaveState = 0;
};

struct DeviceIndexBehaviorState {
    std::uint32_t behavior = 0;
    std::int32_t userId = -1;
    std::uint32_t scene = 0;
};

std::mutex uiStatusMutex;
std::uint64_t uiStatus = 0;

std::atomic<bool> gnmCompositorOnScreenProfilerFlag{false};
std::atomic<std::uint8_t> iduMode{0};
std::atomic<std::int32_t> runLevel{0};
std::atomic<int> cameraCalibrationVersion{0};

std::mutex appDisplayMutex;
std::unordered_map<std::int32_t, AppDisplayState> appDisplayStates;

std::mutex appDataMutex;
std::unordered_map<std::string, std::string> appDataStore;

std::mutex deviceIndexMutex;
DeviceIndexBehaviorState deviceIndexBehavior;

std::mutex powerLockMutex;
std::uint32_t powerLockDepth = 0;

template<typename TValue>
int CopyOutScalar(TValue* destination, TValue value) {
    if (destination == nullptr) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(destination, &value, sizeof(value));
    errno = savedErrno;
    return copied ? SYSTEM_SERVICE_OK : SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
}

AppDisplayState ReadAppDisplayState(std::int32_t appId) {
    std::lock_guard lock(appDisplayMutex);
    const auto it = appDisplayStates.find(appId);
    return it == appDisplayStates.end() ? AppDisplayState{} : it->second;
}

}

extern "C" {

int APS5_VABI sceShellCoreUtilGetUIStatus(std::uint64_t* status) {
    std::uint64_t current = 0;
    {
        std::lock_guard lock(uiStatusMutex);
        current = uiStatus;
    }
    return CopyOutScalar(status, current);
}

int APS5_VABI sceShellCoreUtilSetUIStatus(std::uint64_t status, std::uint64_t mask) {
    std::lock_guard lock(uiStatusMutex);
    uiStatus = (uiStatus & ~mask) | (status & mask);
    return SYSTEM_SERVICE_OK;
}

bool APS5_VABI sceShellCoreUtilGetGnmCompositorOnScreenProfilerFlag() {
    return gnmCompositorOnScreenProfilerFlag.load(std::memory_order_relaxed);
}

int APS5_VABI sceShellCoreUtilSetGnmCompositorOnScreenProfilerFlag(std::int32_t enabled) {
    gnmCompositorOnScreenProfilerFlag.store(enabled != 0, std::memory_order_relaxed);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilSetSplashScreenState(std::uint32_t state) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].splashScreenState = state;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetSplashScreenState(std::int32_t appId) {
    return static_cast<int>(ReadAppDisplayState(appId).splashScreenState);
}

int APS5_VABI sceShellCoreUtilSetPsStoreIconLayout(std::uint32_t layout) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].psStoreIconLayout = layout;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetPsStoreIconLayout(std::int32_t appId) {
    return static_cast<int>(ReadAppDisplayState(appId).psStoreIconLayout);
}

int APS5_VABI sceShellCoreUtilSetPsStoreIconState(std::uint32_t state) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].psStoreIconState = state;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetPsStoreIconState(std::int32_t appId) {
    return static_cast<int>(ReadAppDisplayState(appId).psStoreIconState);
}

int APS5_VABI sceShellCoreUtilSetSystemBGState(std::uint32_t state) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].systemBgState = state;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetSystemBGState(std::int32_t appId, std::uint32_t* state) {
    return CopyOutScalar(state, ReadAppDisplayState(appId).systemBgState);
}

int APS5_VABI sceShellCoreUtilSetSystemBGWaveColor(std::uint32_t color) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].systemBgWaveColor = color;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetSystemBGWaveColor(std::int32_t appId, std::uint32_t* color) {
    return CopyOutScalar(color, ReadAppDisplayState(appId).systemBgWaveColor);
}

int APS5_VABI sceShellCoreUtilSetSystemBGWaveState(std::uint32_t state) {
    std::lock_guard lock(appDisplayMutex);
    appDisplayStates[SYSTEM_SERVICE_RUNNING_APP_ID].systemBgWaveState = state;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetSystemBGWaveState(std::int32_t appId, std::uint32_t* state) {
    return CopyOutScalar(state, ReadAppDisplayState(appId).systemBgWaveState);
}

int APS5_VABI sceShellCoreUtilSetIDUMode(std::uint8_t mode) {
    iduMode.store(mode, std::memory_order_relaxed);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetIDUMode(std::uint8_t* mode) {
    return CopyOutScalar(mode, iduMode.load(std::memory_order_relaxed));
}

int APS5_VABI sceShellCoreUtilIsIDUState() {
    return iduMode.load(std::memory_order_relaxed) != 0 ? 1 : 0;
}

int APS5_VABI sceShellCoreUtilChangeRunLevel(std::int32_t level) {
    runLevel.store(level, std::memory_order_relaxed);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetRunLevel() {
    return runLevel.load(std::memory_order_relaxed);
}

int APS5_VABI sceShellCoreUtilIncrementVersionNumberOfCameraCalibrationData() {
    cameraCalibrationVersion.fetch_add(1, std::memory_order_relaxed);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetVersionNumberOfCameraCalibrationData() {
    return cameraCalibrationVersion.load(std::memory_order_relaxed);
}

int APS5_VABI sceSystemServiceGetVersionNumberOfCameraCalibrationData() {
    return sceShellCoreUtilGetVersionNumberOfCameraCalibrationData();
}

int APS5_VABI sceShellCoreUtilSetAppData(const char* key, const char* value) {
    if (key == nullptr || value == nullptr) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    std::string localKey;
    std::string localValue;
    const int savedErrno = errno;
    const int keyErr = CopyGuestString_nid_no_patch(key, AppDataMaxStringLength, localKey);
    const int valueErr = keyErr == 0 ? CopyGuestString_nid_no_patch(value, AppDataMaxStringLength, localValue) : keyErr;
    errno = savedErrno;
    if (keyErr != 0 || valueErr != 0 || localKey.empty()) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(appDataMutex);
    appDataStore[std::move(localKey)] = std::move(localValue);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetAppData(const char* key, void* data, std::int32_t capacity, std::int32_t* size) {
    if (key == nullptr || capacity < 0 || (capacity > 0 && data == nullptr) || (capacity == 0 && size == nullptr)) {
        return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    std::string localKey;
    const int savedErrno = errno;
    const int keyErr = CopyGuestString_nid_no_patch(key, AppDataMaxStringLength, localKey);
    errno = savedErrno;
    if (keyErr != 0 || localKey.empty()) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    std::string value;
    {
        std::lock_guard lock(appDataMutex);
        const auto it = appDataStore.find(localKey);
        if (it == appDataStore.end()) return SCE_KERNEL_ERROR_ENOENT;
        value = it->second;
    }
    const std::int32_t valueSize = static_cast<std::int32_t>(value.size());
    if (size != nullptr) {
        const bool copiedSize = GuestCopyOut_nid_no_patch(size, &valueSize, sizeof(valueSize));
        errno = savedErrno;
        if (!copiedSize) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    if (capacity == 0) return SYSTEM_SERVICE_OK;
    if (static_cast<std::size_t>(capacity) < value.size()) return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    const std::size_t copyBytes = static_cast<std::size_t>(capacity) > value.size() ? value.size() + 1 : value.size();
    bool copiedData = true;
    if (copyBytes > 0) {
        copiedData = GuestCopyOut_nid_no_patch(data, value.c_str(), copyBytes);
        errno = savedErrno;
    }
    return copiedData ? SYSTEM_SERVICE_OK : SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
}

int APS5_VABI sceShellCoreUtilClearAppData() {
    std::lock_guard lock(appDataMutex);
    appDataStore.clear();
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilSetDeviceIndexBehavior(std::uint32_t behavior, std::int32_t userId, std::uint8_t scene) {
    std::lock_guard lock(deviceIndexMutex);
    deviceIndexBehavior.behavior = behavior;
    deviceIndexBehavior.userId = userId;
    deviceIndexBehavior.scene = static_cast<std::uint32_t>(scene);
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetDeviceIndexBehavior(std::uint32_t* behavior, std::int32_t* userId, std::uint32_t* scene) {
    if (behavior == nullptr && userId == nullptr && scene == nullptr) {
        return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    DeviceIndexBehaviorState snapshot;
    {
        std::lock_guard lock(deviceIndexMutex);
        snapshot = deviceIndexBehavior;
    }
    const int savedErrno = errno;
    if (behavior != nullptr && !GuestCopyOut_nid_no_patch(behavior, &snapshot.behavior, sizeof(snapshot.behavior))) {
        errno = savedErrno;
        return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    if (userId != nullptr && !GuestCopyOut_nid_no_patch(userId, &snapshot.userId, sizeof(snapshot.userId))) {
        errno = savedErrno;
        return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    if (scene != nullptr && !GuestCopyOut_nid_no_patch(scene, &snapshot.scene, sizeof(snapshot.scene))) {
        errno = savedErrno;
        return SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    errno = savedErrno;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilGetDeviceIndexBehaviorWithTimeout(std::uint32_t* behavior, std::int32_t* userId, std::uint32_t* scene, std::uint8_t) {
    return sceShellCoreUtilGetDeviceIndexBehavior(behavior, userId, scene);
}

int APS5_VABI sceShellCoreUtilEnterPowerLockSection() {
    std::lock_guard lock(powerLockMutex);
    ++powerLockDepth;
    return SYSTEM_SERVICE_OK;
}

int APS5_VABI sceShellCoreUtilLeavePowerLockSection() {
    std::lock_guard lock(powerLockMutex);
    if (powerLockDepth == 0) return SCE_KERNEL_ERROR_EBUSY;
    --powerLockDepth;
    return SYSTEM_SERVICE_OK;
}

}
