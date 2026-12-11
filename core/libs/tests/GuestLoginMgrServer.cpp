#include "prx/libSceLoginMgrServer/libSceLoginMgrServer.hpp"
#include "prx/libc/include/General.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool value) {
    if (!value) std::abort();
}

constexpr int kErrNotInitialized = static_cast<int>(0x813E0001u);
constexpr int kErrAlreadyInitialized = static_cast<int>(0x813E0002u);
constexpr int kErrInvalidArgument = static_cast<int>(0x813E0003u);

class ReadOnlyPage {
public:
    ReadOnlyPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size_ = static_cast<std::size_t>(info.dwPageSize);
        ptr_ = VirtualAlloc(nullptr, size_, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Require(ptr_ != nullptr);
        *static_cast<bool*>(ptr_) = true;
        DWORD oldProtect = 0;
        Require(VirtualProtect(ptr_, size_, PAGE_READONLY, &oldProtect) != 0);
#else
        const long pageSize = sysconf(_SC_PAGESIZE);
        Require(pageSize > 0);
        size_ = static_cast<std::size_t>(pageSize);
        ptr_ = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(ptr_ != MAP_FAILED);
        *static_cast<bool*>(ptr_) = true;
        Require(mprotect(ptr_, size_, PROT_READ) == 0);
#endif
    }

    ~ReadOnlyPage() {
#ifdef _WIN32
        if (ptr_ != nullptr) {
            VirtualFree(ptr_, 0, MEM_RELEASE);
        }
#else
        if (ptr_ != nullptr && ptr_ != MAP_FAILED) {
            munmap(ptr_, size_);
        }
#endif
    }

    bool* Pointer() const {
        return static_cast<bool*>(ptr_);
    }

private:
    void* ptr_ = nullptr;
    std::size_t size_ = 0;
};

void CheckIsRequestedCdlgClose(const ReadOnlyPage& readOnlyPage) {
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

    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(readOnlyPage.Pointer()) == kErrInvalidArgument);
    Require(errno == EAGAIN);
    Require(*readOnlyPage.Pointer() == true);

    bool requested = true;
    errno = EAGAIN;
    Require(sceLoginMgrServerIsRequestedCdlgClose(&requested) == 0);
    Require(errno == EAGAIN);
    Require(requested == false);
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

void CheckConcurrentAccess() {
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop.load()) {
            bool requested = true;
            Require(sceLoginMgrServerIsRequestedCdlgClose(&requested) == 0);
            Require(requested == false);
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
    ReadOnlyPage readOnlyPage;

    CheckUninitializedExports();
    CheckIsRequestedCdlgClose(readOnlyPage);

    Require(sceLoginMgrServerInitialize() == 0);
    Require(sceLoginMgrServerInitialize() == kErrAlreadyInitialized);
    CheckIsRequestedCdlgClose(readOnlyPage);
    CheckInitializedDeferredExports();

    Require(sceLoginMgrServerTerminate() == 0);
    Require(sceLoginMgrServerTerminate() == kErrNotInitialized);
    CheckIsRequestedCdlgClose(readOnlyPage);
    CheckUninitializedExports();

    Require(sceLoginMgrServerInitialize() == 0);
    CheckInitializedDeferredExports();
    Require(sceLoginMgrServerTerminate() == 0);
    CheckUninitializedExports();

    CheckConcurrentAccess();
    return 0;
}
