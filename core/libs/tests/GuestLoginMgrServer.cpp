#include "prx/libSceLoginMgrServer/libSceLoginMgrServer.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void Require(bool value) {
    if (!value) std::abort();
}

constexpr int kErrNotInitialized = static_cast<int>(0x813E0001u);
constexpr int kErrAlreadyInitialized = static_cast<int>(0x813E0002u);
constexpr int kErrInvalidArgument = static_cast<int>(0x813E0003u);

constexpr std::size_t kGuestBlockBytes = 65536u;
constexpr std::uint32_t kProtectionReadOnly = 0x02u;
constexpr std::uint32_t kProtectionReadWrite = 0x04u;

class GuestBoolPage {
public:
    explicit GuestBoolPage(bool readOnly) {
        Require(GuestArena::GuestArenaAvailable_nid_postfix());
        ptr_ = GuestArena::GuestArenaAllocate_nid_postfix(kGuestBlockBytes, kGuestBlockBytes);
        Require(ptr_ != nullptr);
        GuestArena::GuestArenaCommit_nid_postfix(ptr_, kGuestBlockBytes, kProtectionReadWrite, kGuestBlockBytes);
        *static_cast<bool*>(ptr_) = true;
        if (readOnly) {
            GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(ptr_), kGuestBlockBytes, kProtectionReadOnly);
        }
    }

    ~GuestBoolPage() {
        if (ptr_ != nullptr) {
            GuestArena::GuestArenaReset_nid_postfix(ptr_, kGuestBlockBytes);
            GuestArena::GuestArenaRelease_nid_postfix(ptr_, kGuestBlockBytes);
        }
    }

    GuestBoolPage(const GuestBoolPage&) = delete;
    GuestBoolPage& operator=(const GuestBoolPage&) = delete;

    bool* Pointer() const {
        return static_cast<bool*>(ptr_);
    }

private:
    void* ptr_ = nullptr;
};

void CheckIsRequestedCdlgClose(const GuestBoolPage& writablePage, const GuestBoolPage& readOnlyPage) {
    bool* unmappedLow = reinterpret_cast<bool*>(static_cast<std::uintptr_t>(0x10));
    bool* unmappedHigh = reinterpret_cast<bool*>(~std::uintptr_t{0});

    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(nullptr) == kErrInvalidArgument);
    Require(errno == EAGAIN);

    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(unmappedLow) == kErrInvalidArgument);
    Require(errno == EAGAIN);

    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(unmappedHigh) == kErrInvalidArgument);
    Require(errno == EAGAIN);

    bool hostStackValue = true;
    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(&hostStackValue) == kErrInvalidArgument);
    Require(errno == EAGAIN);
    Require(hostStackValue == true);

    auto hostHeapValue = std::make_unique<bool>(true);
    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(hostHeapValue.get()) == kErrInvalidArgument);
    Require(errno == EAGAIN);
    Require(*hostHeapValue == true);

    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(readOnlyPage.Pointer()) == kErrInvalidArgument);
    Require(errno == EAGAIN);
    Require(*readOnlyPage.Pointer() == true);

    *writablePage.Pointer() = true;
    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(writablePage.Pointer()) == 0);
    Require(errno == EAGAIN);
    Require(*writablePage.Pointer() == false);
}

