#include "prx/libSceNpTrophy/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr int InvalidArgument = static_cast<int>(0x80551604u);
constexpr int Abort = static_cast<int>(0x80551607u);
constexpr int InvalidHandle = static_cast<int>(0x80551608u);
constexpr int InvalidContext = static_cast<int>(0x80551609u);
constexpr int InvalidTrophyId = static_cast<int>(0x8055160au);
constexpr int InvalidGroupId = static_cast<int>(0x8055160bu);
constexpr int NotRegistered = static_cast<int>(0x8055160fu);

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "NpTrophy slice 1: %s\n", message);
        std::abort();
    }
}

void PutBigEndian(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint64_t value, int width) {
    for (int i = 0; i < width; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * (width - 1 - i)));
}

void WritePackage(const std::filesystem::path& path, const std::vector<std::pair<std::string, std::string>>& files) {
    const std::size_t header = 0x60;
    const std::size_t entry = 0x40;
    std::vector<std::uint8_t> bytes(header + entry * files.size());
    PutBigEndian(bytes, 0, 0xdca24d00u, 4);
    PutBigEndian(bytes, 0x10, files.size(), 4);
    PutBigEndian(bytes, 0x14, entry, 4);
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto at = header + entry * i;
        std::memcpy(bytes.data() + at, files[i].first.data(), files[i].first.size());
        PutBigEndian(bytes, at + 32, bytes.size(), 8);
        PutBigEndian(bytes, at + 40, files[i].second.size(), 8);
        bytes.insert(bytes.end(), files[i].second.begin(), files[i].second.end());
    }
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void TestCaptureScreenshot(int handle, int registeredContext, int unregisteredContext) {
    const ScreenshotTarget validOne[1] = {{registeredContext, 0}};
    Require(sceNpTrophyCaptureScreenshot(handle, validOne, 1) == 0, "capture single screenshot target");

    const ScreenshotTarget validFour[4] = {
        {registeredContext, 0},
        {registeredContext, 1},
        {registeredContext, 2},
        {registeredContext, 3},
    };
    Require(sceNpTrophyCaptureScreenshot(handle, validFour, 4) == 0, "capture four screenshot targets");

    Require(sceNpTrophyCaptureScreenshot(handle, nullptr, 1) == InvalidArgument, "null targets rejected");
    Require(sceNpTrophyCaptureScreenshot(handle, validOne, 0) == InvalidArgument, "zero targets rejected");
    Require(sceNpTrophyCaptureScreenshot(handle, validFour, 5) == InvalidArgument, "more than four targets rejected");

    errno = 71;
    Require(sceNpTrophyCaptureScreenshot(handle, reinterpret_cast<const ScreenshotTarget*>(0x10), 1) == InvalidArgument, "unmapped targets rejected");
    Require(errno == 71, "errno preserved on unmapped targets");

    Require(sceNpTrophyCaptureScreenshot(-1, validOne, 1) == InvalidHandle, "invalid handle rejected");
    Require(sceNpTrophyCaptureScreenshot(handle + 999, validOne, 1) == InvalidHandle, "unknown handle rejected");

    const ScreenshotTarget badContext[2] = {{registeredContext, 0}, {-1, 0}};
    Require(sceNpTrophyCaptureScreenshot(handle, badContext, 2) == InvalidContext, "invalid context in second target rejected");

    const ScreenshotTarget unknownContext[1] = {{registeredContext + 999, 0}};
    Require(sceNpTrophyCaptureScreenshot(handle, unknownContext, 1) == InvalidContext, "unknown context rejected");

    const ScreenshotTarget notRegisteredTarget[1] = {{unregisteredContext, 0}};
    Require(sceNpTrophyCaptureScreenshot(handle, notRegisteredTarget, 1) == NotRegistered, "unregistered context rejected");

    const ScreenshotTarget negativeTrophy[1] = {{registeredContext, -1}};
    Require(sceNpTrophyCaptureScreenshot(handle, negativeTrophy, 1) == InvalidTrophyId, "negative trophy id rejected");

    const ScreenshotTarget outOfRangeTrophy[1] = {{registeredContext, 4}};
    Require(sceNpTrophyCaptureScreenshot(handle, outOfRangeTrophy, 1) == InvalidTrophyId, "out-of-range trophy id rejected");

    int abortedHandle = 0;
    Require(sceNpTrophyCreateHandle(&abortedHandle) == 0, "create handle to abort");
    Require(sceNpTrophyAbortHandle(abortedHandle) == 0, "abort handle");
    Require(sceNpTrophyCaptureScreenshot(abortedHandle, validOne, 1) == Abort, "aborted handle rejected");
    Require(sceNpTrophyDestroyHandle(abortedHandle) == 0, "destroy aborted handle");
    Require(sceNpTrophyCaptureScreenshot(abortedHandle, validOne, 1) == InvalidHandle, "destroyed handle rejected");
}

