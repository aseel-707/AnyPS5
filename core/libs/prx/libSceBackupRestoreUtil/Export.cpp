#include "prx/libSceBackupRestoreUtil/include/Api.hpp"
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED = static_cast<int>(0x81300000u);
constexpr int SCE_BACKUP_RESTORE_UTIL_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x81300001u);
constexpr int SCE_BACKUP_RESTORE_UTIL_ERROR_INVALID_ARGUMENT = static_cast<int>(0x81300002u);
constexpr int SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_SUPPORTED = static_cast<int>(0x81300003u);

static_assert(sizeof(BackupRestoreUtilInitParam) == 0x10);

struct BackupRestoreUtilState {
    bool initialized = false;
    std::uint64_t initParamSize = 0;
};

std::mutex g_mutex;
BackupRestoreUtilState g_state{};
BackupRestoreUtilState* g_context = nullptr;

int RequireInitializedOrUnsupported() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_context == nullptr) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_SUPPORTED;
}

} // namespace

extern "C" {

int APS5_VABI sceBackupRestoreUtilBackupData() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilCancelBackupData() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilCancelGetRequiredSize() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilCancelGetTitles() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilCancelRestoreData() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilDeleteBackupData() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetBackupDataInfo() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetBackupParam() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetBackupProgress() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetRequiredSize() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetRestoreProgress() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetTitles() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilInitialize(const BackupRestoreUtilInitParam* param) {
    if (param == nullptr) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    BackupRestoreUtilInitParam localParam{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&localParam, param, sizeof(localParam));
    errno = savedErrno;
    if (!copied) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    if (localParam.size != sizeof(BackupRestoreUtilInitParam) || localParam.reserved != 0) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_context != nullptr) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_ALREADY_INITIALIZED;
    }
    g_state.initialized = true;
    g_state.initParamSize = localParam.size;
    g_context = &g_state;
    return 0;
}

int APS5_VABI sceBackupRestoreUtilPrepareBackup() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilRestoreData() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilTerminate() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_context = nullptr;
    g_state = {};
    return 0;
}

int APS5_VABI sceBackupRestoreUtilCalcRequiredSize() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilCancelCalcRequiredSize() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetBackupTelemetryInfo() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetRestoreFailedTitles() {
    return RequireInitializedOrUnsupported();
}

int APS5_VABI sceBackupRestoreUtilGetRestoreTelemetryInfo() {
    return RequireInitializedOrUnsupported();
}

}
