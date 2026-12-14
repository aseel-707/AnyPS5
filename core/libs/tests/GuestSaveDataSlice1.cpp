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
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace {

constexpr int SaveDataOk = 0;
constexpr int SaveDataErrorParameter = -2137063424;
constexpr int SaveDataErrorNotInitialized = -2137063423;
constexpr int SaveDataErrorBusy = -2137063421;
constexpr int SaveDataErrorNotMounted = -2137063420;
constexpr int SaveDataErrorNotFound = -2137063416;
constexpr int SaveDataErrorInternal = -2137063413;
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

void WriteStateByte(const std::filesystem::path& path, int state) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.put(static_cast<char>(state));
    Check(static_cast<bool>(file), "writes state " + path.string());
}

const char* g_fail_step = nullptr;
bool g_lock_observed_busy = false;

struct TestFileLock {
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
#else
    int fd = -1;
#endif
    bool tryLock(const std::filesystem::path& path) {
        std::filesystem::create_directories(path.parent_path());
#ifdef _WIN32
        handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        return handle != INVALID_HANDLE_VALUE;
#else
        fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd >= 0 && ::flock(fd, LOCK_EX | LOCK_NB) == 0) return true;
        if (fd >= 0) ::close(fd);
        fd = -1;
        return false;
#endif
    }
    void release() {
#ifdef _WIN32
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
#else
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
#endif
    }
    ~TestFileLock() { release(); }
};

int g_backup_copy_steps = 0;
bool g_backup_copy_all_locked = true;

bool FailConfiguredStep(const char* step, const char*) {
    if (std::strcmp(step, "restore.copy") == 0) {
        TestFileLock probe;
        g_lock_observed_busy = !probe.tryLock("_sd_transaction/restore.lock");
    }
    if (std::strcmp(step, "backup.copy") == 0) {
        TestFileLock probe;
        ++g_backup_copy_steps;
        if (probe.tryLock("_sd_transaction/restore.lock")) {
            g_backup_copy_all_locked = false;
        }
    }
    return g_fail_step == nullptr || std::strcmp(step, g_fail_step) != 0;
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
    SaveDataCheckBackupData check{};
    check.dir_name = &dir;
    SaveDataRestoreBackupData restore{};
    restore.dir_name = &dir;

    Check(sceSaveDataShutdownStart() == SaveDataErrorNotInitialized, "ShutdownStart before init");
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorNotInitialized, "MountInternal before init");
    Check(sceSaveDataMountSys(&mount, &result) == SaveDataErrorNotInitialized, "MountSys before init");
    Check(sceSaveDataUmountSys(&point) == SaveDataErrorNotInitialized, "UmountSys before init");
    Check(sceSaveDataCheckBackupDataLight(&check) == SaveDataErrorNotInitialized, "CheckBackupDataLight before init");
    Check(sceSaveDataCheckBackupDataForCdlg(&check) == SaveDataErrorNotInitialized, "CheckBackupDataForCdlg before init");
    Check(sceSaveDataCheckBackupDataInternal(&check) == SaveDataErrorNotInitialized, "CheckBackupDataInternal before init");
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorNotInitialized, "RestoreBackupDataForCdlg before init");
}

void TestLifecycleAndShutdown() {
    Check(!std::filesystem::exists("_sd_transaction"), "_sd_transaction absent before InitializeForCdlg");
    errno = 41;
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds");
    Check(errno == 41, "InitializeForCdlg preserves errno when _sd_transaction is absent");
    Check(sceSaveDataShutdownStart() == SaveDataOk, "ShutdownStart succeeds when initialized");
    float progress = -1.0f;
    Check(sceSaveDataGetProgress(&progress) == SaveDataOk && progress == 0.0f, "ShutdownStart resets backup progress");
    Check(sceSaveDataGetConvertProgress(&progress) == SaveDataOk && progress == 0.0f, "ShutdownStart resets convert progress");
    Check(sceSaveDataTerminate() == SaveDataOk, "Terminate ends InitializeForCdlg session");
    Check(sceSaveDataShutdownStart() == SaveDataErrorNotInitialized, "ShutdownStart fails after Terminate");
}

