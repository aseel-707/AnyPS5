#include "prx/libSceNpTrophy2/include/Api.hpp"
#include "prx/libSceNpTrophy2/include/NpTrophy2Constants.hpp"
#include "prx/libSceNpTrophy2/include/NpTrophy2Types.hpp"
#include "prx/libSceNpTrophy2/include/TitleTrophies.hpp"
#include "prx/libSceNpTrophy2/include/TrophyStore.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* ActiveTitle = "PPSA12345";
constexpr const char* OtherTitle = "PPSA99999";
constexpr int UserA = 0x10000001;
constexpr int UserB = 0x10000002;

void check(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::abort();
}

template <typename Call>
bool refusesKeepingErrno(Call call) {
    errno = 71;
    try {
        call();
    } catch (const std::invalid_argument&) {
        return errno == 71;
    }
    return false;
}

void writeFile(const char* path, const std::string& text) {
    std::FILE* file = std::fopen(path, "wb");
    check(file != nullptr, "test file was not created");
    const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    check(std::fclose(file) == 0 && written, "test file was not written");
}

void putBigEndian(std::string& data, std::size_t offset, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) data[offset + i] = static_cast<char>((value >> (8 * (size - 1 - i))) & 0xFF);
}

std::string makeUcp(const std::vector<std::pair<std::string, std::string>>& files) {
    std::size_t offset = 0x60 + files.size() * 0x40;
    std::size_t size = offset;
    for (const auto& file : files) size += file.second.size();
    std::string data(size, '\0');
    putBigEndian(data, 0, 0xB228C60A, 4);
    putBigEndian(data, 4, 1, 4);
    putBigEndian(data, 8, size, 8);
    putBigEndian(data, 0x10, files.size(), 4);
    putBigEndian(data, 0x14, 0x40, 4);
    std::size_t entry = 0x60;
    for (const auto& [name, contents] : files) {
        data.replace(entry, name.size(), name);
        putBigEndian(data, entry + 0x20, offset, 8);
        putBigEndian(data, entry + 0x28, contents.size(), 8);
        data.replace(offset, contents.size(), contents);
        offset += contents.size();
        entry += 0x40;
    }
    return data;
}

struct RecordedUpdate {
    int context = 0;
    int userId = 0;
    std::string titleId;
    std::uint32_t serviceLabel = 0;
};

void APS5_VABI onTitleUpdate(int context, int userId, const char* npTitleId, std::uint32_t serviceLabel, void* userdata) {
    auto* updates = static_cast<std::vector<RecordedUpdate>*>(userdata);
    updates->push_back({context, userId, npTitleId != nullptr ? npTitleId : "", serviceLabel});
}

void APS5_VABI onTitleSynced(int, int, const char*, std::uint32_t, int, void*) {}

