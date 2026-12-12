#pragma once

#include "prx/libSceNpTrophy2/include/NpTrophy2Types.hpp"
#include "SceTypes.hpp"

extern "C" {

int APS5_VABI sceNpTrophy2SystemCreateContext(int* context, uint64_t options);
int APS5_VABI sceNpTrophy2SystemDestroyContext(int context);
int APS5_VABI sceNpTrophy2SystemCreateHandle(int* handle);
int APS5_VABI sceNpTrophy2SystemDestroyHandle(int handle);
int APS5_VABI sceNpTrophy2SystemAbortHandle(int handle);
int APS5_VABI sceNpTrophy2SystemCheckCallback(int context);
int APS5_VABI sceNpTrophy2SystemRegisterTitleSyncedCallback(int context, NpTrophy2SystemTitleSyncedCallback callback, void* userdata);
int APS5_VABI sceNpTrophy2SystemUnregisterTitleSyncedCallback(int context, int callbackId);
int APS5_VABI sceNpTrophy2SystemRegisterTitleUpdateCallback(int context, NpTrophy2SystemTitleUpdateCallback callback, void* userdata);
int APS5_VABI sceNpTrophy2SystemUnregisterTitleUpdateCallback(int context, int callbackId);
int APS5_VABI sceNpTrophy2SystemBuildTitleIconUri(int context, const char* npTitleId, uint32_t serviceLabel, char* uriBuffer, size_t bufferSize, size_t* requiredSize);
int APS5_VABI sceNpTrophy2SystemBuildGroupIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int groupId, char* uriBuffer, size_t bufferSize, size_t* requiredSize);
int APS5_VABI sceNpTrophy2SystemBuildTrophyIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int trophyId, char* uriBuffer, size_t bufferSize, size_t* requiredSize);
int APS5_VABI sceNpTrophy2SystemBuildRewardIconUri(int context, const char* npTitleId, uint32_t serviceLabel, int rewardId, char* uriBuffer, size_t bufferSize, size_t* requiredSize);
int APS5_VABI sceNpTrophy2SystemBuildBgImageIconUri(int context, const char* npTitleId, uint32_t serviceLabel, char* uriBuffer, size_t bufferSize, size_t* requiredSize);
int APS5_VABI sceNpTrophy2SystemGetTrpIconByUri(int context, int handle, const char* uri, void* buffer, size_t* size);
int APS5_VABI sceNpTrophy2SystemGetTrophyTitleConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, NpTrophy2SystemTitleConf* conf);
int APS5_VABI sceNpTrophy2SystemGetTrophyTitleDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, NpTrophy2GameDetails* details);
int APS5_VABI sceNpTrophy2SystemGetTrophyTitleData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, NpTrophy2GameData* data);
int APS5_VABI sceNpTrophy2SystemGetTrophyGroupConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2SystemGroupConf* conf);
int APS5_VABI sceNpTrophy2SystemGetTrophyGroupDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2GroupDetails* details);
int APS5_VABI sceNpTrophy2SystemGetTrophyGroupData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int groupId, NpTrophy2GroupData* data);
int APS5_VABI sceNpTrophy2SystemGetTrophyConf(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2SystemTrophyConf* conf);
int APS5_VABI sceNpTrophy2SystemGetTrophyDetails(int context, int handle, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2Details* details);
int APS5_VABI sceNpTrophy2SystemGetTrophyData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId, NpTrophy2Data* data);
int APS5_VABI sceNpTrophy2SystemGetTrophySetArray(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, uint32_t offset, uint32_t limit, NpTrophy2Details* detailsArray, NpTrophy2Data* dataArray, uint32_t* count);
int APS5_VABI sceNpTrophy2SystemListAllTitles(int context, int handle, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count);
int APS5_VABI sceNpTrophy2SystemListPlayedTitles(int context, int handle, int userId, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count);
int APS5_VABI sceNpTrophy2SystemListTitlesByNpTitleId(int context, int handle, const char* npTitleId, uint32_t offset, uint32_t limit, NpTrophy2SystemTitleInfo* titles, uint32_t* count);
int APS5_VABI sceNpTrophy2SystemDebugUnlockTrophy(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId);
int APS5_VABI sceNpTrophy2SystemDebugLockTrophy(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel, int trophyId);
int APS5_VABI sceNpTrophy2SystemRemoveTitleData(int context, int handle, int userId, const char* npTitleId, uint32_t serviceLabel);
int APS5_VABI sceNpTrophy2SystemRemoveUserData(int context, int handle, int userId);
int APS5_VABI sceNpTrophy2SystemRemoveAll(int context, int handle);
int APS5_VABI sceNpTrophy2SystemCheckNetSyncTitles(void);
int APS5_VABI sceNpTrophy2SystemIsServerAvailable(void);
int APS5_VABI sceNpTrophy2CreateContext(int* context, int userId, uint32_t serviceLabel, uint64_t options);
int APS5_VABI sceNpTrophy2DestroyContext(int context);
int APS5_VABI sceNpTrophy2RegisterContext(int context, int handle, uint64_t options);
int APS5_VABI sceNpTrophy2UnregisterUnlockCallback();
int APS5_VABI sceNpTrophy2GetRewardIcon(int context, int handle, int rewardId, void* buffer, size_t* size);
int APS5_VABI sceNpTrophy2ShowTrophyList(int context);
int APS5_VABI sceNpTrophy2GetGameInfo(int context, int handle, NpTrophy2GameDetails* details, NpTrophy2GameData* data);
int APS5_VABI sceNpTrophy2GetGameIcon(int context, int handle, void* buffer, size_t* size);
int APS5_VABI sceNpTrophy2RegisterUnlockCallback(void* callback, void* userdata);
int APS5_VABI sceNpTrophy2GetGroupInfo(int context, int handle, int groupId, NpTrophy2GroupDetails* details, NpTrophy2GroupData* data);
int APS5_VABI sceNpTrophy2GetGroupInfoArray(int context, int handle, uint32_t offset, uint32_t limit, NpTrophy2GroupDetails* detailsArray, NpTrophy2GroupData* dataArray, uint32_t* count);
int APS5_VABI sceNpTrophy2GetGroupIcon(int context, int handle, int groupId, void* buffer, size_t* size);
int APS5_VABI sceNpTrophy2CreateHandle(int* handle);
int APS5_VABI sceNpTrophy2DestroyHandle(int handle);
int APS5_VABI sceNpTrophy2AbortHandle(int handle);
int APS5_VABI sceNpTrophy2GetTrophyInfo(int context, int handle, int trophyId, NpTrophy2Details* details, NpTrophy2Data* data);
int APS5_VABI sceNpTrophy2GetTrophyInfoArray(int context, int handle, uint32_t offset, uint32_t limit, NpTrophy2Details* detailsArray, NpTrophy2Data* dataArray, uint32_t* count);
int APS5_VABI sceNpTrophy2GetTrophyIcon(int context, int handle, int trophyId, void* buffer, size_t* size);

}
