#include "prx/libc/include/general/ExportMacros.hpp"
#include "prx/libSceLoginMgrServer/include/InventoryExports.hpp"
#include "prx/libSceLoginMgrServer/include/Api.hpp"
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

namespace {

constexpr int SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED = static_cast<int>(0x813E0001u);
constexpr int SCE_LOGIN_MGR_SERVER_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x813E0002u);
constexpr int SCE_LOGIN_MGR_SERVER_ERROR_INVALID_ARGUMENT = static_cast<int>(0x813E0003u);

std::mutex g_mutex;
std::uint32_t g_initCount = 0;
bool g_cdlgCloseRequested = false;

bool IsInitialized() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_initCount != 0;
}

} // namespace

extern "C" {

int APS5_VABI sceLoginMgrServerCheckSafetyNoticeShown() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerClearMorpheusRequiredUserId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerConvertToUserId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerCreateUser() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDestroyUser() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDialogGetAppId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDialogGetOpenParam() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDialogNotifyCloseFinished() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDialogNotifyOpenFinished() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerDialogSetResult() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerGetLogoutInfo() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerGetMorpheusRequiredUserId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerGetSharePlayAllowPadOperation() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerInitialize() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_initCount != 0) {
        return SCE_LOGIN_MGR_SERVER_ERROR_ALREADY_INITIALIZED;
    }
    g_initCount = 1;
    g_cdlgCloseRequested = false;
    return 0;
}

int APS5_VABI sceLoginMgrServerInitializeSharePlayAllowPadOperation() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerIsRequestedCdlgClose(bool* isRequested) {
    if (isRequested == nullptr) {
        return SCE_LOGIN_MGR_SERVER_ERROR_INVALID_ARGUMENT;
    }
    bool requested = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        requested = g_cdlgCloseRequested;
    }
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(isRequested, &requested, sizeof(requested));
    errno = savedErrno;
    if (!copied) {
        return SCE_LOGIN_MGR_SERVER_ERROR_INVALID_ARGUMENT;
    }
    return 0;
}

int APS5_VABI sceLoginMgrServerLoginServiceGetRequestParam() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerLoginServiceNotifyRequestFinished() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifyEasySignInFinished() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifyEasySignInUserCode() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifyHmdConnectInfo() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifySafetyNoticeShown() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifyShellUIState() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerSetLoginFlag() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerSetMorpheusAssignEnabledFlag() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerSetMorpheusRequiredUserId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerSetSharePlayMode() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerSetUserStatus() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerTerminate() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_initCount == 0) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    g_initCount = 0;
    g_cdlgCloseRequested = false;
    return 0;
}

int APS5_VABI sceLoginMgrServerUpdateUserIdRalatedToPadUniqueId() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerNotifySafetyNoticeShownForGen2Vr() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceLoginMgrServerCheckSafetyNoticeShownForGen2Vr() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}

}

extern "C" {

int APS5_VABI libSceLoginMgrServerUnknown_GzbYqYyRTBg_nid_no_patch() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("GzbYqYyRTBg", libSceLoginMgrServerUnknown_GzbYqYyRTBg_nid_no_patch);

int APS5_VABI libSceLoginMgrServerUnknown_M1h7vFE7Hm0_nid_no_patch() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("M1h7vFE7Hm0", libSceLoginMgrServerUnknown_M1h7vFE7Hm0_nid_no_patch);

int APS5_VABI libSceLoginMgrServerUnknown_NvO5e_minus_NOkXU_nid_no_patch() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("NvO5e-NOkXU", libSceLoginMgrServerUnknown_NvO5e_minus_NOkXU_nid_no_patch);

int APS5_VABI libSceLoginMgrServerUnknown_T7HQTX_minus_ylss_nid_no_patch() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("T7HQTX-ylss", libSceLoginMgrServerUnknown_T7HQTX_minus_ylss_nid_no_patch);

int APS5_VABI libSceLoginMgrServerUnknown_uD_minus_Sde_plus_R4D8_nid_no_patch() {
    if (!IsInitialized()) {
        return SCE_LOGIN_MGR_SERVER_ERROR_NOT_INITIALIZED;
    }
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("uD-Sde+R4D8", libSceLoginMgrServerUnknown_uD_minus_Sde_plus_R4D8_nid_no_patch);

}
