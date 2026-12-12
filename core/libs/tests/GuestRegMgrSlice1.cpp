#include "prx/libSceRegMgr/include/Api.hpp"
#include "prx/libSceRegMgr/include/InventoryExports.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

static void Require(bool value) { if (!value) std::abort(); }

template <typename TCall>
static bool ReportsNotImplemented(const char* name, TCall call) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        return std::string(error.what()) == std::string(name) + " not implemented";
    }
    return false;
}

static constexpr int kErrInvalidParam = static_cast<int>(0x80820001u);
static constexpr int kErrNotFound = static_cast<int>(0x80820002u);
static constexpr int kErrOutOfMemory = static_cast<int>(0x80820003u);
static constexpr int kErrBufferTooSmall = static_cast<int>(0x80820004u);
static constexpr int kErrInvalidType = static_cast<int>(0x80820006u);
static constexpr std::uint32_t kConsumerA = 0x0d010001u;
static constexpr std::uint32_t kConsumerB = 0x0d010002u;

static void CheckControlAndNvsRecovery() {
    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrDrvGetEntCnt() == 0);
    Require(sceRegMgrToolGetEntryCnt() == 0);

    Require(sceRegMgrRecoverRegNvs() == kErrNotFound);

    Require(sceRegMgrCntlGetFilesCount() == 2);
    char nameBuf[32]{};
    Require(sceRegMgrCntlGetFileName(0, nameBuf, sizeof(nameBuf)) == 0 && std::strcmp(nameBuf, "system.dreg") == 0);
    Require(sceRegMgrCntlGetFileName(1, nameBuf, sizeof(nameBuf)) == 0 && std::strcmp(nameBuf, "system.ireg") == 0);
    Require(sceRegMgrCntlGetFileName(-1, nameBuf, sizeof(nameBuf)) == kErrInvalidParam);
    Require(sceRegMgrCntlGetFileName(2, nameBuf, sizeof(nameBuf)) == kErrInvalidParam);
    Require(sceRegMgrCntlGetFileName(0, nullptr, sizeof(nameBuf)) == kErrInvalidParam);
    Require(sceRegMgrCntlGetFileName(0, nameBuf, 11) == kErrBufferTooSmall);
    errno = 53;
    Require(sceRegMgrCntlGetFileName(0, reinterpret_cast<char*>(0x10), sizeof(nameBuf)) == kErrInvalidParam);
    Require(errno == 53);

    Require(sceRegMgrSetInitLevel(-1) == kErrInvalidParam);
    Require(sceRegMgrSetInitLevel(4) == kErrInvalidParam);
    Require(sceRegMgrSetInitLevel(2) == 0);

    Require(sceRegMgrCntSetInitReinst(-1) == kErrInvalidParam);
    Require(sceRegMgrCntSetInitReinst(2) == kErrInvalidParam);
    Require(sceRegMgrCntSetInitReinst(1) == 0);

    Require(sceRegMgrSetInt(0x4100, 1234) == 0);
    Require(sceRegMgrSetStr(0x4101, "alpha", 6) == 0);
    const std::uint8_t payload[] = {0x10, 0x20, 0x30};
    Require(sceRegMgrSetBin(0x4102, payload, sizeof(payload)) == 0);

    Require(sceRegMgrCntlStopHdd() == 0);
    SceRegMgrToolInfo info{};
    Require(sceRegMgrToolGetInfo(&info, sizeof(info)) == 0);
    Require(info.version == 0x01140001u);
    Require(info.entryCount == 3u);
    Require(info.initLevel == 2);
    Require(info.hddStopped == 1u);
    Require(info.initReinst == 1u);

    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrDrvGetEntCnt() == 0);
    std::int32_t value = 0;
    Require(sceRegMgrGetInt(0x4100, &value) == kErrNotFound);

    Require(sceRegMgrRecoverRegNvs() == 0);
    Require(sceRegMgrDrvGetEntCnt() == 3);
    Require(sceRegMgrGetInt(0x4100, &value) == 0 && value == 1234);
    char strBuf[16]{};
    Require(sceRegMgrGetStr(0x4101, strBuf, sizeof(strBuf)) == 0 && std::strcmp(strBuf, "alpha") == 0);
    std::uint8_t binBuf[8]{};
    Require(sceRegMgrGetBin(0x4102, binBuf, sizeof(binBuf)) == 0 && std::memcmp(binBuf, payload, sizeof(payload)) == 0);

    Require(sceRegMgrCntlStart() == 0);
    Require(sceRegMgrCntSetInitReinst(0) == 0);
    Require(sceRegMgrToolGetInfo(&info, sizeof(info)) == 0);
    Require(info.hddStopped == 0u);
    Require(info.initReinst == 0u);
}

