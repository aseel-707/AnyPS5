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