void testContextAndHandleLifecycle() {
    int ctx1 = -1;
    int ctx2 = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx1, 0) == SCE_NP_TROPHY2_OK && ctx1 > 0, "first system context failed");
    check(sceNpTrophy2SystemCreateContext(&ctx2, 1) == SCE_NP_TROPHY2_OK && ctx2 == ctx1 + 1, "second system context failed");
    check(sceNpTrophy2SystemDestroyContext(ctx1) == SCE_NP_TROPHY2_OK, "destroy ctx1 failed");
    check(sceNpTrophy2SystemDestroyContext(ctx1) == SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT, "double destroy ctx1 did not fail");
    check(sceNpTrophy2SystemDestroyContext(ctx2) == SCE_NP_TROPHY2_OK, "destroy ctx2 failed");
    check(sceNpTrophy2SystemDestroyContext(-1) == SCE_NP_TROPHY2_ERROR_INVALID_CONTEXT, "invalid context destroy did not fail");

    int h1 = -1;
    int h2 = -1;
    check(sceNpTrophy2SystemCreateHandle(&h1) == SCE_NP_TROPHY2_OK && h1 > 0, "first system handle failed");
    check(sceNpTrophy2SystemCreateHandle(&h2) == SCE_NP_TROPHY2_OK && h2 == h1 + 1, "second system handle failed");
    check(sceNpTrophy2SystemAbortHandle(h1) == SCE_NP_TROPHY2_OK, "abort h1 failed");
    check(sceNpTrophy2SystemDestroyHandle(h1) == SCE_NP_TROPHY2_OK, "destroy h1 failed");
    check(sceNpTrophy2SystemDestroyHandle(h1) == SCE_NP_TROPHY2_ERROR_INVALID_HANDLE, "double destroy h1 did not fail");
    check(sceNpTrophy2SystemAbortHandle(h1) == SCE_NP_TROPHY2_ERROR_INVALID_HANDLE, "abort destroyed h1 did not fail");
    check(sceNpTrophy2SystemDestroyHandle(h2) == SCE_NP_TROPHY2_OK, "destroy h2 failed");

    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");
    check(sceNpTrophy2SystemAbortHandle(handle) == SCE_NP_TROPHY2_OK, "handle abort failed");
    NpTrophy2SystemTitleConf conf{};
    check(sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, ActiveTitle, 0, &conf) == SCE_NP_TROPHY2_ERROR_ABORT, "aborted handle did not return ABORT");
    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testQueriesAndDebugUnlockLock() {
    std::filesystem::create_directories("app0/sce_sys/trophy2");
    std::filesystem::create_directories("app0/sce_sys/uds");
    writeFile("app0/sce_sys/trophy2/trophy01.ucp", makeUcp({
        {"tropconf.json", R"({"defaultLanguage":"en-US","trophies":[
            {"id":"0","grade":"P"},
            {"id":"1","grade":"G","platinumTrophyId":"0"},
            {"id":"2","grade":"B","groupId":"1","hidden":true,"hasReward":true,"unlockCondition":{"udsStatId":"10","comparator":"ge","targetValue":"5","progressive":true}}
        ]})"},
        {"tropmeta_en-US.json", R"({"metadata":{"titleMetadata":{"name":"SysTitle"},"groupMetadata":[{"id":"1","name":"DLC One"}],"trophyMetadata":[
            {"id":"0","name":"Plat","detail":"All"},
            {"id":"1","name":"Gold One","detail":"Beat boss"},
            {"id":"2","name":"Collect Five","detail":"Find five","reward":"Theme"}
        ]}})" },
        {"ICON0.PNG", "PNG_TITLE_ICON"},
        {"GR001.PNG", "PNG_GROUP_1_ICON"},
        {"TROP002.PNG", "PNG_TROPHY_2_ICON"},
        {"REWARD002.PNG", "PNG_REWARD_2_ICON"},
        {"BG000.PNG", "PNG_BG_ICON"}
    }));
    writeFile("app0/sce_sys/uds/uds01.ucp", makeUcp({
        {"stats_definition.json", R"({"statDefinitionArray":[{"statId":10,"dataType":"uint32","aggregation":"latest"}]})"},
        {"stats_extraction.json", R"({"statsExtractionRuleArray":[{"condition":{"eventName":"COLLECT"},"action":{"input":"$.count","output":{"statId":10}}}]})"}
    }));

    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    NpTrophy2SystemTitleConf titleConf{};
    check(sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, ActiveTitle, 1, &titleConf) == SCE_NP_TROPHY2_OK, "GetTrophyTitleConf failed");
    check(titleConf.service_label == 1 && titleConf.num_groups == 2 && titleConf.num_trophies == 3 &&
              titleConf.num_platinum == 1 && titleConf.num_gold == 1 && titleConf.num_bronze == 1 &&
              std::string(titleConf.np_title_id) == ActiveTitle,
          "GetTrophyTitleConf mismatch");
    check(sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, OtherTitle, 1, &titleConf) == SCE_NP_TROPHY2_ERROR_TITLE_NOT_FOUND,
          "wrong title id did not fail");

    NpTrophy2GameDetails titleDetails{};
    check(sceNpTrophy2SystemGetTrophyTitleDetails(ctx, handle, ActiveTitle, 1, &titleDetails) == SCE_NP_TROPHY2_OK, "GetTrophyTitleDetails failed");
    check(std::string(titleDetails.title) == "SysTitle" && titleDetails.num_trophies == 3, "GetTrophyTitleDetails mismatch");

    NpTrophy2SystemGroupConf groupConf{};
    check(sceNpTrophy2SystemGetTrophyGroupConf(ctx, handle, ActiveTitle, 1, 1, &groupConf) == SCE_NP_TROPHY2_OK, "GetTrophyGroupConf failed");
    check(groupConf.group_id == 1 && groupConf.num_trophies == 1 && groupConf.num_bronze == 1, "GetTrophyGroupConf mismatch");
    check(sceNpTrophy2SystemGetTrophyGroupConf(ctx, handle, ActiveTitle, 1, 99, &groupConf) == SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID,
          "unknown group conf did not fail");

    NpTrophy2GroupDetails groupDetails{};
    check(sceNpTrophy2SystemGetTrophyGroupDetails(ctx, handle, ActiveTitle, 1, 1, &groupDetails) == SCE_NP_TROPHY2_OK, "GetTrophyGroupDetails failed");
    check(std::string(groupDetails.title) == "DLC One" && groupDetails.num_trophies == 1, "GetTrophyGroupDetails mismatch");

    NpTrophy2SystemTrophyConf trophyConf{};
    check(sceNpTrophy2SystemGetTrophyConf(ctx, handle, ActiveTitle, 1, 2, &trophyConf) == SCE_NP_TROPHY2_OK, "GetTrophyConf failed");
    check(trophyConf.trophy_id == 2 && trophyConf.group_id == 1 && trophyConf.hidden && trophyConf.has_reward &&
              trophyConf.target.type == NP_TROPHY2_PROGRESS_TYPE_VALUE && trophyConf.target.value == 5,
          "GetTrophyConf mismatch");
    check(sceNpTrophy2SystemGetTrophyConf(ctx, handle, ActiveTitle, 1, 99, &trophyConf) == SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID,
          "unknown trophy conf did not fail");
    check(sceNpTrophy2SystemGetTrophyConf(ctx, handle, ActiveTitle, 1, -1, &trophyConf) == SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID,
          "negative trophy conf did not fail");

    NpTrophy2Details trophyDetails{};
    check(sceNpTrophy2SystemGetTrophyDetails(ctx, handle, ActiveTitle, 1, 2, &trophyDetails) == SCE_NP_TROPHY2_OK, "GetTrophyDetails failed");
    check(std::string(trophyDetails.name) == "Collect Five" && std::string(trophyDetails.reward) == "Theme", "GetTrophyDetails mismatch");

    std::vector<RecordedUpdate> updates;
    const int cbId = sceNpTrophy2SystemRegisterTitleUpdateCallback(ctx, onTitleUpdate, &updates);
    check(cbId > 0, "RegisterTitleUpdateCallback failed");
    const int syncCbId = sceNpTrophy2SystemRegisterTitleSyncedCallback(ctx, onTitleSynced, nullptr);
    check(syncCbId > 0 && syncCbId != cbId, "RegisterTitleSyncedCallback failed");
    check(sceNpTrophy2SystemRegisterTitleUpdateCallback(ctx, nullptr, nullptr) == SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT, "null update cb accepted");
    check(sceNpTrophy2SystemRegisterTitleSyncedCallback(ctx, nullptr, nullptr) == SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT, "null synced cb accepted");

    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, 1, 1) == SCE_NP_TROPHY2_OK, "DebugUnlockTrophy failed");
    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, 1, 1) == SCE_NP_TROPHY2_ERROR_TROPHY_ALREADY_UNLOCKED,
          "duplicate DebugUnlockTrophy did not fail");
    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, 1, 99) == SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID,
          "unknown DebugUnlockTrophy did not fail");

    check(sceNpTrophy2SystemCheckCallback(ctx) == SCE_NP_TROPHY2_OK, "CheckCallback failed");
    check(updates.size() == 2 && updates[0].userId == UserA && updates[0].serviceLabel == 1 && updates[0].titleId == ActiveTitle,
          "unlock + platinum did not dispatch two title update callbacks");

    NpTrophy2GameData titleData{};
    check(sceNpTrophy2SystemGetTrophyTitleData(ctx, handle, UserA, ActiveTitle, 1, &titleData) == SCE_NP_TROPHY2_OK, "GetTrophyTitleData failed");
    check(titleData.unlocked_trophies == 2 && titleData.unlocked_platinum == 1 && titleData.unlocked_gold == 1 && titleData.progress_percentage == 85,
          "GetTrophyTitleData counts mismatch");

    NpTrophy2Data trophyData{};
    check(sceNpTrophy2SystemGetTrophyData(ctx, handle, UserA, ActiveTitle, 1, 1, &trophyData) == SCE_NP_TROPHY2_OK, "GetTrophyData failed");
    check(trophyData.unlocked && trophyData.timestamp_tick != 0, "trophy 1 not unlocked");

    NpTrophy2ApplyEvent_nid_no_patch(UserA, 1, NpTrophy2Event{"COLLECT", {{"count", 3, "3"}}});
    check(sceNpTrophy2SystemGetTrophyData(ctx, handle, UserA, ActiveTitle, 1, 2, &trophyData) == SCE_NP_TROPHY2_OK, "GetTrophyData progressive failed");
    check(!trophyData.unlocked && trophyData.progress.type == NP_TROPHY2_PROGRESS_TYPE_VALUE && trophyData.progress.value == 3,
          "progressive stat not reflected in GetTrophyData");

    NpTrophy2GroupData groupData{};
    check(sceNpTrophy2SystemGetTrophyGroupData(ctx, handle, UserA, ActiveTitle, 1, -1, &groupData) == SCE_NP_TROPHY2_OK, "GetTrophyGroupData failed");
    check(groupData.group_id == -1 && groupData.unlocked_trophies == 2 && groupData.progress_percentage == 100, "GetTrophyGroupData mismatch");

    NpTrophy2Details setDetails[2]{};
    NpTrophy2Data setData[2]{};
    std::uint32_t setCount = 0;
    check(sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, 1, 1, 2, setDetails, setData, &setCount) == SCE_NP_TROPHY2_OK,
          "GetTrophySetArray failed");
    check(setCount == 2 && setDetails[0].trophy_id == 1 && setData[0].unlocked && setDetails[1].trophy_id == 2 && !setData[1].unlocked,
          "GetTrophySetArray mismatch");

    updates.clear();
    check(sceNpTrophy2SystemDebugLockTrophy(ctx, handle, UserA, ActiveTitle, 1, 1) == SCE_NP_TROPHY2_OK, "DebugLockTrophy failed");
    check(sceNpTrophy2SystemDebugLockTrophy(ctx, handle, UserA, ActiveTitle, 1, 1) == SCE_NP_TROPHY2_ERROR_TROPHY_NOT_UNLOCKED,
          "double DebugLockTrophy did not fail");
    check(sceNpTrophy2SystemCheckCallback(ctx) == SCE_NP_TROPHY2_OK && updates.size() == 1, "lock did not dispatch callback");
    check(sceNpTrophy2SystemGetTrophyData(ctx, handle, UserA, ActiveTitle, 1, 1, &trophyData) == SCE_NP_TROPHY2_OK && !trophyData.unlocked,
          "trophy 1 still unlocked after lock");

    check(sceNpTrophy2SystemUnregisterTitleUpdateCallback(ctx, cbId) == SCE_NP_TROPHY2_OK, "UnregisterTitleUpdateCallback failed");
    check(sceNpTrophy2SystemUnregisterTitleUpdateCallback(ctx, cbId) == SCE_NP_TROPHY2_ERROR_CALLBACK_NOT_FOUND, "double unregister update cb did not fail");
    check(sceNpTrophy2SystemUnregisterTitleSyncedCallback(ctx, syncCbId) == SCE_NP_TROPHY2_OK, "UnregisterTitleSyncedCallback failed");
    check(sceNpTrophy2SystemUnregisterTitleSyncedCallback(ctx, syncCbId) == SCE_NP_TROPHY2_ERROR_CALLBACK_NOT_FOUND, "double unregister synced cb did not fail");

    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testIconUrisAndReading() {
    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    char uri[256]{};
    std::size_t required = 0;
    check(sceNpTrophy2SystemBuildTitleIconUri(ctx, ActiveTitle, 1, nullptr, 0, &required) == SCE_NP_TROPHY2_OK, "BuildTitleIconUri size query failed");
    check(sceNpTrophy2SystemBuildTitleIconUri(ctx, ActiveTitle, 1, uri, 4, &required) == SCE_NP_TROPHY2_ERROR_INSUFFICIENT_BUFFER,
          "BuildTitleIconUri small buffer did not fail");
    check(sceNpTrophy2SystemBuildTitleIconUri(ctx, ActiveTitle, 1, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_OK, "BuildTitleIconUri failed");
    check(std::string(uri) == "trophy2://PPSA12345/1/ICON0.PNG", "title icon uri mismatch");

    std::size_t iconSize = 0;
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, nullptr, &iconSize) == SCE_NP_TROPHY2_OK && iconSize == 14,
          "GetTrpIconByUri size query failed");
    char iconBuf[32]{};
    std::size_t smallSize = 4;
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &smallSize) == SCE_NP_TROPHY2_ERROR_INSUFFICIENT_BUFFER && smallSize == 14,
          "GetTrpIconByUri small buffer did not fail");
    std::size_t readSize = sizeof(iconBuf);
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &readSize) == SCE_NP_TROPHY2_OK &&
              std::string(iconBuf, readSize) == "PNG_TITLE_ICON",
          "GetTrpIconByUri content mismatch");

    check(sceNpTrophy2SystemBuildGroupIconUri(ctx, ActiveTitle, 1, 1, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_OK, "BuildGroupIconUri failed");
    readSize = sizeof(iconBuf);
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &readSize) == SCE_NP_TROPHY2_OK &&
              std::string(iconBuf, readSize) == "PNG_GROUP_1_ICON",
          "group icon content mismatch");
    check(sceNpTrophy2SystemBuildGroupIconUri(ctx, ActiveTitle, 1, -2, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_ERROR_INVALID_GROUP_ID,
          "BuildGroupIconUri invalid group did not fail");

    check(sceNpTrophy2SystemBuildTrophyIconUri(ctx, ActiveTitle, 1, 2, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_OK, "BuildTrophyIconUri failed");
    readSize = sizeof(iconBuf);
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &readSize) == SCE_NP_TROPHY2_OK &&
              std::string(iconBuf, readSize) == "PNG_TROPHY_2_ICON",
          "trophy icon content mismatch");
    check(sceNpTrophy2SystemBuildTrophyIconUri(ctx, ActiveTitle, 1, -1, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID,
          "BuildTrophyIconUri negative id did not fail");

    check(sceNpTrophy2SystemBuildRewardIconUri(ctx, ActiveTitle, 1, 2, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_OK, "BuildRewardIconUri failed");
    readSize = sizeof(iconBuf);
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &readSize) == SCE_NP_TROPHY2_OK &&
              std::string(iconBuf, readSize) == "PNG_REWARD_2_ICON",
          "reward icon content mismatch");
    check(sceNpTrophy2SystemBuildRewardIconUri(ctx, ActiveTitle, 1, -1, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_ERROR_INVALID_ARGUMENT,
          "BuildRewardIconUri negative id did not fail");

    check(sceNpTrophy2SystemBuildBgImageIconUri(ctx, ActiveTitle, 1, uri, sizeof(uri), &required) == SCE_NP_TROPHY2_OK, "BuildBgImageIconUri failed");
    readSize = sizeof(iconBuf);
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, uri, iconBuf, &readSize) == SCE_NP_TROPHY2_OK &&
              std::string(iconBuf, readSize) == "PNG_BG_ICON",
          "bg icon content mismatch");

    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, "invalid://uri", nullptr, &iconSize) == SCE_NP_TROPHY2_ERROR_INVALID_URI,
          "invalid uri scheme did not fail");
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, "trophy2://PPSA12345/1/..", nullptr, &iconSize) == SCE_NP_TROPHY2_ERROR_INVALID_URI,
          "traversal uri did not fail");
    check(sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, "trophy2://PPSA12345/1/MISSING.PNG", nullptr, &iconSize) == SCE_NP_TROPHY2_ERROR_ICON_FILE_NOT_FOUND &&
              iconSize == 0,
          "missing icon did not return ICON_FILE_NOT_FOUND");

    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testTitleListingAndRemoval() {
    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, 2, 0) == SCE_NP_TROPHY2_OK, "unlock UserA label 2 failed");
    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserB, ActiveTitle, 3, 0) == SCE_NP_TROPHY2_OK, "unlock UserB label 3 failed");

    NpTrophy2SystemTitleInfo list[8]{};
    std::uint32_t count = 0;
    check(sceNpTrophy2SystemListAllTitles(ctx, handle, 0, 8, list, &count) == SCE_NP_TROPHY2_OK, "ListAllTitles failed");
    check(count >= 3, "ListAllTitles did not list installed + stored labels");

    count = 0;
    check(sceNpTrophy2SystemListPlayedTitles(ctx, handle, UserA, 0, 8, list, &count) == SCE_NP_TROPHY2_OK, "ListPlayedTitles UserA failed");
    check(count == 2 && list[0].service_label == 1 && list[1].service_label == 2, "ListPlayedTitles UserA mismatch");

    count = 0;
    check(sceNpTrophy2SystemListTitlesByNpTitleId(ctx, handle, OtherTitle, 0, 8, list, &count) == SCE_NP_TROPHY2_OK && count == 0,
          "ListTitlesByNpTitleId unknown title should return 0");
    check(sceNpTrophy2SystemListTitlesByNpTitleId(ctx, handle, ActiveTitle, 0, 1, list, &count) == SCE_NP_TROPHY2_OK && count == 1,
          "ListTitlesByNpTitleId pagination failed");

    check(sceNpTrophy2SystemRemoveTitleData(ctx, handle, UserA, ActiveTitle, 2) == SCE_NP_TROPHY2_OK, "RemoveTitleData failed");
    count = 0;
    check(sceNpTrophy2SystemListPlayedTitles(ctx, handle, UserA, 0, 8, list, &count) == SCE_NP_TROPHY2_OK && count == 1 && list[0].service_label == 1,
          "RemoveTitleData did not remove label 2");

    check(sceNpTrophy2SystemRemoveUserData(ctx, handle, UserA) == SCE_NP_TROPHY2_OK, "RemoveUserData failed");
    count = 0;
    check(sceNpTrophy2SystemListPlayedTitles(ctx, handle, UserA, 0, 8, list, &count) == SCE_NP_TROPHY2_OK && count == 0,
          "RemoveUserData did not clear UserA");
    check(sceNpTrophy2SystemListPlayedTitles(ctx, handle, UserB, 0, 8, list, &count) == SCE_NP_TROPHY2_OK && count == 1 && list[0].service_label == 3,
          "RemoveUserData affected UserB");

    check(sceNpTrophy2SystemRemoveAll(ctx, handle) == SCE_NP_TROPHY2_OK, "RemoveAll failed");
    count = 0;
    check(sceNpTrophy2SystemListPlayedTitles(ctx, handle, UserB, 0, 8, list, &count) == SCE_NP_TROPHY2_OK && count == 0,
          "RemoveAll did not clear UserB");

    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testInvalidGuestPointers() {
    auto* bad = reinterpret_cast<void*>(0x10);
    check(refusesKeepingErrno([bad] { sceNpTrophy2SystemCreateContext(static_cast<int*>(bad), 0); }), "CreateContext bad ptr");
    check(refusesKeepingErrno([bad] { sceNpTrophy2SystemCreateHandle(static_cast<int*>(bad)); }), "CreateHandle bad ptr");

    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    std::size_t req = 0;
    char uriBuf[64]{};
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemBuildTitleIconUri(ctx, static_cast<const char*>(bad), 1, uriBuf, sizeof(uriBuf), &req); }),
          "BuildTitleIconUri bad title ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemBuildTitleIconUri(ctx, ActiveTitle, 1, static_cast<char*>(bad), sizeof(uriBuf), &req); }),
          "BuildTitleIconUri bad out ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemBuildTitleIconUri(ctx, ActiveTitle, 1, nullptr, 0, static_cast<std::size_t*>(bad)); }),
          "BuildTitleIconUri bad req ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, static_cast<const char*>(bad), nullptr, &req); }),
          "GetTrpIconByUri bad uri ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, "trophy2://PPSA12345/1/ICON0.PNG", nullptr, static_cast<std::size_t*>(bad)); }),
          "GetTrpIconByUri bad size ptr");
    req = 64;
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrpIconByUri(ctx, handle, "trophy2://PPSA12345/1/ICON0.PNG", bad, &req); }),
          "GetTrpIconByUri bad buf ptr");

    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, ActiveTitle, 1, static_cast<NpTrophy2SystemTitleConf*>(bad)); }),
          "GetTrophyTitleConf bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyTitleDetails(ctx, handle, ActiveTitle, 1, static_cast<NpTrophy2GameDetails*>(bad)); }),
          "GetTrophyTitleDetails bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyTitleData(ctx, handle, UserA, ActiveTitle, 1, static_cast<NpTrophy2GameData*>(bad)); }),
          "GetTrophyTitleData bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyGroupConf(ctx, handle, ActiveTitle, 1, 1, static_cast<NpTrophy2SystemGroupConf*>(bad)); }),
          "GetTrophyGroupConf bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyGroupDetails(ctx, handle, ActiveTitle, 1, 1, static_cast<NpTrophy2GroupDetails*>(bad)); }),
          "GetTrophyGroupDetails bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyGroupData(ctx, handle, UserA, ActiveTitle, 1, 1, static_cast<NpTrophy2GroupData*>(bad)); }),
          "GetTrophyGroupData bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyConf(ctx, handle, ActiveTitle, 1, 1, static_cast<NpTrophy2SystemTrophyConf*>(bad)); }),
          "GetTrophyConf bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyDetails(ctx, handle, ActiveTitle, 1, 1, static_cast<NpTrophy2Details*>(bad)); }),
          "GetTrophyDetails bad ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophyData(ctx, handle, UserA, ActiveTitle, 1, 1, static_cast<NpTrophy2Data*>(bad)); }),
          "GetTrophyData bad ptr");

    std::uint32_t count = 77;
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, 1, 0, 1, static_cast<NpTrophy2Details*>(bad), nullptr, &count); }),
          "GetTrophySetArray bad details ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, 1, 0, 1, nullptr, static_cast<NpTrophy2Data*>(bad), &count); }),
          "GetTrophySetArray bad data ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, 1, 0, 1, nullptr, nullptr, static_cast<std::uint32_t*>(bad)); }),
          "GetTrophySetArray bad count ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemListAllTitles(ctx, handle, 0, 1, static_cast<NpTrophy2SystemTitleInfo*>(bad), &count); }),
          "ListAllTitles bad titles ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemListAllTitles(ctx, handle, 0, 1, nullptr, static_cast<std::uint32_t*>(bad)); }),
          "ListAllTitles bad count ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemListTitlesByNpTitleId(ctx, handle, static_cast<const char*>(bad), 0, 1, nullptr, &count); }),
          "ListTitlesByNpTitleId bad title ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, static_cast<const char*>(bad), 1, 0); }),
          "DebugUnlockTrophy bad title ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemDebugLockTrophy(ctx, handle, UserA, static_cast<const char*>(bad), 1, 0); }),
          "DebugLockTrophy bad title ptr");
    check(refusesKeepingErrno([&] { sceNpTrophy2SystemRemoveTitleData(ctx, handle, UserA, static_cast<const char*>(bad), 1); }),
          "RemoveTitleData bad title ptr");
    check(count == 77, "failed query modified count");

    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testPackageFreeModelAndCaseInsensitiveScan() {
    writeFile("app0/sce_sys/trophy2/TROPHY07.UCP", makeUcp({
        {"tropconf.json", R"({"defaultLanguage":"en-US","trophies":[{"id":"0","grade":"B"}]})"},
        {"tropmeta_en-US.json", R"({"metadata":{"titleMetadata":{"name":"UpperCase"},"groupMetadata":[],"trophyMetadata":[{"id":"0","name":"T0","detail":"D0"}]}})"}
    }));
    const auto installed = NpTrophy2::InstalledServiceLabels();
    check(std::find(installed.begin(), installed.end(), 7u) != installed.end(), "case-insensitive trophy UCP filename was not discovered");

    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    constexpr std::uint32_t noPkgLabel = 5;
    NpTrophy2SystemTitleConf conf{};
    check(sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, ActiveTitle, noPkgLabel, &conf) == SCE_NP_TROPHY2_OK, "package-free conf failed");
    check(conf.num_trophies == 1 && conf.num_bronze == 1, "package-free default count mismatch");
    NpTrophy2Details det{};
    check(sceNpTrophy2SystemGetTrophyDetails(ctx, handle, ActiveTitle, noPkgLabel, 0, &det) == SCE_NP_TROPHY2_OK && det.trophy_id == 0,
          "package-free default trophy lookup failed");
    check(sceNpTrophy2SystemGetTrophyDetails(ctx, handle, ActiveTitle, noPkgLabel, 1, &det) == SCE_NP_TROPHY2_ERROR_INVALID_TROPHY_ID,
          "package-free unrecorded trophy lookup did not fail");

    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, noPkgLabel, 0) == SCE_NP_TROPHY2_OK, "package-free unlock 0 failed");
    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, noPkgLabel, 1) == SCE_NP_TROPHY2_OK, "package-free unlock 1 failed");

    check(sceNpTrophy2SystemGetTrophyTitleConf(ctx, handle, ActiveTitle, noPkgLabel, &conf) == SCE_NP_TROPHY2_OK, "package-free conf after unlock failed");
    check(conf.num_trophies == 2 && conf.num_bronze == 2, "package-free conf did not reflect both recorded trophies");
    NpTrophy2GameData gameData{};
    check(sceNpTrophy2SystemGetTrophyTitleData(ctx, handle, UserA, ActiveTitle, noPkgLabel, &gameData) == SCE_NP_TROPHY2_OK, "package-free title data failed");
    check(gameData.unlocked_trophies == 2 && gameData.unlocked_bronze == 2 && gameData.progress_percentage == 100, "package-free title data mismatch");

    NpTrophy2Details setDetails[4]{};
    NpTrophy2Data setData[4]{};
    std::uint32_t setCount = 0;
    check(sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, noPkgLabel, 0, 4, setDetails, setData, &setCount) == SCE_NP_TROPHY2_OK,
          "package-free set array failed");
    check(setCount == 2 && setDetails[0].trophy_id == 0 && setData[0].unlocked && setDetails[1].trophy_id == 1 && setData[1].unlocked,
          "package-free set array did not enumerate all recorded trophies");

    setCount = 0;
    check(sceNpTrophy2SystemGetTrophySetArray(ctx, handle, UserA, ActiveTitle, noPkgLabel, 1, 1, setDetails, setData, &setCount) == SCE_NP_TROPHY2_OK,
          "package-free set array pagination failed");
    check(setCount == 1 && setDetails[0].trophy_id == 1 && setData[0].unlocked, "package-free pagination mismatch");

    check(sceNpTrophy2SystemRemoveTitleData(ctx, handle, UserA, ActiveTitle, noPkgLabel) == SCE_NP_TROPHY2_OK, "package-free cleanup failed");
    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