void CheckUninitializedExports() {
    for (int call = 0; call < 2; ++call) {
        Require(sceLoginMgrServerCheckSafetyNoticeShown() == kErrNotInitialized);
        Require(sceLoginMgrServerClearMorpheusRequiredUserId() == kErrNotInitialized);
        Require(sceLoginMgrServerConvertToUserId() == kErrNotInitialized);
        Require(sceLoginMgrServerCreateUser() == kErrNotInitialized);
        Require(sceLoginMgrServerDestroyUser() == kErrNotInitialized);
        Require(sceLoginMgrServerDialogGetAppId() == kErrNotInitialized);
        Require(sceLoginMgrServerDialogGetOpenParam() == kErrNotInitialized);
        Require(sceLoginMgrServerDialogNotifyCloseFinished() == kErrNotInitialized);
        Require(sceLoginMgrServerDialogNotifyOpenFinished() == kErrNotInitialized);
        Require(sceLoginMgrServerDialogSetResult() == kErrNotInitialized);
        Require(sceLoginMgrServerGetLogoutInfo() == kErrNotInitialized);
        Require(sceLoginMgrServerGetMorpheusRequiredUserId() == kErrNotInitialized);
        Require(sceLoginMgrServerGetSharePlayAllowPadOperation() == kErrNotInitialized);
        Require(sceLoginMgrServerInitializeSharePlayAllowPadOperation() == kErrNotInitialized);
        Require(sceLoginMgrServerLoginServiceGetRequestParam() == kErrNotInitialized);
        Require(sceLoginMgrServerLoginServiceNotifyRequestFinished() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifyEasySignInFinished() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifyEasySignInUserCode() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifyHmdConnectInfo() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifySafetyNoticeShown() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifyShellUIState() == kErrNotInitialized);
        Require(sceLoginMgrServerSetLoginFlag() == kErrNotInitialized);
        Require(sceLoginMgrServerSetMorpheusAssignEnabledFlag() == kErrNotInitialized);
        Require(sceLoginMgrServerSetMorpheusRequiredUserId() == kErrNotInitialized);
        Require(sceLoginMgrServerSetSharePlayMode() == kErrNotInitialized);
        Require(sceLoginMgrServerSetUserStatus() == kErrNotInitialized);
        Require(sceLoginMgrServerTerminate() == kErrNotInitialized);
        Require(sceLoginMgrServerUpdateUserIdRalatedToPadUniqueId() == kErrNotInitialized);
        Require(sceLoginMgrServerNotifySafetyNoticeShownForGen2Vr() == kErrNotInitialized);
        Require(sceLoginMgrServerCheckSafetyNoticeShownForGen2Vr() == kErrNotInitialized);
        Require(libSceLoginMgrServerUnknown_GzbYqYyRTBg_nid_no_patch() == kErrNotInitialized);
        Require(libSceLoginMgrServerUnknown_M1h7vFE7Hm0_nid_no_patch() == kErrNotInitialized);
        Require(libSceLoginMgrServerUnknown_NvO5e_minus_NOkXU_nid_no_patch() == kErrNotInitialized);
        Require(libSceLoginMgrServerUnknown_T7HQTX_minus_ylss_nid_no_patch() == kErrNotInitialized);
        Require(libSceLoginMgrServerUnknown_uD_minus_Sde_plus_R4D8_nid_no_patch() == kErrNotInitialized);
    }
}

void RequireNotImplemented(int (APS5_VABI* fn)(), const char* expectedName) {
    const std::uint64_t callsBefore = NotImplementedCalls_nid_no_patch();
    bool threw = false;
    try {
        (void)fn();
    } catch (const std::runtime_error& error) {
        threw = true;
        const std::string message = error.what();
        Require(message.find(expectedName) != std::string::npos);
        Require(message.find("not implemented") != std::string::npos);
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == callsBefore + 1);
}

