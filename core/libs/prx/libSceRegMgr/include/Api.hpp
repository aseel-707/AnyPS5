#pragma once

#include <cstddef>
#include <cstdint>
#include "SceTypes.hpp"

extern "C" {

struct SceRegMgrToolInfo {
    std::uint32_t version;
    std::uint32_t entryCount;
    std::uint32_t updateCount;
    std::int32_t initLevel;
    std::uint32_t hddStopped;
    std::uint32_t initReinst;
    std::uint32_t loggingEnabled;
    std::uint32_t logCount;
};

int APS5_VABI sceRegMgrGetBin(std::int64_t optionId, void* data, int size);
int APS5_VABI sceRegMgrGetInt(std::int64_t optionId, int32_t* outInt);
int APS5_VABI sceRegMgrGetStr(std::int64_t optionId, char* outString, int stringLength);
int APS5_VABI sceRegMgrSetBin(std::uint32_t optionId, const void* data, std::size_t size);
int APS5_VABI sceRegMgrSetInt(int32_t optionId, int32_t inInt);
int APS5_VABI sceRegMgrSetStr(int32_t optionId, const char* inStirng, std::size_t stringLength);
std::int32_t APS5_VABI sceRegMgrNonSysGetInt(std::int64_t key, std::int32_t type, std::int32_t* data);
int APS5_VABI sceRegMgrCheckError(void);
int APS5_VABI sceRegMgrCheckIntVal(std::int64_t optionId, std::int32_t value);
int APS5_VABI sceRegMgrGetBinInitVal(void);
int APS5_VABI sceRegMgrGetIntInitVal(std::uint32_t optionId, std::int32_t* outInt);
int APS5_VABI sceRegMgrGetStrInitVal(void);
int APS5_VABI sceRegMgrGetVersion(void);
int APS5_VABI sceRegMgrIsChange(std::uint32_t optionId, std::uint32_t consumer);
int APS5_VABI sceRegMgrEvtGetCnt(std::uint32_t eventId, std::int32_t* outCount);
int APS5_VABI sceRegMgrEvtGetRegId(std::uint32_t eventId, std::uint32_t* outRegIds, std::int32_t maxCount, std::int32_t* outCount);
int APS5_VABI sceRegMgrResetVal(std::int32_t optionId, std::int32_t unk);
int APS5_VABI sceRegMgrSetInitLevel(std::int32_t level);
int APS5_VABI sceRegMgrSrvCnvRegionInt(const char* regionStr, std::int32_t* outRegion);
int APS5_VABI sceRegMgrSrvCnvRegionStr(std::int32_t region, char* outStr, std::size_t size);
int APS5_VABI sceRegMgrSrvGetMachineType(void);
int APS5_VABI sceRegMgrSrvGetQAFforReg(void);
int APS5_VABI sceRegMgrSrvGetRealMachineType(void);
int APS5_VABI sceRegMgrSrvGetRegion(void);
int APS5_VABI sceRegMgrSrvGetRegionStr(void);
int APS5_VABI sceRegMgrBackupNeedMem(std::size_t* outSize);
int APS5_VABI sceRegMgrBackupPullData(void* buffer, std::size_t size, std::size_t* outWritten);
int APS5_VABI sceRegMgrBackupPushData(const void* buffer, std::size_t size);
int APS5_VABI sceRegMgrBackupPullDataGkp(void* buffer, std::size_t size, std::size_t* outWritten);
int APS5_VABI sceRegMgrBackupPushDataGkp(const void* buffer, std::size_t size);
int APS5_VABI sceRegMgrCntlStart(void);
int APS5_VABI sceRegMgrCntlDeleteReg(void);
int APS5_VABI sceRegMgrCntlGetFilesCount(void);
int APS5_VABI sceRegMgrCntlGetFileName(std::int32_t index, char* outName, std::size_t size);
int APS5_VABI sceRegMgrCntSetInitReinst(std::int32_t enabled);
int APS5_VABI sceRegMgrIsInitOK(void);
int APS5_VABI sceRegMgrGetInitError(void);
int APS5_VABI sceRegMgrRecoverRegNvs(void);
int APS5_VABI sceRegMgrNonSysCheckError(void);
int APS5_VABI sceRegMgrNonSysGetBin(std::int64_t key, std::int32_t type, void* data, std::size_t size);
int APS5_VABI sceRegMgrNonSysGetStr(std::int64_t key, std::int32_t type, char* data, std::size_t size);
int APS5_VABI sceRegMgrNonSysSetBin(std::int64_t key, std::int32_t type, const void* data, std::size_t size);
int APS5_VABI sceRegMgrNonSysSetInt(std::int64_t key, std::int32_t type, std::int32_t value);
int APS5_VABI sceRegMgrNonSysSetStr(std::int64_t key, std::int32_t type, const char* data, std::size_t size);
int APS5_VABI sceRegMgrGetVersionForPS4(void);
int APS5_VABI sceRegMgrBackupNeedMemForPS4(std::size_t* outSize);
int APS5_VABI sceRegMgrBackupPullDataForPS4(void* buffer, std::size_t size, std::size_t* outWritten);
int APS5_VABI sceRegMgrBackupPushDataForPS4(const void* buffer, std::size_t size);
int APS5_VABI sceRegMgrEvtGetCntForPS4(std::uint32_t eventId, std::int32_t* outCount);
int APS5_VABI sceRegMgrEvtGetRegIdForPS4(std::uint32_t eventId, std::uint32_t* outRegIds, std::int32_t maxCount, std::int32_t* outCount);
char* APS5_VABI sceRegMgrStrncpy(char* destination, const char* source, std::size_t size);
void* APS5_VABI sceRegMgrMemset(void* destination, int value, std::size_t size);
int APS5_VABI sceRegMgrSetbin(void);
int APS5_VABI sceRegMgrToolGetUpdateCnt(void);
int APS5_VABI sceRegMgrToolGetEntryCnt(void);
int APS5_VABI sceRegMgrToolDataCheckGet(std::int64_t key, std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize);
int APS5_VABI sceRegMgrDrvGetUpdateCnt(void);
int APS5_VABI sceRegMgrDrvGetEntCnt(void);
int APS5_VABI sceRegMgrDrvDataOpen(std::int32_t* outHandle);
int APS5_VABI sceRegMgrDrvDataCheckGet(std::int32_t handle, std::int32_t index, std::int64_t* outKey, std::int32_t* outType, void* outData, std::size_t size, std::size_t* outSize);
int APS5_VABI sceRegMgrDrvDataClose(std::int32_t handle);
int APS5_VABI sceRegMgrToolGetInfo(void* outInfo, std::size_t size);
int APS5_VABI sceRegMgrLogPull(char* outBuffer, std::size_t size, std::size_t* outWritten);
int APS5_VABI sceRegMgrCntlStopHdd(void);
int APS5_VABI sceRegMgrPrintInfo(char* outBuffer, std::size_t size, std::size_t* outWritten);
int APS5_VABI sceRegMgrLogStart(void);

}
