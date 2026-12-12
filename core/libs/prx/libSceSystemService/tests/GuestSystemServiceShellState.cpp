#include "prx/libSceSystemService/include/SystemService.hpp"
#include "prx/libSceSystemService/SystemService.hpp"
#include "prx/libkernel/KernelErrors.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <source_location>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "libSceSystemService ShellState check failed at line %u\n", location.line());
    std::abort();
}

constexpr std::size_t PageSize = 4096;

void* AllocateWritableThenReadOnlyPages() {
#ifdef _WIN32
    void* pages = VirtualAlloc(nullptr, 2 * PageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD previous = 0;
    if (pages != nullptr && !VirtualProtect(static_cast<std::uint8_t*>(pages) + PageSize, PageSize, PAGE_READONLY, &previous)) {
        VirtualFree(pages, 0, MEM_RELEASE);
        return nullptr;
    }
    return pages;
#else
    void* pages = mmap(nullptr, 2 * PageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pages == MAP_FAILED) return nullptr;
    if (mprotect(static_cast<std::uint8_t*>(pages) + PageSize, PageSize, PROT_READ) != 0) {
        munmap(pages, 2 * PageSize);
        return nullptr;
    }
    return pages;
#endif
}

void FreePages(void* pages) {
#ifdef _WIN32
    VirtualFree(pages, 0, MEM_RELEASE);
#else
    munmap(pages, 2 * PageSize);
#endif
}

void TestUiStatusAndProfiler(std::uint8_t* readOnlyPage) {
    std::uint64_t status = 0xdeadbeefULL;
    Require(sceShellCoreUtilGetUIStatus(&status) == SYSTEM_SERVICE_OK && status == 0);
    Require(sceSystemServiceGetUIStatus(&status) == SYSTEM_SERVICE_OK && status == 0);
    Require(sceShellCoreUtilSetUIStatus(0x000000ff00000055ULL, 0x000000ff000000ffULL) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetUIStatus(&status) == SYSTEM_SERVICE_OK && status == 0x000000ff00000055ULL);
    Require(sceSystemServiceGetUIStatus(&status) == SYSTEM_SERVICE_OK && status == 0x000000ff00000055ULL);
    Require(sceShellCoreUtilSetUIStatus(0x00000000000000aaULL, 0x00000000000000f0ULL) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetUIStatus(&status) == SYSTEM_SERVICE_OK && status == 0x000000ff000000a5ULL);

    errno = 73;
    Require(sceShellCoreUtilGetUIStatus(nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetUIStatus(reinterpret_cast<std::uint64_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetUIStatus(reinterpret_cast<std::uint64_t*>(readOnlyPage - 4)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(errno == 73);

    Require(!sceShellCoreUtilGetGnmCompositorOnScreenProfilerFlag());
    Require(sceShellCoreUtilSetGnmCompositorOnScreenProfilerFlag(1) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetGnmCompositorOnScreenProfilerFlag());
    Require(sceShellCoreUtilSetGnmCompositorOnScreenProfilerFlag(static_cast<std::int32_t>(0x80000000u)) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetGnmCompositorOnScreenProfilerFlag());
    Require(sceShellCoreUtilSetGnmCompositorOnScreenProfilerFlag(0) == SYSTEM_SERVICE_OK);
    Require(!sceShellCoreUtilGetGnmCompositorOnScreenProfilerFlag());
}

void TestDisplayAndBgStates(std::uint8_t* readOnlyPage) {
    Require(sceShellCoreUtilGetSplashScreenState(SYSTEM_SERVICE_RUNNING_APP_ID) == 0);
    Require(sceShellCoreUtilSetSplashScreenState(2) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetSplashScreenState(SYSTEM_SERVICE_RUNNING_APP_ID) == 2);
    Require(sceShellCoreUtilGetSplashScreenState(SYSTEM_SERVICE_RUNNING_APP_ID + 1) == 0);

    Require(sceShellCoreUtilGetPsStoreIconLayout(SYSTEM_SERVICE_RUNNING_APP_ID) == 0);
    Require(sceShellCoreUtilSetPsStoreIconLayout(3) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetPsStoreIconLayout(SYSTEM_SERVICE_RUNNING_APP_ID) == 3);
    Require(sceShellCoreUtilGetPsStoreIconLayout(SYSTEM_SERVICE_RUNNING_APP_ID + 1) == 0);

    Require(sceShellCoreUtilGetPsStoreIconState(SYSTEM_SERVICE_RUNNING_APP_ID) == 0);
    Require(sceShellCoreUtilSetPsStoreIconState(1) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetPsStoreIconState(SYSTEM_SERVICE_RUNNING_APP_ID) == 1);
    Require(sceShellCoreUtilGetPsStoreIconState(SYSTEM_SERVICE_RUNNING_APP_ID + 1) == 0);

    std::uint32_t value = 99;
    Require(sceShellCoreUtilGetSystemBGState(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 0);
    Require(sceShellCoreUtilSetSystemBGState(4) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetSystemBGState(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 4);
    Require(sceShellCoreUtilGetSystemBGState(SYSTEM_SERVICE_RUNNING_APP_ID + 1, &value) == SYSTEM_SERVICE_OK && value == 0);

    Require(sceShellCoreUtilGetSystemBGWaveColor(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 0);
    Require(sceShellCoreUtilSetSystemBGWaveColor(7) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetSystemBGWaveColor(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 7);

    Require(sceShellCoreUtilGetSystemBGWaveState(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 0);
    Require(sceShellCoreUtilSetSystemBGWaveState(5) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetSystemBGWaveState(SYSTEM_SERVICE_RUNNING_APP_ID, &value) == SYSTEM_SERVICE_OK && value == 5);

    errno = 61;
    Require(sceShellCoreUtilGetSystemBGState(SYSTEM_SERVICE_RUNNING_APP_ID, nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetSystemBGState(SYSTEM_SERVICE_RUNNING_APP_ID, reinterpret_cast<std::uint32_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetSystemBGWaveColor(SYSTEM_SERVICE_RUNNING_APP_ID, nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetSystemBGWaveColor(SYSTEM_SERVICE_RUNNING_APP_ID, reinterpret_cast<std::uint32_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetSystemBGWaveState(SYSTEM_SERVICE_RUNNING_APP_ID, nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetSystemBGWaveState(SYSTEM_SERVICE_RUNNING_APP_ID, reinterpret_cast<std::uint32_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(errno == 61);
}

void TestIduRunLevelAndCameraCalibration(std::uint8_t* readOnlyPage) {
    std::uint8_t mode = 0xff;
    Require(sceShellCoreUtilGetIDUMode(&mode) == SYSTEM_SERVICE_OK && mode == 0);
    Require(sceShellCoreUtilIsIDUState() == 0);
    Require(sceShellCoreUtilSetIDUMode(2) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetIDUMode(&mode) == SYSTEM_SERVICE_OK && mode == 2);
    Require(sceShellCoreUtilIsIDUState() == 1);
    Require(sceShellCoreUtilSetIDUMode(0) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilIsIDUState() == 0);

    errno = 59;
    Require(sceShellCoreUtilGetIDUMode(nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetIDUMode(readOnlyPage) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(errno == 59);

    Require(sceShellCoreUtilGetRunLevel() == 0);
    Require(sceShellCoreUtilChangeRunLevel(3) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetRunLevel() == 3);
    Require(sceShellCoreUtilChangeRunLevel(0) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetRunLevel() == 0);

    Require(sceShellCoreUtilGetVersionNumberOfCameraCalibrationData() == 0);
    Require(sceSystemServiceGetVersionNumberOfCameraCalibrationData() == 0);
    Require(sceShellCoreUtilIncrementVersionNumberOfCameraCalibrationData() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetVersionNumberOfCameraCalibrationData() == 1);
    Require(sceSystemServiceGetVersionNumberOfCameraCalibrationData() == 1);
    Require(sceShellCoreUtilIncrementVersionNumberOfCameraCalibrationData() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetVersionNumberOfCameraCalibrationData() == 2);
}

void TestAppData(std::uint8_t* readOnlyPage) {
    char buffer[32]{};
    std::int32_t outSize = -1;
    Require(sceShellCoreUtilGetAppData("missing", buffer, sizeof(buffer), &outSize) == SCE_KERNEL_ERROR_ENOENT);

    Require(sceShellCoreUtilSetAppData("alpha", "hello") == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilSetAppData("empty", "") == SYSTEM_SERVICE_OK);

    outSize = -1;
    Require(sceShellCoreUtilGetAppData("alpha", nullptr, 0, &outSize) == SYSTEM_SERVICE_OK && outSize == 5);
    std::memset(buffer, 0x55, sizeof(buffer));
    Require(sceShellCoreUtilGetAppData("alpha", buffer, sizeof(buffer), &outSize) == SYSTEM_SERVICE_OK);
    Require(outSize == 5 && std::strcmp(buffer, "hello") == 0);

    char exact[5]{};
    Require(sceShellCoreUtilGetAppData("alpha", exact, sizeof(exact), &outSize) == SYSTEM_SERVICE_OK);
    Require(outSize == 5 && std::memcmp(exact, "hello", 5) == 0);

    outSize = -1;
    Require(sceShellCoreUtilGetAppData("alpha", buffer, 3, &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(outSize == 5);

    outSize = -1;
    Require(sceShellCoreUtilGetAppData("empty", buffer, sizeof(buffer), &outSize) == SYSTEM_SERVICE_OK);
    Require(outSize == 0 && buffer[0] == '\0');

    errno = 47;
    Require(sceShellCoreUtilSetAppData(nullptr, "x") == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilSetAppData("k", nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilSetAppData("", "x") == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilSetAppData(reinterpret_cast<const char*>(std::uintptr_t{0x10}), "x") == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilSetAppData("k", reinterpret_cast<const char*>(std::uintptr_t{0x10})) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData(nullptr, buffer, sizeof(buffer), &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("", buffer, sizeof(buffer), &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("alpha", buffer, -1, &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("alpha", nullptr, 16, &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("alpha", nullptr, 0, nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("alpha", readOnlyPage, 16, &outSize) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetAppData("alpha", buffer, sizeof(buffer), reinterpret_cast<std::int32_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(errno == 47);

    Require(sceShellCoreUtilClearAppData() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetAppData("alpha", buffer, sizeof(buffer), &outSize) == SCE_KERNEL_ERROR_ENOENT);
}

void TestDeviceIndexPowerLockPartitionAndLncTerminate(std::uint8_t* readOnlyPage) {
    std::uint32_t behavior = 99;
    std::int32_t userId = 99;
    std::uint32_t scene = 99;
    Require(sceShellCoreUtilGetDeviceIndexBehavior(&behavior, &userId, &scene) == SYSTEM_SERVICE_OK);
    Require(behavior == 0 && userId == -1 && scene == 0);

    Require(sceShellCoreUtilSetDeviceIndexBehavior(2, 0x10000000, 5) == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilGetDeviceIndexBehavior(&behavior, &userId, &scene) == SYSTEM_SERVICE_OK);
    Require(behavior == 2 && userId == 0x10000000 && scene == 5);

    behavior = 0;
    userId = 0;
    scene = 0;
    Require(sceShellCoreUtilGetDeviceIndexBehaviorWithTimeout(&behavior, &userId, &scene, 10) == SYSTEM_SERVICE_OK);
    Require(behavior == 2 && userId == 0x10000000 && scene == 5);

    std::uint32_t onlyScene = 0;
    Require(sceShellCoreUtilGetDeviceIndexBehavior(nullptr, nullptr, &onlyScene) == SYSTEM_SERVICE_OK && onlyScene == 5);

    errno = 53;
    Require(sceShellCoreUtilGetDeviceIndexBehavior(nullptr, nullptr, nullptr) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetDeviceIndexBehavior(reinterpret_cast<std::uint32_t*>(readOnlyPage), &userId, &scene) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetDeviceIndexBehavior(&behavior, reinterpret_cast<std::int32_t*>(readOnlyPage), &scene) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(sceShellCoreUtilGetDeviceIndexBehavior(&behavior, &userId, reinterpret_cast<std::uint32_t*>(readOnlyPage)) == SHELL_CORE_UTIL_ERROR_INVALID_ARGUMENT);
    Require(errno == 53);

    Require(sceShellCoreUtilLeavePowerLockSection() == SCE_KERNEL_ERROR_EBUSY);
    Require(sceShellCoreUtilEnterPowerLockSection() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilEnterPowerLockSection() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilLeavePowerLockSection() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilLeavePowerLockSection() == SYSTEM_SERVICE_OK);
    Require(sceShellCoreUtilLeavePowerLockSection() == SCE_KERNEL_ERROR_EBUSY);

    std::uint64_t effectiveTotal = 0;
    errno = 67;
    Require(sceShellCoreUtilGetEffectiveTotalSizeOfUserPartition(&effectiveTotal) == SYSTEM_SERVICE_OK);
    Require(effectiveTotal != 0);
    Require(sceShellCoreUtilGetEffectiveTotalSizeOfUserPartition(nullptr) == static_cast<int>(0x80e30005u));
    Require(sceShellCoreUtilGetEffectiveTotalSizeOfUserPartition(reinterpret_cast<std::uint64_t*>(readOnlyPage)) == static_cast<int>(0x80e30005u));
    Require(sceShellCoreUtilGetEffectiveTotalSizeOfUserPartition(reinterpret_cast<std::uint64_t*>(readOnlyPage - 4)) == static_cast<int>(0x80e30005u));
    Require(errno == 67);

#ifndef _WIN32
    const std::filesystem::path originalDir = std::filesystem::current_path();
    std::string tempDirTemplate = (std::filesystem::temp_directory_path() / "anyps5-sysservice-cwd-XXXXXX").string();
    char* createdDir = mkdtemp(tempDirTemplate.data());
    Require(createdDir != nullptr);
    Require(chdir(createdDir) == 0);
    Require(rmdir(createdDir) == 0);
    std::uint64_t failedTotal = 0x12345678ULL;
    bool threwOnMissingCwd = false;
    errno = 71;
    try {
        (void)sceShellCoreUtilGetEffectiveTotalSizeOfUserPartition(&failedTotal);
    } catch (const std::runtime_error&) {
        threwOnMissingCwd = true;
    }
    const int errnoAfterFailure = errno;
    Require(chdir(originalDir.c_str()) == 0);
    Require(threwOnMissingCwd);
    Require(errnoAfterFailure == 71);
    Require(failedTotal == 0x12345678ULL);
#endif

    Require(sceLncUtilInitialize() == SYSTEM_SERVICE_OK);
    Require(sceLncUtilTerminate() == SYSTEM_SERVICE_OK);
    Require(sceLncUtilGetAppId("PPSA00000") == LNC_UTIL_ERROR_NOT_INITIALIZED);
    Require(sceLncUtilInitialize() == SYSTEM_SERVICE_OK);
}

}

int main() {
    auto* pages = static_cast<std::uint8_t*>(AllocateWritableThenReadOnlyPages());
    Require(pages != nullptr);
    std::uint8_t* readOnlyPage = pages + PageSize;

    TestUiStatusAndProfiler(readOnlyPage);
    TestDisplayAndBgStates(readOnlyPage);
    TestIduRunLevelAndCameraCalibration(readOnlyPage);
    TestAppData(readOnlyPage);
    TestDeviceIndexPowerLockPartitionAndLncTerminate(readOnlyPage);

    FreePages(pages);
    std::puts("libSceSystemService ShellState tests passed");
    return 0;
}
