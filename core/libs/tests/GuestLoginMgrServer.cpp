#include "prx/libSceLoginMgrServer/libSceLoginMgrServer.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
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

    Require(sceLoginMgrServerTerminate() == 0);
    Require(sceLoginMgrServerTerminate() == kErrNotInitialized);
    CheckIsRequestedCdlgClose(readOnlyPage);

    Require(sceLoginMgrServerInitialize() == 0);
    Require(sceLoginMgrServerTerminate() == 0);
    CheckUninitializedExports();

    CheckConcurrentAccess();
    return 0;
}
