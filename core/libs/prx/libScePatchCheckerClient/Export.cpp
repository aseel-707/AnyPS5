#include "prx/libScePatchCheckerClient/include/Api.hpp"
#include <cstdint>
#include <cstddef>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int SCE_PATCH_CHECKER_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x80182401);
constexpr int SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED = static_cast<int>(0x80182402);

std::mutex g_mutex;
bool g_initialized = false;

} // namespace

extern "C" {

int APS5_VABI scePatchCheckerCancel() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerCheckPatch() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerCreateHandler() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerDestroyHandler() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerDisableAutoDownload() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerEnableAutoDownload() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerGetApplicableTick() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerGetPackageInfo() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerInitialize() {
    std::lock_guard lock(g_mutex);
    if (g_initialized) {
        return SCE_PATCH_CHECKER_ERROR_ALREADY_INITIALIZED;
    }
    g_initialized = true;
    return 0;
}

int APS5_VABI scePatchCheckerRequestCheckPatch() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerRequestCheckPatchByType() {
    std::lock_guard lock(g_mutex);
    return SCE_PATCH_CHECKER_ERROR_NOT_INITIALIZED;
}

int APS5_VABI scePatchCheckerTerminate() {
    std::lock_guard lock(g_mutex);
    g_initialized = false;
    return 0;
}

}
