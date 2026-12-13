#include "prx/libSceBackupRestoreUtil/libSceBackupRestoreUtil.hpp"
#include "prx/libc/include/General.hpp"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace {

constexpr int NotInitialized = static_cast<int>(0x81300000u);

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

} // namespace

int main() {
    for (int call = 0; call < 2; ++call) {
        RequireAllOperationsReturn(NotInitialized);
        Require(sceBackupRestoreUtilTerminate() == 0);
    }

    RequireThrowsNotImplemented(sceBackupRestoreUtilInitialize, "sceBackupRestoreUtilInitialize");
    RequireAllOperationsReturn(NotInitialized);
    Require(sceBackupRestoreUtilTerminate() == 0);
    return 0;
}