static void CheckIntValidationAndEvents() {
    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrSetInt(0x4200, 77) == 0);
    Require(sceRegMgrSetStr(0x4201, "text", 5) == 0);
    Require(sceRegMgrSetInt(0x4202, -9) == 0);

    Require(sceRegMgrCheckIntVal(0x4200, 77) == 0);
    Require(sceRegMgrCheckIntVal(0x4200, 78) == kErrInvalidParam);
    Require(sceRegMgrCheckIntVal(0x4201, 0) == kErrInvalidType);
    Require(sceRegMgrCheckIntVal(0x4299, 0) == kErrNotFound);

    std::int32_t count = -1;
    Require(sceRegMgrEvtGetCnt(kConsumerA, nullptr) == kErrInvalidParam);
    errno = 61;
    Require(sceRegMgrEvtGetCnt(kConsumerA, reinterpret_cast<std::int32_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 61);
    Require(sceRegMgrEvtGetCnt(kConsumerA, &count) == 0 && count == 3);
    Require(sceRegMgrEvtGetCnt(1u, &count) == 0 && count == 0);

    std::uint32_t ids[4]{};
    std::int32_t outCount = -1;
    Require(sceRegMgrEvtGetRegId(kConsumerA, ids, -1, &outCount) == kErrInvalidParam);
    Require(sceRegMgrEvtGetRegId(kConsumerA, nullptr, 2, &outCount) == kErrInvalidParam);
    Require(sceRegMgrEvtGetRegId(kConsumerA, ids, 2, nullptr) == kErrInvalidParam);
    Require(sceRegMgrEvtGetRegId(kConsumerA, nullptr, 0, &outCount) == 0 && outCount == 0);

    errno = 61;
    Require(sceRegMgrEvtGetRegId(kConsumerA, reinterpret_cast<std::uint32_t*>(0x10), 2, &outCount) == kErrInvalidParam);
    Require(errno == 61);
    Require(sceRegMgrEvtGetCnt(kConsumerA, &count) == 0 && count == 3);

    errno = 61;
    Require(sceRegMgrEvtGetRegId(kConsumerA, ids, 2, reinterpret_cast<std::int32_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 61);
    Require(sceRegMgrEvtGetCnt(kConsumerA, &count) == 0 && count == 3);

    Require(sceRegMgrEvtGetRegId(kConsumerA, ids, 2, &outCount) == 0 && outCount == 2);
    Require(ids[0] == 0x4200u && ids[1] == 0x4201u);
    Require(sceRegMgrEvtGetCnt(kConsumerA, &count) == 0 && count == 1);
    Require(sceRegMgrEvtGetRegId(kConsumerA, ids, 4, &outCount) == 0 && outCount == 1 && ids[0] == 0x4202u);
    Require(sceRegMgrEvtGetCnt(kConsumerA, &count) == 0 && count == 0);

    Require(sceRegMgrEvtGetCntForPS4(kConsumerB, &count) == 0 && count == 3);
    Require(sceRegMgrEvtGetRegIdForPS4(kConsumerB, ids, 4, &outCount) == 0 && outCount == 3);
    Require(ids[0] == 0x4200u && ids[1] == 0x4201u && ids[2] == 0x4202u);
    Require(sceRegMgrEvtGetCntForPS4(kConsumerB, &count) == 0 && count == 0);
}

static void CheckRegionConversions() {
    std::int32_t code = -1;
    char text[16]{};

    Require(sceRegMgrSrvCnvRegionInt("J1", &code) == 0 && code == 1);
    Require(sceRegMgrSrvCnvRegionInt("UC2", &code) == 0 && code == 2);
    Require(sceRegMgrSrvCnvRegionInt("CN1", &code) == 0 && code == 12);
    Require(sceRegMgrSrvCnvRegionInt("UNKNOWN", &code) == kErrNotFound && code == 12);
    Require(sceRegMgrSrvCnvRegionInt(nullptr, &code) == kErrInvalidParam);
    Require(sceRegMgrSrvCnvRegionInt("J1", nullptr) == kErrInvalidParam);
    errno = 62;
    Require(sceRegMgrSrvCnvRegionInt(reinterpret_cast<const char*>(0x10), &code) == kErrInvalidParam);
    Require(errno == 62);
    Require(sceRegMgrSrvCnvRegionInt("J1", reinterpret_cast<std::int32_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 62);

    Require(sceRegMgrSrvCnvRegionStr(1, text, sizeof(text)) == 0 && std::strcmp(text, "J1") == 0);
    Require(sceRegMgrSrvCnvRegionStr(2, text, sizeof(text)) == 0 && std::strcmp(text, "UC2") == 0);
    Require(sceRegMgrSrvCnvRegionStr(99, text, sizeof(text)) == kErrNotFound);
    Require(sceRegMgrSrvCnvRegionStr(1, nullptr, sizeof(text)) == kErrInvalidParam);
    Require(sceRegMgrSrvCnvRegionStr(1, text, 2) == kErrBufferTooSmall);
    errno = 62;
    Require(sceRegMgrSrvCnvRegionStr(1, reinterpret_cast<char*>(0x10), sizeof(text)) == kErrInvalidParam);
    Require(errno == 62);

#ifdef _WIN32
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    const std::size_t page = sysInfo.dwPageSize;
    auto* pages = static_cast<char*>(VirtualAlloc(nullptr, page * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    Require(pages != nullptr);
    DWORD prev = 0;
    Require(VirtualProtect(pages + page, page, PAGE_NOACCESS, &prev) != 0);
#else
    const std::size_t page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    auto* pages = static_cast<char*>(mmap(nullptr, page * 2, PROT_READ | PROT_WRITE,
                                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
    Require(mprotect(pages + page, page, PROT_NONE) == 0);
#endif
    char* boundaryStr = pages + page - 3;
    std::memcpy(boundaryStr, "J1", 3);
    code = 0;
    errno = 63;
    Require(sceRegMgrSrvCnvRegionInt(boundaryStr, &code) == 0 && code == 1);
    Require(errno == 63);

    std::memcpy(boundaryStr, "J1X", 3);
    errno = 63;
    Require(sceRegMgrSrvCnvRegionInt(boundaryStr, &code) == kErrInvalidParam);
    Require(errno == 63);

#ifdef _WIN32
    Require(VirtualFree(pages, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(pages, page * 2) == 0);
#endif
}

static void CheckBackupAndRestore() {
    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrSetInt(0x4300, -42) == 0);
    Require(sceRegMgrSetStr(0x4301, "hello-backup", 13) == 0);
    const std::uint8_t blob[] = {0xde, 0xad, 0xbe, 0xef};
    Require(sceRegMgrSetBin(0x4302, blob, sizeof(blob)) == 0);

    std::size_t needed = 0;
    Require(sceRegMgrBackupNeedMem(nullptr) == kErrInvalidParam);
    errno = 64;
    Require(sceRegMgrBackupNeedMem(reinterpret_cast<std::size_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 64);
    Require(sceRegMgrBackupNeedMem(&needed) == 0 && needed > 20);

    std::size_t ps4Needed = 0;
    Require(sceRegMgrBackupNeedMemForPS4(&ps4Needed) == 0 && ps4Needed == needed);

    std::vector<std::uint8_t> ps5Image(needed);
    std::size_t written = 0;
    Require(sceRegMgrBackupPullData(nullptr, needed, &written) == kErrInvalidParam);
    Require(sceRegMgrBackupPullData(ps5Image.data(), needed - 1, &written) == kErrBufferTooSmall);
    errno = 64;
    Require(sceRegMgrBackupPullData(reinterpret_cast<void*>(0x10), needed, &written) == kErrInvalidParam);
    Require(errno == 64);
    Require(sceRegMgrBackupPullData(ps5Image.data(), ps5Image.size(), &written) == 0 && written == needed);

    std::vector<std::uint8_t> gkpImage(needed);
    Require(sceRegMgrBackupPullDataGkp(gkpImage.data(), gkpImage.size(), &written) == 0 && written == needed);

    std::vector<std::uint8_t> ps4Image(needed);
    Require(sceRegMgrBackupPullDataForPS4(ps4Image.data(), ps4Image.size(), &written) == 0 && written == needed);

    Require(sceRegMgrBackupPushData(gkpImage.data(), gkpImage.size()) == kErrInvalidParam);
    Require(sceRegMgrBackupPushDataGkp(ps4Image.data(), ps4Image.size()) == kErrInvalidParam);
    Require(sceRegMgrBackupPushDataForPS4(ps5Image.data(), ps5Image.size()) == kErrInvalidParam);

    std::vector<std::uint8_t> corrupted = ps5Image;
    corrupted.back() ^= 0xffu;
    Require(sceRegMgrBackupPushData(corrupted.data(), corrupted.size()) == kErrInvalidParam);
    Require(sceRegMgrBackupPushData(ps5Image.data(), ps5Image.size() - 1) == kErrInvalidParam);
    Require(sceRegMgrBackupPushData(nullptr, needed) == kErrInvalidParam);
    errno = 64;
    Require(sceRegMgrBackupPushData(reinterpret_cast<const void*>(0x10), needed) == kErrInvalidParam);
    Require(errno == 64);

    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrDrvGetEntCnt() == 0);

    Require(sceRegMgrBackupPushData(ps5Image.data(), ps5Image.size()) == 0);
    std::int32_t intVal = 0;
    char strBuf[32]{};
    std::uint8_t binBuf[8]{};
    Require(sceRegMgrGetInt(0x4300, &intVal) == 0 && intVal == -42);
    Require(sceRegMgrGetStr(0x4301, strBuf, sizeof(strBuf)) == 0 && std::strcmp(strBuf, "hello-backup") == 0);
    Require(sceRegMgrGetBin(0x4302, binBuf, sizeof(binBuf)) == 0 && std::memcmp(binBuf, blob, sizeof(blob)) == 0);

    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrBackupPushDataGkp(gkpImage.data(), gkpImage.size()) == 0);
    Require(sceRegMgrDrvGetEntCnt() == 3);

    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrBackupPushDataForPS4(ps4Image.data(), ps4Image.size()) == 0);
    Require(sceRegMgrDrvGetEntCnt() == 3);
}

static void CheckDriverAndToolInspection() {
    Require(sceRegMgrCntlDeleteReg() == 0);
    const int baseUpdates = sceRegMgrDrvGetUpdateCnt();
    Require(sceRegMgrToolGetUpdateCnt() == baseUpdates);

    Require(sceRegMgrSetInt(0x4402, 555) == 0);
    Require(sceRegMgrSetStr(0x4400, "first", 6) == 0);
    const std::uint8_t bytes[] = {7, 8, 9};
    Require(sceRegMgrSetBin(0x4401, bytes, sizeof(bytes)) == 0);

    Require(sceRegMgrDrvGetUpdateCnt() == baseUpdates + 3);
    Require(sceRegMgrToolGetUpdateCnt() == baseUpdates + 3);
    Require(sceRegMgrDrvGetEntCnt() == 3);
    Require(sceRegMgrToolGetEntryCnt() == 3);

    std::int32_t handle = 0;
    Require(sceRegMgrDrvDataOpen(nullptr) == kErrInvalidParam);
    errno = 65;
    Require(sceRegMgrDrvDataOpen(reinterpret_cast<std::int32_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 65);
    Require(sceRegMgrDrvDataOpen(&handle) == 0 && handle > 0);

    std::int64_t key = 0;
    std::int32_t type = -1;
    std::size_t outSize = 0;
    char text[16]{};
    Require(sceRegMgrDrvDataCheckGet(handle, 0, &key, &type, text, 3, &outSize) == kErrBufferTooSmall);
    Require(sceRegMgrDrvDataCheckGet(handle, 0, &key, &type, text, sizeof(text), &outSize) == 0);
    Require(key == 0x4400 && type == 1 && outSize == 6 && std::strcmp(text, "first") == 0);

    std::uint8_t binOut[8]{};
    Require(sceRegMgrDrvDataCheckGet(handle, 1, &key, &type, binOut, sizeof(binOut), &outSize) == 0);
    Require(key == 0x4401 && type == 2 && outSize == 3 && std::memcmp(binOut, bytes, 3) == 0);

    std::int32_t intOut = 0;
    Require(sceRegMgrDrvDataCheckGet(handle, 2, &key, &type, &intOut, sizeof(intOut), &outSize) == 0);
    Require(key == 0x4402 && type == 0 && outSize == 4 && intOut == 555);

    Require(sceRegMgrDrvDataCheckGet(handle, 3, &key, &type, nullptr, 0, &outSize) == kErrNotFound);
    Require(sceRegMgrDrvDataCheckGet(handle, -1, &key, &type, nullptr, 0, &outSize) == kErrInvalidParam);
    errno = 65;
    Require(sceRegMgrDrvDataCheckGet(handle, 0, reinterpret_cast<std::int64_t*>(0x10), nullptr, nullptr, 0, nullptr) == kErrInvalidParam);
    Require(errno == 65);

    Require(sceRegMgrDrvDataClose(handle) == 0);
    Require(sceRegMgrDrvDataClose(handle) == kErrInvalidParam);
    Require(sceRegMgrDrvDataClose(0) == kErrInvalidParam);
    Require(sceRegMgrDrvDataCheckGet(handle, 0, &key, &type, nullptr, 0, nullptr) == kErrInvalidParam);

    std::vector<std::int32_t> handles;
    for (int index = 0; index < 64; ++index) {
        std::int32_t h = 0;
        Require(sceRegMgrDrvDataOpen(&h) == 0 && h > 0);
        handles.push_back(h);
    }
    std::int32_t overflowHandle = 0;
    Require(sceRegMgrDrvDataOpen(&overflowHandle) == kErrOutOfMemory);
    for (std::int32_t h : handles) {
        Require(sceRegMgrDrvDataClose(h) == 0);
    }

    std::int32_t beforeFailHandle = 0;
    Require(sceRegMgrDrvDataOpen(&beforeFailHandle) == 0 && beforeFailHandle > 0);
    Require(sceRegMgrDrvDataClose(beforeFailHandle) == 0);
    errno = 65;
    Require(sceRegMgrDrvDataOpen(reinterpret_cast<std::int32_t*>(0x10)) == kErrInvalidParam);
    Require(errno == 65);
    std::int32_t afterFailHandle = 0;
    Require(sceRegMgrDrvDataOpen(&afterFailHandle) == 0 && afterFailHandle == beforeFailHandle + 1);
    Require(sceRegMgrDrvDataClose(afterFailHandle) == 0);

    Require(sceRegMgrCntlDeleteReg() == 0);
    std::vector<std::uint8_t> oneMiB(1024 * 1024, 0x5au);
    for (std::uint32_t index = 0; index < 12; ++index) {
        oneMiB[0] = static_cast<std::uint8_t>(index);
        Require(sceRegMgrSetBin(0x5000u + index, oneMiB.data(), oneMiB.size()) == 0);
    }
    std::vector<std::int32_t> sharedHandles;
    for (int index = 0; index < 64; ++index) {
        std::int32_t h = 0;
        Require(sceRegMgrDrvDataOpen(&h) == 0 && h > 0);
        sharedHandles.push_back(h);
    }
    for (std::size_t index = 1; index < sharedHandles.size(); ++index) {
        Require(sceRegMgrDrvDataClose(sharedHandles[index]) == 0);
    }
    const std::int32_t snap1 = sharedHandles[0];
    Require(sceRegMgrSetInt(0x5100, 1) == 0);
    std::int32_t snap2 = 0;
    Require(sceRegMgrDrvDataOpen(&snap2) == 0 && snap2 > 0);
    Require(sceRegMgrDrvDataCheckGet(snap1, 12, &key, &type, nullptr, 0, &outSize) == kErrNotFound);
    Require(sceRegMgrDrvDataCheckGet(snap2, 12, &key, &type, &intOut, sizeof(intOut), &outSize) == 0);
    Require(key == 0x5100 && type == 0 && intOut == 1);

    Require(sceRegMgrSetInt(0x5100, 2) == 0);
    std::int32_t snap3 = 0;
    Require(sceRegMgrDrvDataOpen(&snap3) == kErrOutOfMemory);
    Require(sceRegMgrDrvDataClose(snap1) == 0);
    Require(sceRegMgrDrvDataOpen(&snap3) == 0 && snap3 > 0);
    Require(sceRegMgrDrvDataCheckGet(snap3, 12, &key, &type, &intOut, sizeof(intOut), &outSize) == 0);
    Require(key == 0x5100 && intOut == 2);
    Require(sceRegMgrDrvDataClose(snap2) == 0);
    Require(sceRegMgrDrvDataClose(snap3) == 0);

    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrSetInt(0x4402, 555) == 0);
    Require(sceRegMgrSetStr(0x4400, "first", 6) == 0);
    Require(sceRegMgrSetBin(0x4401, bytes, sizeof(bytes)) == 0);
    const int restoredUpdates = sceRegMgrDrvGetUpdateCnt();

    type = -1;
    intOut = 0;
    outSize = 0;
    Require(sceRegMgrToolDataCheckGet(0x4402, &type, &intOut, sizeof(intOut), &outSize) == 0);
    Require(type == 0 && intOut == 555 && outSize == 4);
    Require(sceRegMgrToolDataCheckGet(0x4400, &type, text, 2, &outSize) == kErrBufferTooSmall);
    Require(sceRegMgrToolDataCheckGet(0x4499, &type, &intOut, sizeof(intOut), &outSize) == kErrNotFound);
    errno = 65;
    Require(sceRegMgrToolDataCheckGet(0x4402, reinterpret_cast<std::int32_t*>(0x10), nullptr, 0, nullptr) == kErrInvalidParam);
    Require(errno == 65);

    SceRegMgrToolInfo info{};
    Require(sceRegMgrToolGetInfo(nullptr, sizeof(info)) == kErrInvalidParam);
    Require(sceRegMgrToolGetInfo(&info, sizeof(info) - 1) == kErrBufferTooSmall);
    errno = 65;
    Require(sceRegMgrToolGetInfo(reinterpret_cast<void*>(0x10), sizeof(info)) == kErrInvalidParam);
    Require(errno == 65);
    Require(sceRegMgrToolGetInfo(&info, sizeof(info)) == 0);
    Require(info.entryCount == 3u && info.updateCount == static_cast<std::uint32_t>(restoredUpdates));
}

static void CheckLoggingAndPrintInfo() {
    Require(sceRegMgrCntlDeleteReg() == 0);
    Require(sceRegMgrLogStart() == 0);
    Require(sceRegMgrSetInt(0x4500, 10) == 0);
    Require(sceRegMgrSetStr(0x4501, "log", 4) == 0);

    char smallBuf[4]{};
    std::size_t written = 0;
    Require(sceRegMgrLogPull(nullptr, 64, &written) == kErrInvalidParam);
    Require(sceRegMgrLogPull(smallBuf, 0, &written) == kErrInvalidParam);
    Require(sceRegMgrLogPull(smallBuf, sizeof(smallBuf), &written) == kErrBufferTooSmall);
    errno = 66;
    Require(sceRegMgrLogPull(reinterpret_cast<char*>(0x10), 128, &written) == kErrInvalidParam);
    Require(errno == 66);

    char logBuf[256]{};
    Require(sceRegMgrLogPull(logBuf, sizeof(logBuf), &written) == 0 && written > 0);
    const std::string logText(logBuf, written);
    Require(logText.find("LOG_START\n") != std::string::npos);
    Require(logText.find("SET_INT:0x4500\n") != std::string::npos);
    Require(logText.find("SET_STR:0x4501\n") != std::string::npos);

    Require(sceRegMgrLogPull(logBuf, sizeof(logBuf), &written) == 0 && written == 0 && logBuf[0] == '\0');

    for (std::int32_t index = 0; index < 300; ++index) {
        Require(sceRegMgrSetInt(0x4600, index) == 0);
    }
    SceRegMgrToolInfo logInfo{};
    Require(sceRegMgrToolGetInfo(&logInfo, sizeof(logInfo)) == 0 && logInfo.logCount == 256u);
    std::string drainedLogs;
    while (true) {
        char chunkBuf[256]{};
        std::size_t chunkWritten = 0;
        Require(sceRegMgrLogPull(chunkBuf, sizeof(chunkBuf), &chunkWritten) == 0);
        if (chunkWritten == 0) break;
        drainedLogs.append(chunkBuf, chunkWritten);
    }
    std::size_t lineCount = 0;
    for (char c : drainedLogs) {
        if (c == '\n') ++lineCount;
    }
    Require(lineCount == 256u);
    Require(sceRegMgrToolGetInfo(&logInfo, sizeof(logInfo)) == 0 && logInfo.logCount == 0u);
    Require(sceRegMgrResetVal(0x4600, 0) == 0);

    std::size_t infoNeeded = 0;
    Require(sceRegMgrPrintInfo(nullptr, 0, nullptr) == kErrInvalidParam);
    Require(sceRegMgrPrintInfo(nullptr, 0, &infoNeeded) == 0 && infoNeeded > 16);
    Require(sceRegMgrPrintInfo(smallBuf, sizeof(smallBuf), &written) == kErrBufferTooSmall);
    errno = 66;
    Require(sceRegMgrPrintInfo(reinterpret_cast<char*>(0x10), 256, &written) == kErrInvalidParam);
    Require(errno == 66);

    char infoBuf[256]{};
    Require(sceRegMgrPrintInfo(infoBuf, sizeof(infoBuf), &written) == 0);
    Require(written + 1 == infoNeeded);
    const std::string infoText(infoBuf);
    Require(infoText.find("version=0x01140001") != std::string::npos);
    Require(infoText.find("entries=2") != std::string::npos);
    Require(infoText.find("logging=1") != std::string::npos);
}

static void CheckRemainingUnimplementedExports() {
    std::int32_t out = 0;
    Require(ReportsNotImplemented("sceRegMgrGetIntInitVal", [&] { sceRegMgrGetIntInitVal(0x1000, &out); }));
    Require(ReportsNotImplemented("sceRegMgrGetStrInitVal", [&] { sceRegMgrGetStrInitVal(); }));
    Require(ReportsNotImplemented("sceRegMgrGetBinInitVal", [&] { sceRegMgrGetBinInitVal(); }));
    Require(ReportsNotImplemented("sceRegMgrSrvGetMachineType", [&] { sceRegMgrSrvGetMachineType(); }));
    Require(ReportsNotImplemented("sceRegMgrSrvGetQAFforReg", [&] { sceRegMgrSrvGetQAFforReg(); }));
    Require(ReportsNotImplemented("sceRegMgrSrvGetRealMachineType", [&] { sceRegMgrSrvGetRealMachineType(); }));
    Require(ReportsNotImplemented("sceRegMgrSrvGetRegion", [&] { sceRegMgrSrvGetRegion(); }));
    Require(ReportsNotImplemented("sceRegMgrSrvGetRegionStr", [&] { sceRegMgrSrvGetRegionStr(); }));
    Require(ReportsNotImplemented("sceRegMgrGetInitError", [&] { sceRegMgrGetInitError(); }));
    Require(ReportsNotImplemented("sceRegMgrGetVersionForPS4", [&] { sceRegMgrGetVersionForPS4(); }));
    Require(ReportsNotImplemented("sceRegMgrSetbin", [&] { sceRegMgrSetbin(); }));
}

int main() {
    CheckControlAndNvsRecovery();
    CheckIntValidationAndEvents();
    CheckRegionConversions();
    CheckBackupAndRestore();
    CheckDriverAndToolInspection();
    CheckLoggingAndPrintInfo();
    CheckRemainingUnimplementedExports();
    return 0;
}
