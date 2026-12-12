#include "prx/libSceSaveData/include/Api.hpp"
#include "prx/libSceSaveData.native/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "SceTypes.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>

namespace {

constexpr int SaveDataOk = 0;
constexpr int SaveDataErrorParameter = -2137063424;
constexpr int SaveDataErrorNotInitialized = -2137063423;
constexpr int SaveDataErrorBusy = -2137063421;
constexpr int SaveDataErrorNotMounted = -2137063420;
constexpr int SaveDataErrorNotFound = -2137063416;
constexpr std::uint32_t MountReadWrite = 2;
constexpr std::uint32_t MountCreate = 4;
constexpr std::uint32_t MountCreate2 = 32;

int g_failures = 0;

void Check(bool condition, const std::string& what) {
    if (condition) return;
    std::fprintf(stderr, "savedata slice1 check failed: %s\n", what.c_str());
    ++g_failures;
}

void WriteText(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    Check(static_cast<bool>(file), "writes " + path.string());
}

std::string ReadText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

void TestUninitializedErrors() {
    SceSaveDataDirName dir{};
    std::strcpy(dir.data, "uninit-save");
    SaveDataMountPs4 mount{};
    mount.user_id = 7;
    mount.dir_name = &dir;
    mount.mount_mode = MountReadWrite | MountCreate2;
    SaveDataMountResult result{};
    SaveDataMountPoint point{};
    std::strcpy(point.data, "/savedata0");
    SaveDataPrepareParam prepare{};
    SaveDataCheckBackupData check{};
    check.dir_name = &dir;
    SaveDataRestoreBackupData restore{};
    restore.dir_name = &dir;
    SaveDataDelete del{};
    del.dir_name = &dir;

    Check(sceSaveDataShutdownStart() == SaveDataErrorNotInitialized, "ShutdownStart before init");
    Check(sceSaveDataPrepareForTransferring(&point, &prepare) == SaveDataErrorNotInitialized, "PrepareForTransferring before init");
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorNotInitialized, "MountInternal before init");
    Check(sceSaveDataMountSys(&mount, &result) == SaveDataErrorNotInitialized, "MountSys before init");
    Check(sceSaveDataUmountSys(&point) == SaveDataErrorNotInitialized, "UmountSys before init");
    Check(sceSaveDataCheckBackupDataLight(&check) == SaveDataErrorNotInitialized, "CheckBackupDataLight before init");
    Check(sceSaveDataCheckBackupDataForCdlg(&check) == SaveDataErrorNotInitialized, "CheckBackupDataForCdlg before init");
    Check(sceSaveDataCheckBackupDataInternal(&check) == SaveDataErrorNotInitialized, "CheckBackupDataInternal before init");
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorNotInitialized, "RestoreBackupDataForCdlg before init");
    Check(sceSaveDataDeleteBackupData(&del) == SaveDataErrorNotInitialized, "DeleteBackupData before init");
    Check(sceSaveDataDeleteTitle(nullptr) == SaveDataErrorNotInitialized, "DeleteTitle before init");
    Check(sceSaveDataDeleteAllUser() == SaveDataErrorNotInitialized, "DeleteAllUser before init");
}

void TestLifecycleAndShutdown() {
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds");
    Check(sceSaveDataShutdownStart() == SaveDataOk, "ShutdownStart succeeds when initialized");
    float progress = -1.0f;
    Check(sceSaveDataGetProgress(&progress) == SaveDataOk && progress == 0.0f, "ShutdownStart resets backup progress");
    Check(sceSaveDataGetConvertProgress(&progress) == SaveDataOk && progress == 0.0f, "ShutdownStart resets convert progress");
    Check(sceSaveDataTerminate() == SaveDataOk, "Terminate ends InitializeForCdlg session");
    Check(sceSaveDataShutdownStart() == SaveDataErrorNotInitialized, "ShutdownStart fails after Terminate");
}

