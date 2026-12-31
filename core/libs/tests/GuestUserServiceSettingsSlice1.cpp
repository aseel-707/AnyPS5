#include "SceTypes.hpp"
#include "prx/libSceUserService/UserService.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "check failed at line %u\n", location.line());
        std::abort();
    }
}

class GuardedPage {
public:
    std::size_t size;
    unsigned char* data;

    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        data = static_cast<unsigned char*>(VirtualAlloc(nullptr, size * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (data == nullptr) {
            std::abort();
        }
        DWORD previous = 0;
        if (VirtualProtect(data + size, size, PAGE_NOACCESS, &previous) == 0) {
            std::abort();
        }
#else
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0) {
            std::abort();
        }
        size = static_cast<std::size_t>(pageSize);
        data = static_cast<unsigned char*>(mmap(nullptr, size * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        if (data == MAP_FAILED) {
            std::abort();
        }
        if (mprotect(data + size, size, PROT_NONE) != 0) {
            std::abort();
        }
#endif
    }

    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(data, 0, MEM_RELEASE);
#else
        munmap(data, size * 2);
#endif
    }

    unsigned char* Unmapped() const {
        return data + size;
    }
};

struct Int32SettingPair {
    int (APS5_VABI *get)(std::int32_t, std::int32_t*);
    int (APS5_VABI *set)(std::int32_t, std::int32_t);
    std::int32_t defaultValue;
    std::int32_t testValueA;
    std::int32_t testValueB;
};

void TestForegroundUser(const GuardedPage& guard) {
    int userId = -1;
    Require(sceUserServiceGetForegroundUser(&userId) == USER_SERVICE_OK);
    Require(userId == USER_SERVICE_INITIAL_USER_ID);

    Require(sceUserServiceSetForegroundUser(USER_SERVICE_USER_ID_INVALID) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceSetForegroundUser(USER_SERVICE_INITIAL_USER_ID + 1) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceSetForegroundUser(USER_SERVICE_INITIAL_USER_ID + 10) == USER_SERVICE_ERROR_NOT_LOGGED_IN);

    UserServiceSetUserConnected_nid_postfix(1, true);
    Require(sceUserServiceSetForegroundUser(USER_SERVICE_INITIAL_USER_ID + 1) == USER_SERVICE_OK);
    Require(sceUserServiceGetForegroundUser(&userId) == USER_SERVICE_OK);
    Require(userId == USER_SERVICE_INITIAL_USER_ID + 1);

    errno = ENOENT;
    Require(sceUserServiceGetForegroundUser(reinterpret_cast<int*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == ENOENT);

    UserServiceSetUserConnected_nid_postfix(1, false);
    Require(sceUserServiceGetForegroundUser(&userId) == USER_SERVICE_OK);
    Require(userId == USER_SERVICE_INITIAL_USER_ID);
}

void TestUserName(const GuardedPage& guard) {
    const int user0 = USER_SERVICE_INITIAL_USER_ID;
    const int user1 = USER_SERVICE_INITIAL_USER_ID + 1;

    Require(sceUserServiceSetUserName(user0, nullptr) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(sceUserServiceSetUserName(USER_SERVICE_USER_ID_INVALID, "Alice") == USER_SERVICE_ERROR_UNKNOWN_USER);
    Require(sceUserServiceSetUserName(USER_SERVICE_INITIAL_USER_ID + 4, "Alice") == USER_SERVICE_ERROR_UNKNOWN_USER);

    errno = EAGAIN;
    Require(sceUserServiceSetUserName(user0, "") == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == EAGAIN);

    Require(sceUserServiceSetUserName(user0, "12345678901234567") == USER_SERVICE_ERROR_INVALID_ARGUMENT);

    errno = EINVAL;
    Require(sceUserServiceSetUserName(user0, reinterpret_cast<const char*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == EINVAL);

    char* boundaryName = reinterpret_cast<char*>(guard.Unmapped() - 6);
    std::memcpy(boundaryName, "Alice", 6);
    errno = ENOENT;
    Require(sceUserServiceSetUserName(user0, boundaryName) == USER_SERVICE_OK);
    Require(errno == ENOENT);

    char outName[32]{};
    Require(sceUserServiceGetUserName(user0, outName, sizeof(outName)) == USER_SERVICE_OK);
    Require(std::strcmp(outName, "Alice") == 0);

    Require(sceUserServiceGetUserName(user1, outName, sizeof(outName)) == USER_SERVICE_OK);
    Require(std::strcmp(outName, "Player2") == 0);

    Require(sceUserServiceSetUserName(user1, "SixteenByteName!") == USER_SERVICE_OK);
    Require(sceUserServiceGetUserName(user1, outName, sizeof(outName)) == USER_SERVICE_OK);
    Require(std::strcmp(outName, "SixteenByteName!") == 0);

    Require(sceUserServiceSetUserName(user0, "Player") == USER_SERVICE_OK);
    Require(sceUserServiceSetUserName(user1, "Player2") == USER_SERVICE_OK);
}

void TestGamePresets(const GuardedPage& guard) {
    const int user0 = USER_SERVICE_INITIAL_USER_ID;
    const int user1 = USER_SERVICE_INITIAL_USER_ID + 1;

    Require(sceUserServiceSetGamePresets(user0, nullptr) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(sceUserServiceSetGamePresets(user1, nullptr) == USER_SERVICE_ERROR_INVALID_ARGUMENT);

    UserServiceGamePresets presets{};
    presets.this_size = sizeof(UserServiceGamePresets);
    presets.difficulty = 3;
    presets.priority = 2;
    presets.invert_vertical_view_for_1st_person_view = 1;
    presets.invert_horizontal_view_for_1st_person_view = 0;
    presets.invert_vertical_view_for_3rd_person_view = 1;
    presets.invert_horizontal_view_for_3rd_person_view = 1;
    presets.display_sub_titles = 2;
    presets.audio_language = 5;

    Require(sceUserServiceSetGamePresets(user1, &presets) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceSetGamePresets(USER_SERVICE_USER_ID_INVALID, &presets) == USER_SERVICE_ERROR_NOT_LOGGED_IN);

    errno = ENOENT;
    Require(sceUserServiceSetGamePresets(user0, reinterpret_cast<const UserServiceGamePresets*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == ENOENT);

    UserServiceGamePresets badSize = presets;
    badSize.this_size = 4;
    Require(sceUserServiceSetGamePresets(user0, &badSize) == USER_SERVICE_ERROR_INVALID_ARGUMENT);

    Require(sceUserServiceSetGamePresets(user0, &presets) == USER_SERVICE_OK);

    UserServiceGamePresets readBack{};
    readBack.this_size = sizeof(UserServiceGamePresets);
    Require(sceUserServiceGetGamePresets(user0, &readBack) == USER_SERVICE_OK);
    Require(readBack.this_size == sizeof(UserServiceGamePresets));
    Require(readBack.difficulty == 3);
    Require(readBack.priority == 2);
    Require(readBack.invert_vertical_view_for_1st_person_view == 1);
    Require(readBack.invert_horizontal_view_for_1st_person_view == 0);
    Require(readBack.invert_vertical_view_for_3rd_person_view == 1);
    Require(readBack.invert_horizontal_view_for_3rd_person_view == 1);
    Require(readBack.display_sub_titles == 2);
    Require(readBack.audio_language == 5);

    UserServiceGamePresets zeroSize{};
    zeroSize.this_size = 0;
    zeroSize.difficulty = 1;
    Require(sceUserServiceSetGamePresets(user0, &zeroSize) == USER_SERVICE_OK);
    Require(sceUserServiceGetGamePresets(user0, &readBack) == USER_SERVICE_OK);
    Require(readBack.difficulty == 1);
}

void TestKeyboardAndInputTypes(const GuardedPage& guard) {
    const int user0 = USER_SERVICE_INITIAL_USER_ID;
    const int user1 = USER_SERVICE_INITIAL_USER_ID + 1;

    Require(sceUserServiceSetKeyboardType(USER_SERVICE_USER_ID_INVALID, 26) == USER_SERVICE_ERROR_UNKNOWN_USER);
    Require(sceUserServiceSetJapaneseInputType(USER_SERVICE_USER_ID_INVALID, 1) == USER_SERVICE_ERROR_UNKNOWN_USER);
    Require(sceUserServiceSetTraditionalChineseInputType(USER_SERVICE_USER_ID_INVALID, 2) == USER_SERVICE_ERROR_UNKNOWN_USER);

    std::int32_t value = -1;
    Require(sceUserServiceGetKeyboardType(user0, &value) == USER_SERVICE_OK);
    const std::int32_t defaultKeyboard = value;

    Require(sceUserServiceSetKeyboardType(user0, 37) == USER_SERVICE_OK);
    Require(sceUserServiceGetKeyboardType(user0, &value) == USER_SERVICE_OK);
    Require(value == 37);

    Require(sceUserServiceGetKeyboardType(user1, &value) == USER_SERVICE_OK);
    Require(value == defaultKeyboard);

    Require(sceUserServiceGetJapaneseInputType(user0, &value) == USER_SERVICE_OK);
    Require(value == 0);
    Require(sceUserServiceSetJapaneseInputType(user0, 1) == USER_SERVICE_OK);
    Require(sceUserServiceGetJapaneseInputType(user0, &value) == USER_SERVICE_OK);
    Require(value == 1);
    Require(sceUserServiceGetJapaneseInputType(user1, &value) == USER_SERVICE_OK);
    Require(value == 0);

    Require(sceUserServiceGetTraditionalChineseInputType(user0, &value) == USER_SERVICE_OK);
    Require(value == 0);
    Require(sceUserServiceSetTraditionalChineseInputType(user0, 2) == USER_SERVICE_OK);
    Require(sceUserServiceGetTraditionalChineseInputType(user0, &value) == USER_SERVICE_OK);
    Require(value == 2);
    Require(sceUserServiceGetTraditionalChineseInputType(user1, &value) == USER_SERVICE_OK);
    Require(value == 0);

    errno = EAGAIN;
    Require(sceUserServiceGetKeyboardType(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == EAGAIN);
    Require(sceUserServiceGetJapaneseInputType(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == EAGAIN);
    Require(sceUserServiceGetTraditionalChineseInputType(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == EAGAIN);
}

void TestPlatformPrivacy(const GuardedPage& guard) {
    const int user0 = USER_SERVICE_INITIAL_USER_ID;
    const int user1 = USER_SERVICE_INITIAL_USER_ID + 1;

    std::int32_t value = -1;
    Require(sceUserServiceGetPlatformPrivacyWs1(user0, &value) == USER_SERVICE_OK);
    Require(value == 0);
    value = -1;
    Require(sceUserServiceGetPlatformPrivacyWs1Internal(user0, &value) == USER_SERVICE_OK);
    Require(value == 0);

    Require(sceUserServiceSetPlatformPrivacyWs1(user1, 1) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceSetPlatformPrivacyWs1(USER_SERVICE_USER_ID_INVALID, 1) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceGetPlatformPrivacyWs1Internal(user1, &value) == USER_SERVICE_ERROR_NOT_LOGGED_IN);
    Require(sceUserServiceGetPlatformPrivacyWs1Internal(user0, nullptr) == USER_SERVICE_ERROR_INVALID_ARGUMENT);

    errno = ENOENT;
    Require(sceUserServiceGetPlatformPrivacyWs1Internal(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
    Require(errno == ENOENT);

    Require(sceUserServiceSetPlatformPrivacyWs1(user0, 1) == USER_SERVICE_OK);
    Require(sceUserServiceGetPlatformPrivacyWs1(user0, &value) == USER_SERVICE_OK);
    Require(value == 1);
    value = -1;
    Require(sceUserServiceGetPlatformPrivacyWs1Internal(user0, &value) == USER_SERVICE_OK);
    Require(value == 1);
}

void TestInt32Settings(const GuardedPage& guard) {
    const std::array<Int32SettingPair, 13> pairs{{
        {sceUserServiceGetVibrationEnabled, sceUserServiceSetVibrationEnabled, 1, 0, 1},
        {sceUserServiceGetVibrationStrength, sceUserServiceSetVibrationStrength, 1, 3, 2},
        {sceUserServiceGetTriggerEffectEnabled, sceUserServiceSetTriggerEffectEnabled, 1, 0, 1},
        {sceUserServiceGetTriggerEffectStrength, sceUserServiceSetTriggerEffectStrength, 1, 2, 3},
        {sceUserServiceGetLightBarBaseBrightness, sceUserServiceSetLightBarBaseBrightness, 2, 0, 1},
        {sceUserServiceGetKeyRepeatStartingTime, sceUserServiceSetKeyRepeatStartingTime, 1, 0, 2},
        {sceUserServiceGetKeyRepeatSpeed, sceUserServiceSetKeyRepeatSpeed, 1, 2, 0},
        {sceUserServiceGetMouseHandType, sceUserServiceSetMouseHandType, 0, 1, 0},
        {sceUserServiceGetMousePointerSpeed, sceUserServiceSetMousePointerSpeed, 1, 2, 0},
        {sceUserServiceGetPadSpeakerVolume, sceUserServiceSetPadSpeakerVolume, 100, 42, 80},
        {sceUserServiceGetVolumeForController, sceUserServiceSetVolumeForController, 100, 55, 75},
        {sceUserServiceGetVolumeForSidetone, sceUserServiceSetVolumeForSidetone, 0, 25, 60},
        {sceUserServiceGetMonoOutput, sceUserServiceSetMonoOutput, 0, 1, 0},
    }};

    const int user0 = USER_SERVICE_INITIAL_USER_ID;
    const int user2 = USER_SERVICE_INITIAL_USER_ID + 2;

    for (const auto& pair : pairs) {
        std::int32_t value = -999;
        Require(pair.get(user0, nullptr) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
        Require(pair.get(USER_SERVICE_USER_ID_INVALID, &value) == USER_SERVICE_ERROR_UNKNOWN_USER);
        Require(value == -999);
        Require(pair.get(USER_SERVICE_INITIAL_USER_ID + USER_SERVICE_MAX_USERS, &value) == USER_SERVICE_ERROR_UNKNOWN_USER);
        Require(pair.set(USER_SERVICE_USER_ID_INVALID, pair.testValueA) == USER_SERVICE_ERROR_UNKNOWN_USER);
        Require(pair.set(USER_SERVICE_INITIAL_USER_ID + USER_SERVICE_MAX_USERS, pair.testValueA) == USER_SERVICE_ERROR_UNKNOWN_USER);

        errno = ENOENT;
        Require(pair.get(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped())) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
        Require(errno == ENOENT);
        Require(pair.get(user0, reinterpret_cast<std::int32_t*>(guard.Unmapped() - 2)) == USER_SERVICE_ERROR_INVALID_ARGUMENT);
        Require(errno == ENOENT);

        Require(pair.get(user0, &value) == USER_SERVICE_OK);
        Require(value == pair.defaultValue);
        Require(pair.get(user2, &value) == USER_SERVICE_OK);
        Require(value == pair.defaultValue);

        Require(pair.set(user0, pair.testValueA) == USER_SERVICE_OK);
        Require(pair.get(user0, &value) == USER_SERVICE_OK);
        Require(value == pair.testValueA);
        Require(pair.get(user2, &value) == USER_SERVICE_OK);
        Require(value == pair.defaultValue);

        Require(pair.set(user2, pair.testValueB) == USER_SERVICE_OK);
        Require(pair.get(user2, &value) == USER_SERVICE_OK);
        Require(value == pair.testValueB);
        Require(pair.get(user0, &value) == USER_SERVICE_OK);
        Require(value == pair.testValueA);
    }
}

} // namespace

int main() {
    Require(sceUserServiceInitialize(nullptr) == USER_SERVICE_OK);
    GuardedPage guard;
    TestForegroundUser(guard);
    TestUserName(guard);
    TestGamePresets(guard);
    TestKeyboardAndInputTypes(guard);
    TestPlatformPrivacy(guard);
    TestInt32Settings(guard);
    return 0;
}
