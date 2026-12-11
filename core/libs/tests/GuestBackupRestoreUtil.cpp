#include "prx/libSceBackupRestoreUtil/libSceBackupRestoreUtil.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif // _WIN32

namespace {

constexpr int NotInitialized = static_cast<int>(0x81300000u);
constexpr int AlreadyInitialized = static_cast<int>(0x81300001u);
constexpr int InvalidArgument = static_cast<int>(0x81300002u);

void ClobberErrno(std::uintptr_t, std::size_t) {
    errno = EACCES;
}

void Require(bool value) {
    if (!value) std::abort();
}

void RequireAllOperationsReturn(int expected) {
    Require(sceBackupRestoreUtilGetBackupParam() == expected);
    Require(sceBackupRestoreUtilBackupData() == expected);
    Require(sceBackupRestoreUtilGetBackupProgress() == expected);
    Require(sceBackupRestoreUtilRestoreData() == expected);
    Require(sceBackupRestoreUtilGetRestoreProgress() == expected);
    Require(sceBackupRestoreUtilGetBackupDataInfo() == expected);
    Require(sceBackupRestoreUtilCancelGetRequiredSize() == expected);
    Require(sceBackupRestoreUtilCancelGetTitles() == expected);
    Require(sceBackupRestoreUtilPrepareBackup() == expected);
    Require(sceBackupRestoreUtilGetBackupTelemetryInfo() == expected);
    Require(sceBackupRestoreUtilGetRestoreTelemetryInfo() == expected);
    Require(sceBackupRestoreUtilCancelCalcRequiredSize() == expected);
    Require(sceBackupRestoreUtilCalcRequiredSize() == expected);
    Require(sceBackupRestoreUtilCancelBackupData() == expected);
    Require(sceBackupRestoreUtilCancelRestoreData() == expected);
    Require(sceBackupRestoreUtilDeleteBackupData() == expected);
    Require(sceBackupRestoreUtilGetRequiredSize() == expected);
    Require(sceBackupRestoreUtilGetRestoreFailedTitles() == expected);
    Require(sceBackupRestoreUtilGetTitles() == expected);
}

template <typename Fn>
void RequireThrowsNotImplemented(Fn fn, const char* expectedName) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    bool caught = false;
    try {
        (void)fn();
    } catch (const std::runtime_error& error) {
        caught = std::string(error.what()) == (std::string(expectedName) + " not implemented");
    }
    Require(caught);
    Require(NotImplementedCalls_nid_no_patch() == before + 1);
}

void RequireAllOperationsThrowNotImplemented() {
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetBackupParam, "sceBackupRestoreUtilGetBackupParam");
    RequireThrowsNotImplemented(sceBackupRestoreUtilBackupData, "sceBackupRestoreUtilBackupData");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetBackupProgress, "sceBackupRestoreUtilGetBackupProgress");
    RequireThrowsNotImplemented(sceBackupRestoreUtilRestoreData, "sceBackupRestoreUtilRestoreData");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetRestoreProgress, "sceBackupRestoreUtilGetRestoreProgress");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetBackupDataInfo, "sceBackupRestoreUtilGetBackupDataInfo");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCancelGetRequiredSize, "sceBackupRestoreUtilCancelGetRequiredSize");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCancelGetTitles, "sceBackupRestoreUtilCancelGetTitles");
    RequireThrowsNotImplemented(sceBackupRestoreUtilPrepareBackup, "sceBackupRestoreUtilPrepareBackup");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetBackupTelemetryInfo, "sceBackupRestoreUtilGetBackupTelemetryInfo");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetRestoreTelemetryInfo, "sceBackupRestoreUtilGetRestoreTelemetryInfo");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCancelCalcRequiredSize, "sceBackupRestoreUtilCancelCalcRequiredSize");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCalcRequiredSize, "sceBackupRestoreUtilCalcRequiredSize");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCancelBackupData, "sceBackupRestoreUtilCancelBackupData");
    RequireThrowsNotImplemented(sceBackupRestoreUtilCancelRestoreData, "sceBackupRestoreUtilCancelRestoreData");
    RequireThrowsNotImplemented(sceBackupRestoreUtilDeleteBackupData, "sceBackupRestoreUtilDeleteBackupData");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetRequiredSize, "sceBackupRestoreUtilGetRequiredSize");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetRestoreFailedTitles, "sceBackupRestoreUtilGetRestoreFailedTitles");
    RequireThrowsNotImplemented(sceBackupRestoreUtilGetTitles, "sceBackupRestoreUtilGetTitles");
}