void TestMountInternalSysPrepareAndSearch() {
    const auto paramJson = ResolvePath_nid_no_patch("/app0/sce_sys/param.json");
    WriteText(paramJson, "{\"titleId\":\"PPSA00000\",\"localizedParameters\":{\"en-US\":{\"titleName\":\"Slice1\"}}}");

    SceSaveDataDirName dir{};
    std::strcpy(dir.data, "slice1-save");
    SceSaveDataTitleId runningTitle{};
    std::strcpy(runningTitle.data, "PPSA00000");
    SceSaveDataTitleId otherTitle{};
    std::strcpy(otherTitle.data, "PPSA99999");

    SaveDataMountPs4 mount{};
    mount.user_id = 7;
    mount.dir_name = &dir;
    mount.mount_mode = MountReadWrite | MountCreate;
    SaveDataMountResult result{};

    errno = 41;
    Check(sceSaveDataMountInternal(nullptr, &result) == SaveDataErrorParameter, "MountInternal null mount");
    Check(sceSaveDataMountInternal(reinterpret_cast<const SaveDataMountPs4*>(0x10), &result) == SaveDataErrorParameter, "MountInternal unmapped mount");
    Check(sceSaveDataMountInternal(&mount, nullptr) == SaveDataErrorParameter, "MountInternal null result");
    Check(sceSaveDataMountInternal(&mount, reinterpret_cast<SaveDataMountResult*>(0x10)) == SaveDataErrorParameter, "MountInternal unmapped result");
    Check(errno == 41, "MountInternal preserves errno on invalid pointers");

    mount.mount_mode = 0;
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorParameter, "MountInternal zero mount_mode");
    mount.mount_mode = MountReadWrite | MountCreate;

    mount.title_id = reinterpret_cast<const void*>(0x10);
    errno = 42;
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorParameter, "MountInternal unmapped title_id");
    Check(errno == 42, "MountInternal preserves errno on unmapped title_id");

    mount.title_id = &otherTitle;
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorNotFound, "MountInternal mismatched title_id");
    mount.title_id = &runningTitle;

    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataOk, "MountInternal creates save");
    Check(result.mount_status == 1u, "MountInternal reports created status");
    Check(std::filesystem::is_directory(std::filesystem::path("_sd") / "slice1-save"), "MountInternal creates backing directory");

    SaveDataPrepareParam prepare{};
    Check(sceSaveDataPrepareForTransferring(&result.mount_point, nullptr) == SaveDataOk, "PrepareForTransferring succeeds with null param");
    Check(sceSaveDataPrepareForTransferring(&result.mount_point, &prepare) == SaveDataOk, "PrepareForTransferring succeeds with param");
    errno = 43;
    Check(sceSaveDataPrepareForTransferring(nullptr, &prepare) == SaveDataErrorParameter, "PrepareForTransferring null point");
    Check(sceSaveDataPrepareForTransferring(reinterpret_cast<const SaveDataMountPoint*>(0x10), &prepare) == SaveDataErrorParameter, "PrepareForTransferring unmapped point");
    Check(sceSaveDataPrepareForTransferring(&result.mount_point, reinterpret_cast<const SaveDataPrepareParam*>(0x10)) == SaveDataErrorParameter, "PrepareForTransferring unmapped param");
    Check(errno == 43, "PrepareForTransferring preserves errno");

    SaveDataMountPoint unterminated{};
    std::memset(unterminated.data, 'x', sizeof(unterminated.data));
    Check(sceSaveDataPrepareForTransferring(&unterminated, &prepare) == SaveDataErrorParameter, "PrepareForTransferring unterminated point");
    Check(sceSaveDataUmountSys(&unterminated) == SaveDataErrorParameter, "UmountSys unterminated point");

    SaveDataMountPoint unmounted{};
    std::strcpy(unmounted.data, "/savedata9");
    Check(sceSaveDataPrepareForTransferring(&unmounted, &prepare) == SaveDataErrorNotMounted, "PrepareForTransferring unmounted point");
    Check(sceSaveDataUmountSys(&unmounted) == SaveDataErrorNotMounted, "UmountSys unmounted point");

    SaveDataMountResult busyResult{};
    mount.mount_mode = MountReadWrite;
    Check(sceSaveDataMountSys(&mount, &busyResult) == SaveDataErrorBusy, "MountSys on mounted save is BUSY");

    errno = 44;
    Check(sceSaveDataUmountSys(nullptr) == SaveDataErrorParameter, "UmountSys null point");
    Check(sceSaveDataUmountSys(reinterpret_cast<const SaveDataMountPoint*>(0x10)) == SaveDataErrorParameter, "UmountSys unmapped point");
    Check(errno == 44, "UmountSys preserves errno");
    Check(sceSaveDataUmountSys(&result.mount_point) == SaveDataOk, "UmountSys unmounts save");
    Check(sceSaveDataUmountSys(&result.mount_point) == SaveDataErrorNotMounted, "UmountSys second call is NOT_MOUNTED");

    SaveDataMountResult sysResult{};
    Check(sceSaveDataMountSys(&mount, &sysResult) == SaveDataOk, "MountSys opens existing save");
    Check(sysResult.mount_status == 0u, "MountSys reports existing status");
    const char title[] = "Internal Title";
    Check(sceSaveDataSetParam(&sysResult.mount_point, 1, title, sizeof(title)) == SaveDataOk, "SetParam on MountSys save");
    Check(sceSaveDataUmountSys(&sysResult.mount_point) == SaveDataOk, "UmountSys unmounts MountSys save");

    SaveDataDirNameSearchCond cond{};
    cond.user_id = 7;
    cond.title_id = &runningTitle;
    SceSaveDataDirName foundNames[4]{};
    SaveDataParam foundParams[4]{};
    SaveDataSearchInfo foundInfos[4]{};
    SaveDataDirNameSearchResult searchResult{};
    searchResult.dir_names = foundNames;
    searchResult.dir_names_num = 4;
    searchResult.params = foundParams;
    searchResult.infos = foundInfos;
    Check(sceSaveDataDirNameSearchInternal(&cond, &searchResult) == SaveDataOk, "DirNameSearchInternal succeeds");
    Check(searchResult.hit_num == 1 && searchResult.set_num == 1, "DirNameSearchInternal finds created save");
    Check(std::strcmp(foundNames[0].data, "slice1-save") == 0, "DirNameSearchInternal returns save name");
    Check(std::strcmp(foundParams[0].title, title) == 0, "DirNameSearchInternal returns save title");
    Check(sceSaveDataDirNameSearchInternal(nullptr, &searchResult) == SaveDataErrorParameter, "DirNameSearchInternal null cond");
    Check(sceSaveDataDirNameSearchInternal(&cond, nullptr) == SaveDataErrorParameter, "DirNameSearchInternal null result");
    Check(sceSaveDataDirNameSearchInternal(reinterpret_cast<const SaveDataDirNameSearchCond*>(0x10), &searchResult) == SaveDataErrorParameter, "DirNameSearchInternal unmapped cond");
}