void TestTrophyConfSfm(int handle, int context) {
    GameDetails gameDetails{};
    gameDetails.size = sizeof(gameDetails);
    GameData gameData{};
    gameData.size = sizeof(gameData);
    Require(sceNpTrophyGetGameInfo(context, handle, &gameDetails, &gameData) == 0, "get game info with TROPCONF.SFM");
    Require(gameDetails.numGroups == 1, "one DLC group reported");
    Require(gameDetails.numTrophies == 4, "four trophies reported");
    Require(gameDetails.numPlatinum == 1 && gameDetails.numGold == 1 && gameDetails.numSilver == 1 && gameDetails.numBronze == 1, "per-grade game counts");
    Require(std::strcmp(gameDetails.title, "Test & Demo") == 0, "decoded game title");
    Require(std::strcmp(gameDetails.description, "Desc <1> \"ok\"") == 0, "decoded game description");
    Require(gameData.unlockedTrophies == 0 && gameData.progressPercentage == 0, "initial game progress");

    GroupDetails baseDetails{};
    baseDetails.size = sizeof(baseDetails);
    GroupData baseData{};
    baseData.size = sizeof(baseData);
    Require(sceNpTrophyGetGroupInfo(context, handle, -1, &baseDetails, &baseData) == 0, "get base group info");
    Require(baseDetails.groupId == -1 && baseDetails.numTrophies == 3, "base group trophy count");
    Require(baseDetails.numPlatinum == 1 && baseDetails.numGold == 1 && baseDetails.numSilver == 0 && baseDetails.numBronze == 1, "base group grade counts");
    Require(std::strcmp(baseDetails.title, "Base Game") == 0 && std::strcmp(baseDetails.description, "Main Story") == 0, "base group metadata");
    Require(baseData.unlockedTrophies == 0 && baseData.progressPercentage == 0, "base group initial data");

    GroupDetails dlcDetails{};
    dlcDetails.size = sizeof(dlcDetails);
    GroupData dlcData{};
    dlcData.size = sizeof(dlcData);
    Require(sceNpTrophyGetGroupInfo(context, handle, 0, &dlcDetails, &dlcData) == 0, "get DLC group 0 info");
    Require(dlcDetails.groupId == 0 && dlcDetails.numTrophies == 1 && dlcDetails.numSilver == 1, "DLC group 0 counts");
    Require(std::strcmp(dlcDetails.title, "DLC Pack 1") == 0 && std::strcmp(dlcDetails.description, "Extra Quests") == 0, "DLC group 0 metadata");
    Require(dlcData.groupId == 0 && dlcData.unlockedTrophies == 0 && dlcData.progressPercentage == 0, "DLC group 0 initial data");
    Require(sceNpTrophyGetGroupInfo(context, handle, 1, &dlcDetails, &dlcData) == InvalidGroupId, "out-of-range DLC group rejected");

    TrophyDetails trophyDetails{};
    trophyDetails.size = sizeof(trophyDetails);
    TrophyData trophyData{};
    trophyData.size = sizeof(trophyData);
    Require(sceNpTrophyGetTrophyInfo(context, handle, 0, &trophyDetails, &trophyData) == 0, "get platinum trophy info");
    Require(trophyDetails.trophyGrade == 1 && trophyDetails.groupId == -1 && !trophyDetails.hidden, "platinum trophy fields");
    Require(std::strcmp(trophyDetails.name, "Master") == 0 && !trophyData.unlocked, "platinum trophy name and lock state");

    trophyDetails = {};
    trophyDetails.size = sizeof(trophyDetails);
    trophyData = {};
    trophyData.size = sizeof(trophyData);
    Require(sceNpTrophyGetTrophyInfo(context, handle, 1, &trophyDetails, &trophyData) == 0, "get hidden bronze trophy info");
    Require(trophyDetails.trophyGrade == 4 && trophyDetails.groupId == -1 && trophyDetails.hidden, "hidden bronze trophy fields");
    Require(std::strcmp(trophyDetails.name, "First Step") == 0, "bronze trophy name");

    trophyDetails = {};
    trophyDetails.size = sizeof(trophyDetails);
    trophyData = {};
    trophyData.size = sizeof(trophyData);
    Require(sceNpTrophyGetTrophyInfo(context, handle, 3, &trophyDetails, &trophyData) == 0, "get DLC silver trophy info");
    Require(trophyDetails.trophyGrade == 3 && trophyDetails.groupId == 0 && !trophyDetails.hidden, "DLC silver trophy fields");
    Require(std::strcmp(trophyDetails.name, "DLC Hero") == 0, "DLC trophy name");

    int platinum = 0;
    Require(sceNpTrophyUnlockTrophy(context, handle, 1, &platinum) == 0 && platinum == -1, "unlock bronze does not yet award platinum");
    Require(sceNpTrophyGetGroupInfo(context, handle, -1, nullptr, &baseData) == 0, "base group progress after bronze");
    Require(baseData.unlockedTrophies == 1 && baseData.unlockedBronze == 1 && baseData.progressPercentage == 14, "grade-weighted base group progress");

    Require(sceNpTrophyUnlockTrophy(context, handle, 2, &platinum) == 0 && platinum == 0, "unlock final base trophy awards platinum 0");
    Require(sceNpTrophyGetGroupInfo(context, handle, -1, nullptr, &baseData) == 0, "base group progress after platinum");
    Require(baseData.unlockedTrophies == 3 && baseData.unlockedPlatinum == 1 && baseData.unlockedGold == 1 && baseData.unlockedBronze == 1 && baseData.progressPercentage == 100, "base group 100 percent");

    Require(sceNpTrophyGetGameInfo(context, handle, nullptr, &gameData) == 0, "game progress before DLC unlock");
    Require(gameData.unlockedTrophies == 3 && gameData.unlockedPlatinum == 1 && gameData.progressPercentage == 77, "overall grade-weighted progress before DLC");

    Require(sceNpTrophyUnlockTrophy(context, handle, 3, &platinum) == 0 && platinum == -1, "unlock DLC silver trophy");
    Require(sceNpTrophyGetGroupInfo(context, handle, 0, nullptr, &dlcData) == 0 && dlcData.unlockedSilver == 1 && dlcData.progressPercentage == 100, "DLC group 100 percent");
    Require(sceNpTrophyGetGameInfo(context, handle, nullptr, &gameData) == 0 && gameData.unlockedTrophies == 4 && gameData.progressPercentage == 100, "overall 100 percent");
}