void TestGuardPagePointers() {
#ifndef _WIN32
    const long pageSizeValue = sysconf(_SC_PAGESIZE);
    Require(pageSizeValue > 0);
    const std::size_t pageSize = static_cast<std::size_t>(pageSizeValue);
    void* mapping = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    auto* base = static_cast<std::uint8_t*>(mapping);
    Require(mprotect(base + pageSize, pageSize, PROT_NONE) == 0);

    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(reinterpret_cast<const BackupRestoreUtilInitParam*>(base + pageSize)) == InvalidArgument);
    Require(errno == EAGAIN);

    const std::size_t splitOffset = pageSize - (sizeof(BackupRestoreUtilInitParam) / 2);
    const std::uint64_t validSize = sizeof(BackupRestoreUtilInitParam);
    std::memcpy(base + splitOffset, &validSize, sizeof(validSize));
    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(reinterpret_cast<const BackupRestoreUtilInitParam*>(base + splitOffset)) == InvalidArgument);
    Require(errno == EAGAIN);

    Require(munmap(mapping, pageSize * 2) == 0);
#endif // _WIN32
}

} // namespace

int main() {
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);

    for (int call = 0; call < 2; ++call) {
        RequireAllOperationsReturn(NotInitialized);
        Require(sceBackupRestoreUtilTerminate() == 0);
    }

    Require(sceBackupRestoreUtilInitialize(nullptr) == InvalidArgument);

    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(reinterpret_cast<const BackupRestoreUtilInitParam*>(std::uintptr_t{0x10})) == InvalidArgument);
    Require(errno == EAGAIN);

    TestGuardPagePointers();

    for (std::uint64_t badSize : std::array<std::uint64_t, 6>{
             std::uint64_t{0}, std::uint64_t{8}, std::uint64_t{0x0f},
             std::uint64_t{0x11}, std::uint64_t{0x100}, std::uint64_t{0x100000010ull}}) {
        BackupRestoreUtilInitParam badParam{badSize, 0};
        errno = EAGAIN;
        Require(sceBackupRestoreUtilInitialize(&badParam) == InvalidArgument);
        Require(errno == EAGAIN);
    }

    BackupRestoreUtilInitParam nonZeroReserved{sizeof(BackupRestoreUtilInitParam), 1};
    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(&nonZeroReserved) == InvalidArgument);
    Require(errno == EAGAIN);

    RequireAllOperationsReturn(NotInitialized);

    BackupRestoreUtilInitParam validParam{sizeof(BackupRestoreUtilInitParam), 0};
    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(&validParam) == 0);
    Require(errno == EAGAIN);

    RequireAllOperationsThrowNotImplemented();

    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(&validParam) == AlreadyInitialized);
    Require(errno == EAGAIN);

    Require(sceBackupRestoreUtilInitialize(nullptr) == InvalidArgument);
    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(reinterpret_cast<const BackupRestoreUtilInitParam*>(std::uintptr_t{0x10})) == InvalidArgument);
    Require(errno == EAGAIN);
    BackupRestoreUtilInitParam badSizeAfterInit{0, 0};
    Require(sceBackupRestoreUtilInitialize(&badSizeAfterInit) == InvalidArgument);
    Require(sceBackupRestoreUtilInitialize(&nonZeroReserved) == InvalidArgument);

    Require(sceBackupRestoreUtilTerminate() == 0);
    Require(sceBackupRestoreUtilTerminate() == 0);
    RequireAllOperationsReturn(NotInitialized);

    errno = EAGAIN;
    Require(sceBackupRestoreUtilInitialize(&validParam) == 0);
    Require(errno == EAGAIN);
    RequireAllOperationsThrowNotImplemented();

    Require(sceBackupRestoreUtilTerminate() == 0);
    RequireAllOperationsReturn(NotInitialized);

    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    return 0;
}