void CheckInitializedDeferredExports() {
    RequireNotImplemented(sceLoginMgrServerCheckSafetyNoticeShown, "sceLoginMgrServerCheckSafetyNoticeShown");
    RequireNotImplemented(sceLoginMgrServerClearMorpheusRequiredUserId, "sceLoginMgrServerClearMorpheusRequiredUserId");
    RequireNotImplemented(sceLoginMgrServerConvertToUserId, "sceLoginMgrServerConvertToUserId");
    RequireNotImplemented(sceLoginMgrServerCreateUser, "sceLoginMgrServerCreateUser");
    RequireNotImplemented(sceLoginMgrServerDestroyUser, "sceLoginMgrServerDestroyUser");
    RequireNotImplemented(sceLoginMgrServerDialogGetAppId, "sceLoginMgrServerDialogGetAppId");
    RequireNotImplemented(sceLoginMgrServerDialogGetOpenParam, "sceLoginMgrServerDialogGetOpenParam");
    RequireNotImplemented(sceLoginMgrServerDialogNotifyCloseFinished, "sceLoginMgrServerDialogNotifyCloseFinished");
    RequireNotImplemented(sceLoginMgrServerDialogNotifyOpenFinished, "sceLoginMgrServerDialogNotifyOpenFinished");
    RequireNotImplemented(sceLoginMgrServerDialogSetResult, "sceLoginMgrServerDialogSetResult");
    RequireNotImplemented(sceLoginMgrServerGetLogoutInfo, "sceLoginMgrServerGetLogoutInfo");
    RequireNotImplemented(sceLoginMgrServerGetMorpheusRequiredUserId, "sceLoginMgrServerGetMorpheusRequiredUserId");
    RequireNotImplemented(sceLoginMgrServerGetSharePlayAllowPadOperation, "sceLoginMgrServerGetSharePlayAllowPadOperation");
    RequireNotImplemented(sceLoginMgrServerInitializeSharePlayAllowPadOperation, "sceLoginMgrServerInitializeSharePlayAllowPadOperation");
    RequireNotImplemented(sceLoginMgrServerLoginServiceGetRequestParam, "sceLoginMgrServerLoginServiceGetRequestParam");
    RequireNotImplemented(sceLoginMgrServerLoginServiceNotifyRequestFinished, "sceLoginMgrServerLoginServiceNotifyRequestFinished");
    RequireNotImplemented(sceLoginMgrServerNotifyEasySignInFinished, "sceLoginMgrServerNotifyEasySignInFinished");
    RequireNotImplemented(sceLoginMgrServerNotifyEasySignInUserCode, "sceLoginMgrServerNotifyEasySignInUserCode");
    RequireNotImplemented(sceLoginMgrServerNotifyHmdConnectInfo, "sceLoginMgrServerNotifyHmdConnectInfo");
    RequireNotImplemented(sceLoginMgrServerNotifySafetyNoticeShown, "sceLoginMgrServerNotifySafetyNoticeShown");
    RequireNotImplemented(sceLoginMgrServerNotifyShellUIState, "sceLoginMgrServerNotifyShellUIState");
    RequireNotImplemented(sceLoginMgrServerSetLoginFlag, "sceLoginMgrServerSetLoginFlag");
    RequireNotImplemented(sceLoginMgrServerSetMorpheusAssignEnabledFlag, "sceLoginMgrServerSetMorpheusAssignEnabledFlag");
    RequireNotImplemented(sceLoginMgrServerSetMorpheusRequiredUserId, "sceLoginMgrServerSetMorpheusRequiredUserId");
    RequireNotImplemented(sceLoginMgrServerSetSharePlayMode, "sceLoginMgrServerSetSharePlayMode");
    RequireNotImplemented(sceLoginMgrServerSetUserStatus, "sceLoginMgrServerSetUserStatus");
    RequireNotImplemented(sceLoginMgrServerUpdateUserIdRalatedToPadUniqueId, "sceLoginMgrServerUpdateUserIdRalatedToPadUniqueId");
    RequireNotImplemented(sceLoginMgrServerNotifySafetyNoticeShownForGen2Vr, "sceLoginMgrServerNotifySafetyNoticeShownForGen2Vr");
    RequireNotImplemented(sceLoginMgrServerCheckSafetyNoticeShownForGen2Vr, "sceLoginMgrServerCheckSafetyNoticeShownForGen2Vr");
    RequireNotImplemented(libSceLoginMgrServerUnknown_GzbYqYyRTBg_nid_no_patch, "libSceLoginMgrServerUnknown_GzbYqYyRTBg_nid_no_patch");
    RequireNotImplemented(libSceLoginMgrServerUnknown_M1h7vFE7Hm0_nid_no_patch, "libSceLoginMgrServerUnknown_M1h7vFE7Hm0_nid_no_patch");
    RequireNotImplemented(libSceLoginMgrServerUnknown_NvO5e_minus_NOkXU_nid_no_patch, "libSceLoginMgrServerUnknown_NvO5e_minus_NOkXU_nid_no_patch");
    RequireNotImplemented(libSceLoginMgrServerUnknown_T7HQTX_minus_ylss_nid_no_patch, "libSceLoginMgrServerUnknown_T7HQTX_minus_ylss_nid_no_patch");
    RequireNotImplemented(libSceLoginMgrServerUnknown_uD_minus_Sde_plus_R4D8_nid_no_patch, "libSceLoginMgrServerUnknown_uD_minus_Sde_plus_R4D8_nid_no_patch");
}

void CheckConcurrentAccess(const GuestBoolPage& writablePage) {
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        bool* const requested = writablePage.Pointer();
        bool hostValue = true;
        while (!stop.load()) {
            *requested = true;
            Require(sceLoginMgrServerIsRequestedCdlgClose(requested) == 0);
            Require(*requested == false);
            Require(sceLoginMgrServerIsRequestedCdlgClose(&hostValue) == kErrInvalidArgument);
            Require(hostValue == true);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        Require(sceLoginMgrServerInitialize() == 0);
        Require(sceLoginMgrServerInitialize() == kErrAlreadyInitialized);
        Require(sceLoginMgrServerTerminate() == 0);
        Require(sceLoginMgrServerTerminate() == kErrNotInitialized);
    }
    stop.store(true);
    reader.join();
}

} // namespace

int main() {
    GuestBoolPage writablePage(false);
    GuestBoolPage readOnlyPage(true);

    CheckUninitializedExports();
    CheckIsRequestedCdlgClose(writablePage, readOnlyPage);

    Require(sceLoginMgrServerInitialize() == 0);
    Require(sceLoginMgrServerInitialize() == kErrAlreadyInitialized);
    CheckIsRequestedCdlgClose(writablePage, readOnlyPage);
    CheckInitializedDeferredExports();

    Require(sceLoginMgrServerTerminate() == 0);
    Require(sceLoginMgrServerTerminate() == kErrNotInitialized);
    CheckIsRequestedCdlgClose(writablePage, readOnlyPage);
    CheckUninitializedExports();

    Require(sceLoginMgrServerInitialize() == 0);
    CheckInitializedDeferredExports();
    Require(sceLoginMgrServerTerminate() == 0);
    CheckUninitializedExports();

    CheckConcurrentAccess(writablePage);
    return 0;
}