void TestMountInternalSysAndSearch() {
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

    const auto savedMode = mount.mount_mode;
    mount.mount_mode = 0x100;
    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataErrorParameter, "MountInternal rejects unsupported non-zero mount_mode");
    Check(sceSaveDataMountSys(&mount, &result) == SaveDataErrorParameter, "MountSys rejects unsupported non-zero mount_mode");
    mount.mount_mode = savedMode;

    Check(sceSaveDataMountInternal(&mount, &result) == SaveDataOk, "MountInternal creates save");
    Check(result.mount_status == 1u, "MountInternal reports created status");
    Check(std::filesystem::is_directory(std::filesystem::path("_sd") / "slice1-save"), "MountInternal creates backing directory");

    SaveDataMountPoint unterminated{};
    std::memset(unterminated.data, 'x', sizeof(unterminated.data));
    Check(sceSaveDataUmountSys(&unterminated) == SaveDataErrorParameter, "UmountSys unterminated point");

    SaveDataMountPoint unmounted{};
    std::strcpy(unmounted.data, "/savedata9");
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

    SceSaveDataDirName wildcardSaveDir{};
    std::strcpy(wildcardSaveDir.data, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    SaveDataMountPs4 wildcardMount{};
    wildcardMount.user_id = 7;
    wildcardMount.title_id = &runningTitle;
    wildcardMount.dir_name = &wildcardSaveDir;
    wildcardMount.mount_mode = MountReadWrite | MountCreate2;
    SaveDataMountResult wildcardMountResult{};
    Check(sceSaveDataMountInternal(&wildcardMount, &wildcardMountResult) == SaveDataOk, "MountInternal creates 31-char wildcard test save");
    Check(sceSaveDataUmountSys(&wildcardMountResult.mount_point) == SaveDataOk, "UmountSys unmounts wildcard test save");

    SceSaveDataDirName adversarialPattern{};
    std::strcpy(adversarialPattern.data, "%a%a%a%a%a%a%a%a%a%a%a%a%a%a%ab");
    cond.dir_name = &adversarialPattern;
    searchResult.hit_num = 99;
    searchResult.set_num = 99;
    Check(sceSaveDataDirNameSearchInternal(&cond, &searchResult) == SaveDataOk, "DirNameSearchInternal completes bounded wildcard mismatch");
    Check(searchResult.hit_num == 0 && searchResult.set_num == 0, "DirNameSearchInternal bounded wildcard mismatch returns 0 hits");

    SceSaveDataDirName matchingPattern{};
    std::strcpy(matchingPattern.data, "%a%a_a%");
    cond.dir_name = &matchingPattern;
    Check(sceSaveDataDirNameSearchInternal(&cond, &searchResult) == SaveDataOk, "DirNameSearchInternal matches bounded wildcard pattern");
    Check(searchResult.hit_num == 1 && searchResult.set_num == 1, "DirNameSearchInternal matching wildcard returns 1 hit");
    Check(std::strcmp(foundNames[0].data, wildcardSaveDir.data) == 0, "DirNameSearchInternal matching wildcard returns expected dir");
}