void TestEncryptedEsfmMultiGroupStillThrows(int handle) {
    WritePackage("app0/sce_sys/trophy/trophy05.trp", {
        {"TROPCONF.ESFM", "encrypted"},
        {"ICON0.PNG", "icon"},
        {"GR000.PNG", "grp0"},
        {"TROP000.PNG", "t0"},
    });
    int context = 0;
    Require(sceNpTrophyCreateContext(&context, 1, 5, 0) == 0, "create encrypted multi-group context");
    Require(sceNpTrophyRegisterContext(context, handle, 0) == 0, "register encrypted multi-group context");
    GroupDetails groupDetails{};
    groupDetails.size = sizeof(groupDetails);
    bool groupThrew = false;
    try {
        sceNpTrophyGetGroupInfo(context, handle, 0, &groupDetails, nullptr);
    } catch (const std::runtime_error&) {
        groupThrew = true;
    }
    Require(groupThrew, "encrypted multi-group GetGroupInfo still throws NotImplemented");

    TrophyDetails trophyDetails{};
    trophyDetails.size = sizeof(trophyDetails);
    bool trophyThrew = false;
    try {
        sceNpTrophyGetTrophyInfo(context, handle, 0, &trophyDetails, nullptr);
    } catch (const std::runtime_error&) {
        trophyThrew = true;
    }
    Require(trophyThrew, "encrypted multi-group GetTrophyInfo still throws NotImplemented");
    Require(sceNpTrophyDestroyContext(context) == 0, "destroy encrypted multi-group context");
}

}