void TestBackupVariantsAndDeleteBackup() {
    SceSaveDataDirName dir{};
    std::strcpy(dir.data, "backup-slice1");
    SaveDataMountPs4 mount{};
    mount.user_id = 7;
    mount.dir_name = &dir;
    mount.mount_mode = MountReadWrite | MountCreate2;
    SaveDataMountResult mounted{};
    Check(sceSaveDataMountInternal(&mount, &mounted) == SaveDataOk, "mount backup test save");
    const auto liveData = std::filesystem::path("_sd") / "backup-slice1" / "payload.bin";
    WriteText(liveData, "v1-payload");
    const char title[] = "Backup V1";
    Check(sceSaveDataSetParam(&mounted.mount_point, 1, title, sizeof(title)) == SaveDataOk, "set backup test title");
    Check(sceSaveDataUmountWithBackup(&mounted.mount_point) == SaveDataOk, "umountWithBackup creates backup");

    SaveDataEvent ev{};
    Check(sceSaveDataGetEventResult(nullptr, &ev) == SaveDataOk && ev.error_code == SaveDataOk, "backup event succeeded");

    SaveDataCheckBackupData check{};
    check.dir_name = &dir;
    SaveDataParam param{};
    check.param = &param;

    Check(sceSaveDataCheckBackupDataLight(&check) == SaveDataOk && std::strcmp(param.title, title) == 0, "CheckBackupDataLight reads param");
    param = {};
    Check(sceSaveDataCheckBackupDataForCdlg(&check) == SaveDataOk && std::strcmp(param.title, title) == 0, "CheckBackupDataForCdlg reads param");
    param = {};
    Check(sceSaveDataCheckBackupDataInternal(&check) == SaveDataOk && std::strcmp(param.title, title) == 0, "CheckBackupDataInternal reads param");

    errno = 51;
    Check(sceSaveDataCheckBackupDataLight(nullptr) == SaveDataErrorParameter, "CheckBackupDataLight null");
    Check(sceSaveDataCheckBackupDataForCdlg(reinterpret_cast<const SaveDataCheckBackupData*>(0x10)) == SaveDataErrorParameter, "CheckBackupDataForCdlg unmapped");
    Check(sceSaveDataCheckBackupDataInternal(reinterpret_cast<const SaveDataCheckBackupData*>(0x10)) == SaveDataErrorParameter, "CheckBackupDataInternal unmapped");
    Check(errno == 51, "CheckBackupData variants preserve errno");

    WriteText(liveData, "v2-modified");
    SaveDataRestoreBackupData restore{};
    restore.dir_name = &dir;
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataOk, "RestoreBackupDataForCdlg succeeds");
    Check(ReadText(liveData) == "v1-payload", "RestoreBackupDataForCdlg restores payload");
    errno = 52;
    Check(sceSaveDataRestoreBackupDataForCdlg(nullptr) == SaveDataErrorParameter, "RestoreBackupDataForCdlg null");
    Check(sceSaveDataRestoreBackupDataForCdlg(reinterpret_cast<const SaveDataRestoreBackupData*>(0x10)) == SaveDataErrorParameter, "RestoreBackupDataForCdlg unmapped");
    Check(errno == 52, "RestoreBackupDataForCdlg preserves errno");

    SaveDataDelete del{};
    del.dir_name = &dir;
    errno = 53;
    Check(sceSaveDataDeleteBackupData(nullptr) == SaveDataErrorParameter, "DeleteBackupData null");
    Check(sceSaveDataDeleteBackupData(reinterpret_cast<const SaveDataDelete*>(0x10)) == SaveDataErrorParameter, "DeleteBackupData unmapped");
    del.title_id = reinterpret_cast<const SceSaveDataTitleId*>(0x10);
    Check(sceSaveDataDeleteBackupData(&del) == SaveDataErrorParameter, "DeleteBackupData unmapped title_id");
    Check(errno == 53, "DeleteBackupData preserves errno");

    SceSaveDataTitleId wrongTitle{};
    std::strcpy(wrongTitle.data, "PPSA99999");
    del.title_id = &wrongTitle;
    Check(sceSaveDataDeleteBackupData(&del) == SaveDataErrorNotFound, "DeleteBackupData mismatched title_id");
    del.title_id = nullptr;

    mount.mount_mode = MountReadWrite;
    Check(sceSaveDataMountInternal(&mount, &mounted) == SaveDataOk, "remount save to test BUSY on DeleteBackupData");
    Check(sceSaveDataDeleteBackupData(&del) == SaveDataErrorBusy, "DeleteBackupData while mounted is BUSY");
    Check(sceSaveDataUmountSys(&mounted.mount_point) == SaveDataOk, "unmount before DeleteBackupData");

    Check(sceSaveDataDeleteBackupData(&del) == SaveDataOk, "DeleteBackupData removes backup");
    Check(std::filesystem::exists(liveData) && ReadText(liveData) == "v1-payload", "DeleteBackupData keeps live save intact");

    errno = 54;
    Check(sceSaveDataCheckBackupDataLight(&check) == SaveDataErrorNotFound, "CheckBackupDataLight reports NOT_FOUND after DeleteBackupData");
    Check(errno == 54, "CheckBackupDataLight preserves errno on missing backup");
    Check(sceSaveDataCheckBackupDataForCdlg(&check) == SaveDataErrorNotFound, "CheckBackupDataForCdlg reports NOT_FOUND after DeleteBackupData");
    Check(errno == 54, "CheckBackupDataForCdlg preserves errno on missing backup");
    Check(sceSaveDataCheckBackupDataInternal(&check) == SaveDataErrorNotFound, "CheckBackupDataInternal reports NOT_FOUND after DeleteBackupData");
    Check(errno == 54, "CheckBackupDataInternal preserves errno on missing backup");
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorNotFound, "RestoreBackupDataForCdlg reports NOT_FOUND after DeleteBackupData");
    Check(errno == 54, "RestoreBackupDataForCdlg preserves errno on missing backup");
    Check(sceSaveDataDeleteBackupData(&del) == SaveDataErrorNotFound, "DeleteBackupData second call is NOT_FOUND");
    Check(errno == 54, "DeleteBackupData preserves errno on missing backup");
}