void TestBackupVariantsAndRestoreRecovery() {
    SceSaveDataDirName dir{};
    std::strcpy(dir.data, "backup-slice1");
    SaveDataMountPs4 mount{};
    mount.user_id = 7;
    mount.dir_name = &dir;
    mount.mount_mode = MountReadWrite | MountCreate2;
    SaveDataMountResult mounted{};
    Check(sceSaveDataMountInternal(&mount, &mounted) == SaveDataOk, "mount backup test save");
    const auto liveDir = std::filesystem::path("_sd") / "backup-slice1";
    const auto liveData = liveDir / "payload.bin";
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

    WriteText(liveData, "v3-displaced");
    const auto oldEntry = std::filesystem::path("_sd_restore_old") / "backup-slice1";
    const auto stagedEntry = std::filesystem::path("_sd_restore_tmp") / "backup-slice1";
    const auto backupEntry = std::filesystem::path("_sd_backup") / "backup-slice1";
    std::filesystem::create_directories(oldEntry);
    std::filesystem::create_directories(stagedEntry);
    std::filesystem::copy(backupEntry / "save", stagedEntry / "save", std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(backupEntry / "save.param", stagedEntry / "save.param");
    int stateMask = (1 << 0) | (1 << 1) | (1 << 3) | (1 << 4);
    if (std::filesystem::exists(backupEntry / "save.blocks")) {
        std::filesystem::copy_file(backupEntry / "save.blocks", stagedEntry / "save.blocks");
        stateMask |= (1 << 5);
    }
    if (std::filesystem::exists(std::filesystem::path("_sd") / "backup-slice1.blocks")) {
        stateMask |= (1 << 2);
    }
    WriteStateByte(oldEntry / "state", stateMask);
    std::filesystem::rename(liveDir, oldEntry / "save");
    std::filesystem::rename(std::filesystem::path("_sd") / "backup-slice1.param", oldEntry / "save.param");
    if (std::filesystem::exists(std::filesystem::path("_sd") / "backup-slice1.blocks")) {
        std::filesystem::rename(std::filesystem::path("_sd") / "backup-slice1.blocks", oldEntry / "save.blocks");
    }

    Check(sceSaveDataTerminate() == SaveDataOk, "terminate before interrupted restore recovery");
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg recovers interrupted restore");
    Check(ReadText(liveData) == "v3-displaced", "InitializeForCdlg restores displaced live save");
    Check(!std::filesystem::exists(oldEntry) && !std::filesystem::exists(stagedEntry), "InitializeForCdlg cleans restore recovery directories");

    std::filesystem::create_directories(oldEntry);
    std::filesystem::create_directories(stagedEntry);
    std::filesystem::copy(backupEntry / "save", stagedEntry / "save", std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(backupEntry / "save.param", stagedEntry / "save.param");
    if (std::filesystem::exists(backupEntry / "save.blocks")) {
        std::filesystem::copy_file(backupEntry / "save.blocks", stagedEntry / "save.blocks");
    }
    WriteStateByte(oldEntry / "state", stateMask);
    std::filesystem::rename(liveDir, oldEntry / "save");
    std::filesystem::rename(std::filesystem::path("_sd") / "backup-slice1.param", oldEntry / "save.param");
    if (std::filesystem::exists(std::filesystem::path("_sd") / "backup-slice1.blocks")) {
        std::filesystem::rename(std::filesystem::path("_sd") / "backup-slice1.blocks", oldEntry / "save.blocks");
    }
    std::filesystem::rename(stagedEntry / "save", liveDir);

    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataOk, "RestoreBackupDataForCdlg recovers partial swap and completes retry");
    Check(ReadText(liveData) == "v1-payload", "RestoreBackupDataForCdlg retry installs backup payload");
    Check(!std::filesystem::exists(oldEntry) && !std::filesystem::exists(stagedEntry), "RestoreBackupDataForCdlg retry cleans restore workspaces");

    WriteText(liveData, "v4-live");
    std::filesystem::create_directories(oldEntry);
    std::filesystem::create_directories(stagedEntry);
    std::filesystem::copy(backupEntry / "save", stagedEntry / "save", std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(backupEntry / "save.param", stagedEntry / "save.param");
    if (std::filesystem::exists(backupEntry / "save.blocks")) {
        std::filesystem::copy_file(backupEntry / "save.blocks", stagedEntry / "save.blocks");
    }
    WriteStateByte(oldEntry / "state", stateMask);
    std::filesystem::rename(liveDir, oldEntry / "save");
    WriteText(liveData, "recreated-live");
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg refuses ambiguous recreated live dir");
    Check(ReadText(oldEntry / "save" / "payload.bin") == "v4-live", "RestoreBackupDataForCdlg preserves displaced live save on ambiguity");
    std::error_code cleanupError;
    std::filesystem::remove_all(oldEntry, cleanupError);
    std::filesystem::remove_all(stagedEntry, cleanupError);

    WriteText(liveData, "v5-unpublished-marker");
    std::filesystem::create_directories(oldEntry);
    std::filesystem::create_directories(stagedEntry);
    WriteText(oldEntry / "state.tmp", "");
    Check(sceSaveDataTerminate() == SaveDataOk, "terminate before unpublished restore marker recovery");
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg recovers unpublished restore marker");
    Check(ReadText(liveData) == "v5-unpublished-marker", "InitializeForCdlg keeps live save when marker was unpublished");
    Check(!std::filesystem::exists(oldEntry) && !std::filesystem::exists(stagedEntry), "InitializeForCdlg cleans unpublished restore workspaces");

    WriteText(liveData, "v6-commit-fail");
    g_fail_step = "restore.commit";
    SaveDataSetFileStepHook_nid_no_patch(FailConfiguredStep);
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg fails when commit marker removal fails");
    SaveDataSetFileStepHook_nid_no_patch(nullptr);
    g_fail_step = nullptr;
    Check(std::filesystem::exists(oldEntry / "state"), "failed commit preserves rollback state marker");
    Check(ReadText(oldEntry / "save" / "payload.bin") == "v6-commit-fail", "failed commit preserves displaced rollback payload");
    Check(std::filesystem::exists(oldEntry / "save.param"), "failed commit preserves displaced rollback param");
    Check(sceSaveDataTerminate() == SaveDataOk, "terminate after failed restore commit");
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg recovers coherent save after failed restore commit");
    Check(ReadText(liveData) == "v6-commit-fail", "InitializeForCdlg restores coherent displaced payload after failed commit");
    Check(!std::filesystem::exists(oldEntry) && !std::filesystem::exists(stagedEntry), "InitializeForCdlg cleans rollback workspaces after failed commit");

    WriteText(liveData, "v7-commit-flush-fail");
    g_fail_step = "restore.commit.flush";
    SaveDataSetFileStepHook_nid_no_patch(FailConfiguredStep);
    Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg fails when commit flush fails");
    SaveDataSetFileStepHook_nid_no_patch(nullptr);
    g_fail_step = nullptr;
    Check(!std::filesystem::exists(oldEntry / "state"), "commit flush failure occurs after marker unlink");
    Check(std::filesystem::exists(oldEntry / "save"), "commit flush failure preserves old workspace until recovery");
    Check(sceSaveDataTerminate() == SaveDataOk, "terminate after failed restore commit flush");
    Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds after commit flush failure");
    Check(ReadText(liveData) == "v1-payload", "InitializeForCdlg preserves committed restore when marker was unlinked");
    Check(!std::filesystem::exists(oldEntry) && !std::filesystem::exists(stagedEntry), "InitializeForCdlg cleans leftover workspaces after marker unlink");

    SceSaveDataDirName missingDir{};
    std::strcpy(missingDir.data, "missing-backup");
    SaveDataCheckBackupData missingCheck{};
    missingCheck.dir_name = &missingDir;
    SaveDataRestoreBackupData missingRestore{};
    missingRestore.dir_name = &missingDir;

    errno = 54;
    Check(sceSaveDataCheckBackupDataLight(&missingCheck) == SaveDataErrorNotFound, "CheckBackupDataLight reports NOT_FOUND for missing backup");
    Check(errno == 54, "CheckBackupDataLight preserves errno on missing backup");
    Check(sceSaveDataCheckBackupDataForCdlg(&missingCheck) == SaveDataErrorNotFound, "CheckBackupDataForCdlg reports NOT_FOUND for missing backup");
    Check(errno == 54, "CheckBackupDataForCdlg preserves errno on missing backup");
    Check(sceSaveDataCheckBackupDataInternal(&missingCheck) == SaveDataErrorNotFound, "CheckBackupDataInternal reports NOT_FOUND for missing backup");
    Check(errno == 54, "CheckBackupDataInternal preserves errno on missing backup");
    Check(sceSaveDataRestoreBackupDataForCdlg(&missingRestore) == SaveDataErrorNotFound, "RestoreBackupDataForCdlg reports NOT_FOUND for missing backup");
    Check(errno == 54, "RestoreBackupDataForCdlg preserves errno on missing backup");

    {
        SceSaveDataDirName targetDir{};
        std::strcpy(targetDir.data, "sidecar-slot");
        SaveDataMountPs4 targetMount{};
        targetMount.user_id = 7;
        targetMount.dir_name = &targetDir;
        targetMount.mount_mode = MountReadWrite | MountCreate2;
        SaveDataMountResult targetMounted{};
        Check(sceSaveDataMountInternal(&targetMount, &targetMounted) == SaveDataOk, "mount sidecar-slot save");
        WriteText(std::filesystem::path("_sd") / "sidecar-slot" / "data.bin", "slot-v1");
        Check(sceSaveDataUmountWithBackup(&targetMounted.mount_point) == SaveDataOk, "umountWithBackup sidecar-slot");
        SaveDataEvent targetEv{};
        Check(sceSaveDataGetEventResult(nullptr, &targetEv) == SaveDataOk && targetEv.error_code == SaveDataOk, "sidecar-slot backup event succeeded");
        std::error_code removeParamEc;
        std::filesystem::remove(std::filesystem::path("_sd") / "sidecar-slot.param", removeParamEc);

        SceSaveDataDirName paramDir{};
        std::strcpy(paramDir.data, "sidecar-slot.param");
        SaveDataMountPs4 paramMount{};
        paramMount.user_id = 7;
        paramMount.dir_name = &paramDir;
        paramMount.mount_mode = MountReadWrite | MountCreate2;
        SaveDataMountResult paramMounted{};
        Check(sceSaveDataMountInternal(&paramMount, &paramMounted) == SaveDataOk, "mount separate save named sidecar-slot.param");
        WriteText(std::filesystem::path("_sd") / "sidecar-slot.param" / "other.bin", "keep-param-dir");
        Check(sceSaveDataUmountSys(&paramMounted.mount_point) == SaveDataOk, "umount sidecar-slot.param");

        WriteText(std::filesystem::path("_sd") / "sidecar-slot" / "data.bin", "slot-v2");
        SaveDataRestoreBackupData targetRestore{};
        targetRestore.dir_name = &targetDir;
        Check(sceSaveDataRestoreBackupDataForCdlg(&targetRestore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg rejects directory sidecar .param");
        Check(ReadText(std::filesystem::path("_sd") / "sidecar-slot.param" / "other.bin") == "keep-param-dir", "rejected restore leaves sidecar-slot.param directory intact");
        Check(ReadText(std::filesystem::path("_sd") / "sidecar-slot" / "data.bin") == "slot-v2", "rejected restore leaves sidecar-slot live save intact");

        SceSaveDataDirName blocksDir{};
        std::strcpy(blocksDir.data, "sidecar-slot.blocks");
        SaveDataMountPs4 blocksMount{};
        blocksMount.user_id = 7;
        blocksMount.dir_name = &blocksDir;
        blocksMount.mount_mode = MountReadWrite | MountCreate2;
        SaveDataMountResult blocksMounted{};
        Check(sceSaveDataMountInternal(&blocksMount, &blocksMounted) == SaveDataOk, "mount separate save named sidecar-slot.blocks");
        WriteText(std::filesystem::path("_sd") / "sidecar-slot.blocks" / "other.bin", "keep-blocks-dir");
        Check(sceSaveDataUmountSys(&blocksMounted.mount_point) == SaveDataOk, "umount sidecar-slot.blocks");
        std::filesystem::remove_all(std::filesystem::path("_sd") / "sidecar-slot.param");
        Check(sceSaveDataRestoreBackupDataForCdlg(&targetRestore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg rejects directory sidecar .blocks");
        Check(ReadText(std::filesystem::path("_sd") / "sidecar-slot.blocks" / "other.bin") == "keep-blocks-dir", "rejected restore leaves sidecar-slot.blocks directory intact");
    }

    {
        WriteText(oldEntry / "save" / "payload.bin", "legacy-displaced");
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate before markerless legacy restore check");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataErrorInternal, "InitializeForCdlg refuses deleting markerless displaced save");
        Check(ReadText(oldEntry / "save" / "payload.bin") == "legacy-displaced", "markerless displaced save preserved");
        std::filesystem::remove_all(oldEntry, cleanupError);
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds after manual cleanup of legacy workspace");
    }

    {
        WriteText(liveData, "v8-before-failed-restore");
        g_lock_observed_busy = false;
        g_fail_step = "restore.commit";
        SaveDataSetFileStepHook_nid_no_patch(FailConfiguredStep);
        Check(sceSaveDataRestoreBackupDataForCdlg(&restore) == SaveDataErrorInternal, "RestoreBackupDataForCdlg fails at commit before backup test");
        SaveDataSetFileStepHook_nid_no_patch(nullptr);
        g_fail_step = nullptr;
        Check(g_lock_observed_busy, "restore lock held exclusively during restore");
        Check(ReadText(liveData) == "v1-payload", "live holds v1-payload prior to backup recovery");

        SaveDataBackup backupReq{};
        backupReq.user_id = 7;
        backupReq.dir_name = &dir;
        Check(sceSaveDataBackup(&backupReq) == SaveDataOk, "sceSaveDataBackup settles pending restore before reading live save");
        SaveDataEvent backupEv{};
        Check(sceSaveDataGetEventResult(nullptr, &backupEv) == SaveDataOk && backupEv.error_code == SaveDataOk, "backup event succeeds after restore recovery");
        Check(ReadText(liveData) == "v8-before-failed-restore", "sceSaveDataBackup recovered displaced live save");
        Check(ReadText(backupEntry / "save" / "payload.bin") == "v8-before-failed-restore", "sceSaveDataBackup captured recovered save instead of stale restore");
        float backupProgress = -1.0f;
        Check(sceSaveDataGetProgress(&backupProgress) == SaveDataOk && backupProgress > 0.0f, "backup progress is nonzero before ShutdownStart");
        Check(sceSaveDataShutdownStart() == SaveDataOk, "ShutdownStart succeeds after backup");
        Check(sceSaveDataGetProgress(&backupProgress) == SaveDataOk && backupProgress == 0.0f, "ShutdownStart resets nonzero backup progress");
    }

    {
        WriteText(liveData, "v9-lock-recovery");
        std::filesystem::create_directories(oldEntry);
        std::filesystem::create_directories(stagedEntry);
        std::filesystem::copy(backupEntry / "save", stagedEntry / "save", std::filesystem::copy_options::recursive);
        std::filesystem::copy_file(backupEntry / "save.param", stagedEntry / "save.param");
        WriteStateByte(oldEntry / "state", stateMask);
        std::filesystem::rename(liveDir, oldEntry / "save");
        std::filesystem::rename(std::filesystem::path("_sd") / "backup-slice1.param", oldEntry / "save.param");

        TestFileLock holder;
        Check(holder.tryLock("_sd_transaction/restore.lock"), "external lock acquires restore.lock");
        SaveDataBackup blockedBackup{};
        blockedBackup.user_id = 7;
        blockedBackup.dir_name = &dir;
        Check(sceSaveDataBackup(&blockedBackup) == SaveDataErrorInternal, "sceSaveDataBackup fails without publishing when restore recovery is locked");
        SaveDataEvent noEv{};
        Check(sceSaveDataGetEventResult(nullptr, &noEv) == SaveDataErrorNotFound, "failed recovery queues no backup event");
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate while restore lock is held");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataErrorInternal, "InitializeForCdlg does not replay restore while lock is held");
        Check(ReadText(oldEntry / "save" / "payload.bin") == "v9-lock-recovery", "locked restore workspace preserved");
        holder.release();
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg recovers restore once lock is released");
        Check(ReadText(liveData) == "v9-lock-recovery", "displaced save restored after lock release");
    }

    {
        WriteText(oldEntry / "save" / "payload.bin", "committed-flush-fail");
        WriteStateByte(oldEntry / "committed", stateMask);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate before committed recovery flush failure test");
        g_fail_step = "restore.recover.commit.flush";
        SaveDataSetFileStepHook_nid_no_patch(FailConfiguredStep);
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataErrorInternal, "InitializeForCdlg fails when committed workspace flush fails");
        SaveDataSetFileStepHook_nid_no_patch(nullptr);
        g_fail_step = nullptr;
        Check(std::filesystem::exists(oldEntry / "committed"), "failed committed flush keeps commit marker");
        Check(ReadText(oldEntry / "save" / "payload.bin") == "committed-flush-fail", "failed committed flush keeps displaced payload");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds once committed workspace flush succeeds");
        Check(!std::filesystem::exists(oldEntry), "committed workspace cleaned after successful flush");
    }

#ifndef _WIN32
    if (::geteuid() != 0) {
        WriteText(oldEntry / "save" / "payload.bin", "committed-unreadable");
        WriteStateByte(oldEntry / "committed", stateMask);
        std::filesystem::permissions(oldEntry / "save", std::filesystem::perms::none);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate before unreadable committed workspace test");
        const int initRc = sceSaveDataInitializeForCdlg(nullptr);
        Check(initRc == SaveDataOk, "InitializeForCdlg succeeds when committed workspace cleanup hits unreadable directory");
        Check(std::filesystem::exists(oldEntry / "committed"), "unreadable committed workspace retains commit marker");
        if (initRc == SaveDataOk) {
            SceSaveDataDirName unrelatedDir{};
            std::strcpy(unrelatedDir.data, "unrelated-slot");
            SaveDataMountPs4 unrelatedMount{};
            unrelatedMount.user_id = 7;
            unrelatedMount.dir_name = &unrelatedDir;
            unrelatedMount.mount_mode = MountReadWrite | MountCreate2;
            SaveDataMountResult unrelatedMounted{};
            Check(sceSaveDataMountInternal(&unrelatedMount, &unrelatedMounted) == SaveDataOk, "unrelated save mounts despite unreadable committed workspace");
            Check(sceSaveDataUmountSys(&unrelatedMounted.mount_point) == SaveDataOk, "unrelated save unmounts cleanly");
        }
        std::filesystem::permissions(oldEntry / "save", std::filesystem::perms::owner_all);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate after restoring unreadable committed workspace permissions");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg cleans committed workspace after permissions restored");
        Check(!std::filesystem::exists(oldEntry), "committed workspace removed once readable");

        std::filesystem::create_directories(oldEntry);
        std::filesystem::permissions("_sd_restore_old", std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate before non-removable empty markerless workspace test");
        const int emptyWorkspaceInitRc = sceSaveDataInitializeForCdlg(nullptr);
        Check(emptyWorkspaceInitRc == SaveDataOk, "InitializeForCdlg succeeds when empty markerless workspace cannot be unlinked");
        Check(std::filesystem::exists(oldEntry), "non-removable empty markerless workspace remains until parent is writable");
        if (emptyWorkspaceInitRc == SaveDataOk) {
            SceSaveDataDirName unrelatedDir{};
            std::strcpy(unrelatedDir.data, "unrelated-slot");
            SaveDataMountPs4 unrelatedMount{};
            unrelatedMount.user_id = 7;
            unrelatedMount.dir_name = &unrelatedDir;
            unrelatedMount.mount_mode = MountReadWrite | MountCreate2;
            SaveDataMountResult unrelatedMounted{};
            Check(sceSaveDataMountInternal(&unrelatedMount, &unrelatedMounted) == SaveDataOk, "unrelated save mounts despite non-removable empty markerless workspace");
            Check(sceSaveDataUmountSys(&unrelatedMounted.mount_point) == SaveDataOk, "unrelated save unmounts cleanly after empty markerless workspace");
        }
        std::filesystem::permissions("_sd_restore_old", std::filesystem::perms::owner_all);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate after restoring _sd_restore_old permissions");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg cleans empty markerless workspace once parent is writable");
        Check(!std::filesystem::exists(oldEntry), "empty markerless workspace removed once parent is writable");
    }

    {
        const std::filesystem::path externalTarget = std::filesystem::path("external-staging-target");
        WriteText(externalTarget / "backup-slice1" / "keep.bin", "do-not-delete");
        std::error_code linkErr;
        std::filesystem::remove_all("_sd_restore_tmp", linkErr);
        std::filesystem::create_directory_symlink(externalTarget, "_sd_restore_tmp");
        WriteText(oldEntry / "save" / "payload.bin", "committed-symlink-staging");
        WriteStateByte(oldEntry / "committed", stateMask);
        Check(sceSaveDataTerminate() == SaveDataOk, "terminate before symlinked staging root cleanup test");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "InitializeForCdlg succeeds with symlinked staging root");
        Check(ReadText(externalTarget / "backup-slice1" / "keep.bin") == "do-not-delete", "committed cleanup does not delete through symlinked _sd_restore_tmp");
        std::filesystem::remove("_sd_restore_tmp", linkErr);
        std::filesystem::remove_all(externalTarget, linkErr);
    }
#endif

    {
        TestFileLock holder;
        Check(holder.tryLock("_sd_transaction/restore.lock"), "external lock acquires restore.lock without pending workspace");
        SaveDataBackup lockedBackup{};
        lockedBackup.user_id = 7;
        lockedBackup.dir_name = &dir;
        Check(sceSaveDataBackup(&lockedBackup) == SaveDataErrorInternal, "sceSaveDataBackup rejects concurrent backup while restore.lock is held");
        SaveDataEvent noEv{};
        Check(sceSaveDataGetEventResult(nullptr, &noEv) == SaveDataErrorNotFound, "locked sceSaveDataBackup queues no event");
        holder.release();

        g_backup_copy_steps = 0;
        g_backup_copy_all_locked = true;
        g_fail_step = nullptr;
        SaveDataSetFileStepHook_nid_no_patch(FailConfiguredStep);
        Check(sceSaveDataBackup(&lockedBackup) == SaveDataOk, "sceSaveDataBackup succeeds once restore.lock is released");
        SaveDataSetFileStepHook_nid_no_patch(nullptr);
        Check(g_backup_copy_steps >= 2 && g_backup_copy_all_locked, "sceSaveDataBackup holds restore.lock across payload and param reads");
        SaveDataEvent okEv{};
        Check(sceSaveDataGetEventResult(nullptr, &okEv) == SaveDataOk && okEv.error_code == SaveDataOk, "sceSaveDataBackup event succeeds after lock release");
        TestFileLock afterHolder;
        Check(afterHolder.tryLock("_sd_transaction/restore.lock"), "restore.lock is released after sceSaveDataBackup returns");
        afterHolder.release();

        float progressBeforeBusy = -1.0f;
        Check(sceSaveDataGetProgress(&progressBeforeBusy) == SaveDataOk && progressBeforeBusy == 1.0f, "backup progress is 1.0 before BUSY backup");
        SaveDataMountPs4 busyMount{};
        busyMount.user_id = 7;
        busyMount.dir_name = &dir;
        busyMount.mount_mode = MountReadWrite;
        SaveDataMountResult busyMounted{};
        Check(sceSaveDataMountInternal(&busyMount, &busyMounted) == SaveDataOk, "mount save before BUSY backup");
        Check(sceSaveDataBackup(&lockedBackup) == SaveDataErrorBusy, "sceSaveDataBackup returns BUSY for mounted save");
        float progressAfterBusy = -1.0f;
        Check(sceSaveDataGetProgress(&progressAfterBusy) == SaveDataOk && progressAfterBusy == 1.0f, "BUSY sceSaveDataBackup preserves previous backup progress");
        Check(sceSaveDataUmountSys(&busyMounted.mount_point) == SaveDataOk, "unmount save after BUSY backup");
    }

    {
        const int resource = sceSaveDataCreateTransactionResource(0);
        Check(resource > 0, "create transaction resource for commit vs pending restore test");
        SceSaveDataDirName txDir{};
        std::strcpy(txDir.data, "tx-commit-slot");
        SaveDataMount3 txMount{};
        txMount.user_id = 7;
        txMount.dir_name = &txDir;
        txMount.blocks = 48;
        txMount.mount_mode = MountReadWrite | 0x10u | MountCreate2;
        txMount.resource = resource;
        SaveDataMountResult txMounted{};
        Check(sceSaveDataMount3(&txMount, &txMounted) == SaveDataOk, "mount transactional save");
        SaveDataPrepareParam prepare{};
        prepare.resource = resource;
        Check(sceSaveDataPrepare(&txMounted.mount_point, &prepare) == SaveDataOk, "prepare transactional save");
        SaveDataParam txParam{};
        std::strcpy(txParam.title, "v3-committed");
        Check(sceSaveDataSetParam(&txMounted.mount_point, 0, &txParam, sizeof(txParam)) == SaveDataOk, "set transactional save param");

        const std::filesystem::path txOld = std::filesystem::path("_sd_restore_old") / "tx-commit-slot";
        const std::filesystem::path txStaged = std::filesystem::path("_sd_restore_tmp") / "tx-commit-slot";
        WriteText(txOld / "save" / "payload.bin", "v2-old");
        WriteText(txOld / "save.param", "v2-param");
        WriteText(txOld / "save.blocks", "48");
        WriteStateByte(txOld / "state", 0x3f);
        std::filesystem::create_directories(txStaged);

        TestFileLock commitBlocker;
        Check(commitBlocker.tryLock("_sd_transaction/restore.lock"), "acquire restore.lock before nonempty commit");
        SaveDataCommitParam commit{};
        commit.resource = resource;
        Check(sceSaveDataCommit(&commit) == SaveDataErrorInternal, "nonempty sceSaveDataCommit fails while restore.lock is held");
        commitBlocker.release();

        Check(sceSaveDataCommit(&commit) == SaveDataOk, "nonempty sceSaveDataCommit settles pending restore and publishes");
        Check(!std::filesystem::exists(txOld), "nonempty sceSaveDataCommit clears pending restore workspace");
        Check(sceSaveDataUmount2(0x10001, &txMounted.mount_point) == SaveDataOk, "unmount transactional save after commit");
        Check(sceSaveDataDeleteTransactionResource(resource) == SaveDataOk, "delete transaction resource");

        Check(sceSaveDataTerminate() == SaveDataOk, "terminate after nonempty commit");
        Check(sceSaveDataInitializeForCdlg(nullptr) == SaveDataOk, "re-initialize after nonempty commit");
        SaveDataMountPs4 verifyMount{};
        verifyMount.user_id = 7;
        verifyMount.dir_name = &txDir;
        verifyMount.mount_mode = MountReadWrite;
        SaveDataMountResult verifyMounted{};
        Check(sceSaveDataMountInternal(&verifyMount, &verifyMounted) == SaveDataOk, "remount committed save after restart");
        SaveDataParam readParam{};
        std::size_t gotSize = 0;
        Check(sceSaveDataGetParam(&verifyMounted.mount_point, 0, &readParam, sizeof(readParam), &gotSize) == SaveDataOk, "read param of committed save after restart");
        Check(std::strcmp(readParam.title, "v3-committed") == 0, "committed save survives restart without rollback to v2");
        Check(sceSaveDataUmountSys(&verifyMounted.mount_point) == SaveDataOk, "unmount verified committed save");
    }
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
    TestMountInternalSysAndSearch();
    TestBackupVariantsAndRestoreRecovery();
    Check(sceSaveDataTerminate() == SaveDataOk, "terminate after functional suite");
    TestUninitializedErrors();

    std::filesystem::current_path(previous);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (g_failures != 0) return 1;
    std::printf("savedata slice1 tests passed\n");
    return 0;
}