int main() {
    const auto previous = std::filesystem::current_path();
    const auto root = std::filesystem::temp_directory_path() / ("anyps5-np-trophy-slice1-" + std::to_string(std::random_device{}()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    std::filesystem::current_path(root);

    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<trophyconf version=\"1.1\">"
        "<title-name>Test &amp; Demo</title-name>"
        "<title-detail>Desc &lt;1&gt; &quot;ok&quot;</title-detail>"
        "<group id=\"000\"><name>Base Game</name><detail>Main Story</detail></group>"
        "<group id=\"001\"><name>DLC Pack 1</name><detail>Extra Quests</detail></group>"
        "<trophy id=\"000\" hidden=\"no\" ttype=\"P\" pid=\"-1\"><name>Master</name><detail>Earn all base trophies</detail></trophy>"
        "<trophy id=\"001\" hidden=\"yes\" ttype=\"B\" pid=\"0\"><name>First Step</name><detail>Start game</detail></trophy>"
        "<trophy id=\"002\" hidden=\"no\" ttype=\"G\" pid=\"0\"><name>Boss</name><detail>Beat boss</detail></trophy>"
        "<trophy id=\"003\" hidden=\"no\" ttype=\"S\" gid=\"001\" pid=\"-1\"><name>DLC Hero</name><detail>Clear DLC</detail></trophy>"
        "</trophyconf>";

    WritePackage("app0/sce_sys/trophy/trophy00.trp", {
        {"TROPCONF.SFM", xml},
        {"ICON0.PNG", "icon"},
        {"GR000.PNG", "gr0"},
        {"TROP000.PNG", "t0"},
        {"TROP001.PNG", "t1"},
        {"TROP002.PNG", "t2"},
        {"TROP003.PNG", "t3"},
    });

    int handle = 0;
    int context = 0;
    int unregisteredContext = 0;
    Require(sceNpTrophyCreateHandle(&handle) == 0, "create handle");
    Require(sceNpTrophyCreateContext(&context, 1, 0, 0) == 0, "create registered context");
    Require(sceNpTrophyCreateContext(&unregisteredContext, 1, 1, 0) == 0, "create unregistered context");
    Require(sceNpTrophyRegisterContext(context, handle, 0) == 0, "register context");

    TestCaptureScreenshot(handle, context, unregisteredContext);
    TestTrophyConfSfm(handle, context);

    Require(sceNpTrophyDestroyContext(context) == 0, "destroy context before reload");
    Require(sceNpTrophyCreateContext(&context, 1, 0, 0) == 0, "recreate context to verify persistence");
    Require(sceNpTrophyRegisterContext(context, handle, 0) == 0, "reregister context");
    TrophyFlagArray flags{};
    std::uint32_t count = 0;
    Require(sceNpTrophyGetTrophyUnlockState(context, handle, &flags, &count) == 0 && count == 4 && flags.bits[0] == 0x0fu, "platinum and all unlocks persisted");

    TestEncryptedEsfmMultiGroupStillThrows(handle);

    Require(sceNpTrophyDestroyContext(unregisteredContext) == 0, "destroy unregistered context");
    Require(sceNpTrophyDestroyContext(context) == 0, "destroy context");
    Require(sceNpTrophyDestroyHandle(handle) == 0, "destroy handle");

    std::filesystem::current_path(previous);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::puts("NpTrophy slice 1 tests passed");
    return 0;
}