void testRemovalNotificationsAndStoreErrors() {
    int ctx = -1;
    int handle = -1;
    check(sceNpTrophy2SystemCreateContext(&ctx, 0) == SCE_NP_TROPHY2_OK, "ctx create failed");
    check(sceNpTrophy2SystemCreateHandle(&handle) == SCE_NP_TROPHY2_OK, "handle create failed");

    std::vector<RecordedUpdate> updates;
    const int cbId = sceNpTrophy2SystemRegisterTitleUpdateCallback(ctx, onTitleUpdate, &updates);
    check(cbId > 0, "callback register failed");

    check(sceNpTrophy2SystemRemoveTitleData(ctx, handle, UserA, ActiveTitle, 9) == SCE_NP_TROPHY2_OK, "no-op RemoveTitleData failed");
    check(sceNpTrophy2SystemCheckCallback(ctx) == SCE_NP_TROPHY2_OK && updates.empty(), "no-op RemoveTitleData sent spurious update");

    check(sceNpTrophy2SystemDebugUnlockTrophy(ctx, handle, UserA, ActiveTitle, 9, 0) == SCE_NP_TROPHY2_OK, "unlock label 9 failed");
    check(sceNpTrophy2SystemCheckCallback(ctx) == SCE_NP_TROPHY2_OK, "drain callback failed");
    updates.clear();

    const auto statPath = NpTrophy2::TitleStats().RecordPath(UserA, 9);
    std::filesystem::create_directories(statPath / "nested");
    bool statRemovalThrew = false;
    try {
        sceNpTrophy2SystemRemoveTitleData(ctx, handle, UserA, ActiveTitle, 9);
    } catch (const std::filesystem::filesystem_error&) {
        statRemovalThrew = true;
    }
    check(statRemovalThrew, "blocked stat deletion did not propagate error");
    check(sceNpTrophy2SystemCheckCallback(ctx) == SCE_NP_TROPHY2_OK && updates.size() == 1 && updates[0].serviceLabel == 9,
          "committed unlock deletion did not notify listeners when stat deletion failed");
    std::filesystem::remove_all(statPath);

    const auto written = WrittenPaths_nid_no_patch();
    const auto trophyDir = NpTrophy2::TitleStore().RecordPath(UserA, 9).parent_path().lexically_normal();
    check(std::find(written.begin(), written.end(), trophyDir) != written.end(), "record deletion did not track parent directory write");

    const auto absentDir = std::filesystem::current_path() / "absent-store";
    NpTrophy2::TrophyStore absentStore(absentDir);
    check(!absentStore.RemoveUser(UserA), "absent dir RemoveUser reported change");
    check(!absentStore.RemoveAll(), "absent dir RemoveAll reported change");
    check(absentStore.ListServiceLabels(std::nullopt).empty(), "absent dir ListServiceLabels not empty");

    const auto fileAsDir = std::filesystem::current_path() / "file-not-dir";
    writeFile(fileAsDir.string().c_str(), "not a directory");
    NpTrophy2::TrophyStore badTrophyStore(fileAsDir);
    NpTrophy2::StatStore badStatStore(fileAsDir);
    auto expectFsError = [](auto fn) {
        try {
            fn();
        } catch (const std::filesystem::filesystem_error&) {
            return true;
        }
        return false;
    };
    check(expectFsError([&] { badTrophyStore.RemoveUser(UserA); }), "TrophyStore::RemoveUser swallowed directory error");
    check(expectFsError([&] { badTrophyStore.RemoveAll(); }), "TrophyStore::RemoveAll swallowed directory error");
    check(expectFsError([&] { (void)badTrophyStore.ListServiceLabels(std::nullopt); }), "TrophyStore::ListServiceLabels swallowed directory error");
    check(expectFsError([&] { badStatStore.RemoveUser(UserA); }), "StatStore::RemoveUser swallowed directory error");
    check(expectFsError([&] { badStatStore.RemoveAll(); }), "StatStore::RemoveAll swallowed directory error");
    check(expectFsError([&] { (void)badStatStore.ListServiceLabels(std::nullopt); }), "StatStore::ListServiceLabels swallowed directory error");

    const auto trophyPkgDir = std::filesystem::current_path() / "app0" / "sce_sys" / "trophy2";
    const auto trophyPkgBackup = std::filesystem::current_path() / "app0" / "sce_sys" / "trophy2.bak";
    std::filesystem::rename(trophyPkgDir, trophyPkgBackup);
    check(NpTrophy2::InstalledServiceLabels().empty(), "missing trophy2 dir did not return empty label list");
    writeFile(trophyPkgDir.string().c_str(), "not a directory");
    check(expectFsError([&] { (void)NpTrophy2::InstalledServiceLabels(); }), "InstalledServiceLabels swallowed directory scan error");
    std::filesystem::remove(trophyPkgDir);
    std::filesystem::rename(trophyPkgBackup, trophyPkgDir);

    check(sceNpTrophy2SystemUnregisterTitleUpdateCallback(ctx, cbId) == SCE_NP_TROPHY2_OK, "unregister failed");
    check(sceNpTrophy2SystemDestroyHandle(handle) == SCE_NP_TROPHY2_OK, "handle destroy failed");
    check(sceNpTrophy2SystemDestroyContext(ctx) == SCE_NP_TROPHY2_OK, "ctx destroy failed");
}

}

int main() {
    const auto previous = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() / ("anyps5-trophy-system-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(root / "app0" / "sce_sys");
    std::filesystem::current_path(root);
    writeFile("app0/sce_sys/param.json", R"({"titleId":"PPSA12345","localizedParameters":{"en-US":{"titleName":"SysExample"}}})");
    testContextAndHandleLifecycle();
    testQueriesAndDebugUnlockLock();
    testIconUrisAndReading();
    testTitleListingAndRemoval();
    testPackageFreeModelAndCaseInsensitiveScan();
    testRemovalNotificationsAndStoreErrors();
    testInvalidGuestPointers();
    std::filesystem::current_path(previous);
    std::filesystem::remove_all(root);
    std::puts("Trophy system API tests passed");
    return 0;
}
