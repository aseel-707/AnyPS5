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

static_assert(sizeof(BackupRestoreUtilInitParam) == 0x10);

struct BackupRestoreUtilState {
    bool initialized = false;
    std::uint64_t initParamSize = 0;
};

std::mutex g_mutex;
BackupRestoreUtilState g_state{};
BackupRestoreUtilState* g_context = nullptr;

bool IsInitialized() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_context != nullptr;
}

} // namespace

extern "C" {

int APS5_VABI sceBackupRestoreUtilBackupData() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilCancelBackupData() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilCancelGetRequiredSize() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilCancelGetTitles() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilCancelRestoreData() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilDeleteBackupData() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetBackupDataInfo() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetBackupParam() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetBackupProgress() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetRequiredSize() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetRestoreProgress() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetTitles() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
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
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilRestoreData() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilTerminate() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_context = nullptr;
    g_state = {};
    return 0;
}

int APS5_VABI sceBackupRestoreUtilCalcRequiredSize() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilCancelCalcRequiredSize() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetBackupTelemetryInfo() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetRestoreFailedTitles() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceBackupRestoreUtilGetRestoreTelemetryInfo() {
    if (!IsInitialized()) {
        return SCE_BACKUP_RESTORE_UTIL_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

}