void TestDeleteTitleAndAllUser() {
    Check(sceSaveDataSetupSaveDataMemory(7, 0x1000, nullptr) == SaveDataOk, "setup memory for user 7");
    Check(sceSaveDataSetupSaveDataMemory(8, 0x1000, nullptr) == SaveDataOk, "setup memory for user 8");
    Check(std::filesystem::exists("_sd_mem/u7/slot0.bin"), "user 7 memory file exists");
    Check(std::filesystem::exists("_sd_mem/u8/slot0.bin"), "user 8 memory file exists");

    SceSaveDataDirName dir{};
    std::strcpy(dir.data, "busy-delete");
    SaveDataMountPs4 mount{};
    mount.user_id = 7;
    mount.dir_name = &dir;
    mount.mount_mode = MountReadWrite | MountCreate2;
    SaveDataMountResult mounted{};
    Check(sceSaveDataMountInternal(&mount, &mounted) == SaveDataOk, "mount save for user 7");
    Check(sceSaveDataDeleteAllUser() == SaveDataErrorBusy, "DeleteAllUser while mounted is BUSY");
    Check(sceSaveDataDeleteTitle(nullptr) == SaveDataErrorBusy, "DeleteTitle while mounted is BUSY");
    Check(sceSaveDataUmountSys(&mounted.mount_point) == SaveDataOk, "unmount save for user 7");

    errno = 61;
    Check(sceSaveDataDeleteTitle(reinterpret_cast<const SceSaveDataTitleId*>(0x10)) == SaveDataErrorParameter, "DeleteTitle unmapped titleId");
    Check(errno == 61, "DeleteTitle preserves errno");
    SceSaveDataTitleId otherTitle{};
    std::strcpy(otherTitle.data, "PPSA99999");
    Check(sceSaveDataDeleteTitle(&otherTitle) == SaveDataErrorNotFound, "DeleteTitle mismatched titleId");
    Check(std::filesystem::exists("_sd_mem/u8/slot0.bin"), "DeleteTitle mismatch leaves data intact");

    SceSaveDataTitleId runningTitle{};
    std::strcpy(runningTitle.data, "PPSA00000");
    Check(sceSaveDataDeleteTitle(&runningTitle) == SaveDataOk, "DeleteTitle matching titleId succeeds");
    Check(!std::filesystem::exists("_sd") && !std::filesystem::exists("_sd_mem"), "DeleteTitle removes save roots");

    Check(sceSaveDataSetupSaveDataMemory(9, 0x1000, nullptr) == SaveDataOk, "setup memory for user 9");
    Check(sceSaveDataMountInternal(&mount, &mounted) == SaveDataOk, "recreate save for DeleteAllUser");
    Check(sceSaveDataUmountWithBackup(&mounted.mount_point) == SaveDataOk, "create backup for DeleteAllUser");
    Check(sceSaveDataDeleteAllUser() == SaveDataOk, "DeleteAllUser removes all saves and backups");
    Check(!std::filesystem::exists("_sd") && !std::filesystem::exists("_sd_backup") && !std::filesystem::exists("_sd_mem"), "DeleteAllUser clears all roots");
}

} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / ("anyps5-savedata-slice1-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(root);
    const auto previous = std::filesystem::current_path();
    std::filesystem::current_path(root);

    TestUninitializedErrors();
    TestLifecycleAndShutdown();
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "re-initialize for functional suite");
    TestMountInternalSysPrepareAndSearch();
    TestBackupVariantsAndDeleteBackup();
    TestDeleteTitleAndAllUser();
    Check(sceSaveDataTerminate() == SaveDataOk, "terminate after functional suite");
    TestUninitializedErrors();

    std::filesystem::current_path(previous);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (g_failures != 0) return 1;
    std::printf("savedata slice1 tests passed\n");
    return 0;
}
