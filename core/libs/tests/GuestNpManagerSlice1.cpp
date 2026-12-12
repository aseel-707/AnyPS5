#include "ProcessParametersFixture.hpp"
#include "prx/libSceNpManager/include/Api.hpp"
#include "prx/libSceNpManager/include/AdditionalExports.hpp"
#include "prx/libSceUserService/UserService.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr int InvalidArgument = static_cast<int>(0x80550003);
constexpr int OutOfMemory = static_cast<int>(0x80550005);
constexpr int SignedOut = static_cast<int>(0x80550006);
constexpr int CallbackAlreadyRegistered = static_cast<int>(0x80550008);
constexpr int CallbackNotRegistered = static_cast<int>(0x80550009);
constexpr int InvalidSize = static_cast<int>(0x80550011);
constexpr int RequestMax = static_cast<int>(0x80550013);
constexpr int RequestNotFound = static_cast<int>(0x80550014);
constexpr int InvalidId = static_cast<int>(0x80550015);
constexpr int CallbackMax = static_cast<int>(0x8055001D);
constexpr int InitialUserId = USER_SERVICE_INITIAL_USER_ID;

alignas(16) std::array<std::byte, 0x40> process{};

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

void DummyCallback0() {}
void DummyCallback1() {}
void DummyCallback2() {}
void DummyCallback3() {}
void DummyCallback4() {}
void DummyCallback5() {}
void DummyCallback6() {}
void DummyCallback7() {}
void DummyCallback8() {}

void CheckCallbackTable8(int (APS5_VABI *addFn)(void*, void*), int (APS5_VABI *removeFn)(int), const char* name) {
    void* callbacks[9] = {
        reinterpret_cast<void*>(&DummyCallback0),
        reinterpret_cast<void*>(&DummyCallback1),
        reinterpret_cast<void*>(&DummyCallback2),
        reinterpret_cast<void*>(&DummyCallback3),
        reinterpret_cast<void*>(&DummyCallback4),
        reinterpret_cast<void*>(&DummyCallback5),
        reinterpret_cast<void*>(&DummyCallback6),
        reinterpret_cast<void*>(&DummyCallback7),
        reinterpret_cast<void*>(&DummyCallback8),
    };
    int userTag = 42;
    Require(addFn(nullptr, &userTag) == InvalidArgument, name);
    Require(removeFn(0) == InvalidId, name);
    Require(removeFn(-1) == InvalidId, name);
    Require(removeFn(9) == InvalidId, name);
    Require(removeFn(1) == CallbackNotRegistered, name);

    int ids[8]{};
    for (int i = 0; i < 8; ++i) {
        ids[i] = addFn(callbacks[i], &userTag);
        Require(ids[i] == i + 1, name);
    }
    Require(addFn(callbacks[0], &userTag) == CallbackAlreadyRegistered, name);
    Require(addFn(callbacks[8], &userTag) == CallbackMax, name);

    Require(removeFn(ids[3]) == 0, name);
    Require(removeFn(ids[3]) == CallbackNotRegistered, name);
    const int reused = addFn(callbacks[8], &userTag);
    Require(reused == 4, name);

    for (int i = 0; i < 8; ++i) {
        Require(removeFn(i + 1) == 0, name);
    }
    Require(removeFn(1) == CallbackNotRegistered, name);
}

void CheckManagerIntCallbacks() {
    CheckCallbackTable8(&sceNpManagerIntAddSigninStateCallback, &sceNpManagerIntRemoveSigninStateCallback, "SigninStateCallback");
    CheckCallbackTable8(&sceNpManagerIntAddActiveSigninStateCallback, &sceNpManagerIntRemoveActiveSigninStateCallback, "ActiveSigninStateCallback");
    CheckCallbackTable8(&sceNpManagerIntAddOnlineIdChangeCallback, &sceNpManagerIntRemoveOnlineIdChangeCallback, "OnlineIdChangeCallback");
    CheckCallbackTable8(&sceNpManagerIntAddPlusMemberTypeCallback, &sceNpManagerIntRemovePlusMemberTypeCallback, "PlusMemberTypeCallback");
}

void CheckManagerIntRequestConfig() {
    const int reqId = sceNpManagerIntCreateRequest();
    Require(reqId > 0, "sceNpManagerIntCreateRequest must return a positive id");

    Require(sceNpManagerIntSetTimeout(0, 1, 1000000, 10000000, 10000000, 10000000) == InvalidArgument, "SetTimeout rejects reqId 0");
    Require(sceNpManagerIntSetTimeout(-1, 1, 1000000, 10000000, 10000000, 10000000) == InvalidArgument, "SetTimeout rejects negative reqId");
    Require(sceNpManagerIntSetTimeout(reqId, -1, 1000000, 10000000, 10000000, 10000000) == InvalidArgument, "SetTimeout rejects negative retry");
    Require(sceNpManagerIntSetTimeout(reqId, 0, 0, 0, 0, 0) == InvalidArgument, "SetTimeout rejects all zero timeouts");
    Require(sceNpManagerIntSetTimeout(reqId, 0, 999999, 0, 0, 0) == InvalidArgument, "SetTimeout rejects resolveTimeout below 1s");
    Require(sceNpManagerIntSetTimeout(reqId, 0, 0, 9999999, 0, 0) == InvalidArgument, "SetTimeout rejects connTimeout below 10s");
    Require(sceNpManagerIntSetTimeout(reqId, 0, 0, 0, 9999999, 0) == InvalidArgument, "SetTimeout rejects sendTimeout below 10s");
    Require(sceNpManagerIntSetTimeout(reqId, 0, 0, 0, 0, 9999999) == InvalidArgument, "SetTimeout rejects recvTimeout below 10s");
    Require(sceNpManagerIntSetTimeout(reqId + 500, 1, 1000000, 10000000, 10000000, 10000000) == RequestNotFound, "SetTimeout rejects unknown reqId");
    Require(sceNpManagerIntSetTimeout(reqId, 2, 1000000, 10000000, 10000000, 10000000) == 0, "SetTimeout accepts valid live request");

    Require(sceNpManagerIntSetRequestHeader(0, "X-Test", "1") == InvalidArgument, "SetRequestHeader rejects reqId 0");
    Require(sceNpManagerIntSetRequestHeader(reqId, nullptr, "1") == InvalidArgument, "SetRequestHeader rejects null name");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", nullptr) == InvalidArgument, "SetRequestHeader rejects null value");
    Require(sceNpManagerIntSetRequestHeader(reqId, "", "1") == InvalidArgument, "SetRequestHeader rejects empty name");

    errno = 73;
    Require(sceNpManagerIntSetRequestHeader(reqId, reinterpret_cast<const char*>(0x10), "1") == InvalidArgument, "SetRequestHeader rejects unreadable name");
    Require(errno == 73, "SetRequestHeader preserves errno on unreadable name");
    errno = 74;
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", reinterpret_cast<const char*>(0x10)) == InvalidArgument, "SetRequestHeader rejects unreadable value");
    Require(errno == 74, "SetRequestHeader preserves errno on unreadable value");

    std::string oversized(0x2001, 'a');
    Require(sceNpManagerIntSetRequestHeader(reqId, oversized.c_str(), "1") == OutOfMemory, "SetRequestHeader rejects oversized name");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", oversized.c_str()) == OutOfMemory, "SetRequestHeader rejects oversized value");
    Require(sceNpManagerIntSetRequestHeader(reqId + 500, "X-Test", "1") == RequestNotFound, "SetRequestHeader rejects unknown reqId");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", "one") == 0, "SetRequestHeader accepts new header");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", "two") == 0, "SetRequestHeader updates existing header");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Empty", "") == 0, "SetRequestHeader accepts empty value");

    for (int i = 2; i < 64; ++i) {
        const std::string headerName = "X-Cap-" + std::to_string(i);
        Require(sceNpManagerIntSetRequestHeader(reqId, headerName.c_str(), "v") == 0, "SetRequestHeader accepts headers up to cap");
    }
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Cap-Overflow", "v") == OutOfMemory, "SetRequestHeader rejects new header beyond cap");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", "three") == 0, "SetRequestHeader still updates existing header at cap");

    Require(sceNpManagerIntDeleteRequest(reqId) == 0, "DeleteRequest deletes live request");
    Require(sceNpManagerIntSetTimeout(reqId, 1, 1000000, 10000000, 10000000, 10000000) == RequestNotFound, "SetTimeout rejects deleted request");
    Require(sceNpManagerIntSetRequestHeader(reqId, "X-Test", "1") == RequestNotFound, "SetRequestHeader rejects deleted request");
}

void CheckManagerIntOfflineQueries() {
    const int reqId = sceNpManagerIntCreateRequest();
    Require(reqId > 0, "CreateRequest for offline queries");

    Require(sceNpManagerIntCheckNpAvailability(reqId, -1) == InvalidArgument, "CheckNpAvailability rejects invalid user");
    Require(sceNpManagerIntCheckNpAvailability(0, InitialUserId) == InvalidArgument, "CheckNpAvailability rejects reqId 0");
    Require(sceNpManagerIntCheckNpAvailability(reqId + 500, InitialUserId) == RequestNotFound, "CheckNpAvailability rejects unknown reqId");
    Require(sceNpManagerIntCheckNpAvailability(reqId, InitialUserId) == SignedOut, "CheckNpAvailability reports signed out");

    Require(sceNpManagerIntCheckNpAvailabilityByPid(reqId, -1, 100) == InvalidArgument, "CheckNpAvailabilityByPid rejects invalid user");
    Require(sceNpManagerIntCheckNpAvailabilityByPid(reqId, InitialUserId, 0) == InvalidArgument, "CheckNpAvailabilityByPid rejects pid 0");
    Require(sceNpManagerIntCheckNpAvailabilityByPid(0, InitialUserId, 100) == InvalidArgument, "CheckNpAvailabilityByPid rejects reqId 0");
    Require(sceNpManagerIntCheckNpAvailabilityByPid(reqId + 500, InitialUserId, 100) == RequestNotFound, "CheckNpAvailabilityByPid rejects unknown reqId");
    Require(sceNpManagerIntCheckNpAvailabilityByPid(reqId, InitialUserId, 100) == SignedOut, "CheckNpAvailabilityByPid reports signed out");

    auto checkStateFn = [reqId](int (APS5_VABI *fn)(int, int, std::uint32_t*), const char* label) {
        std::uint32_t state = 0x5a5a5a5au;
        Require(fn(reqId, -1, &state) == InvalidArgument && state == 0x5a5a5a5au, label);
        Require(fn(reqId, InitialUserId, nullptr) == InvalidArgument, label);
        Require(fn(0, InitialUserId, &state) == InvalidArgument && state == 0x5a5a5a5au, label);
        Require(fn(reqId + 500, InitialUserId, &state) == RequestNotFound && state == 0x5a5a5a5au, label);
        errno = 75;
        Require(fn(reqId, InitialUserId, reinterpret_cast<std::uint32_t*>(0x10)) == InvalidArgument, label);
        Require(errno == 75, label);
        Require(fn(reqId, InitialUserId, &state) == 0 && state == 1u, label);
    };
    checkStateFn(&sceNpManagerIntCheckNpState, "CheckNpState");
    checkStateFn(&sceNpManagerIntCheckNpStateA, "CheckNpStateA");

    std::array<char, 4> country{'Z', 'Z', 'Z', 'Z'};
    Require(sceNpManagerIntGetAccountCountry(-1, country.data()) == InvalidArgument, "GetAccountCountry rejects invalid user");
    Require(sceNpManagerIntGetAccountCountry(InitialUserId, nullptr) == InvalidArgument, "GetAccountCountry rejects null output");
    Require(sceNpManagerIntGetAccountCountry(InitialUserId, country.data()) == SignedOut, "GetAccountCountry reports signed out");
    Require(country[0] == 'Z', "GetAccountCountry leaves output untouched");

    std::int32_t issuerId = 0x12345678;
    Require(sceNpManagerIntGetIssuerId(-1, &issuerId) == InvalidArgument, "GetIssuerId rejects invalid user");
    Require(sceNpManagerIntGetIssuerId(InitialUserId, nullptr) == InvalidArgument, "GetIssuerId rejects null output");
    Require(sceNpManagerIntGetIssuerId(InitialUserId, &issuerId) == SignedOut && issuerId == 0x12345678, "GetIssuerId reports signed out");

    std::int8_t age = 77;
    std::array<std::uint8_t, 16> info{};
    info.fill(0xA5);
    Require(sceNpManagerIntGetParentalControlInfo(reqId, -1, &age, info.data()) == InvalidArgument, "GetParentalControlInfo rejects invalid user");
    Require(sceNpManagerIntGetParentalControlInfo(reqId, InitialUserId, nullptr, info.data()) == InvalidArgument, "GetParentalControlInfo rejects null age");
    Require(sceNpManagerIntGetParentalControlInfo(reqId, InitialUserId, &age, nullptr) == InvalidArgument, "GetParentalControlInfo rejects null info");
    Require(sceNpManagerIntGetParentalControlInfo(0, InitialUserId, &age, info.data()) == InvalidArgument, "GetParentalControlInfo rejects reqId 0");
    Require(sceNpManagerIntGetParentalControlInfo(reqId + 500, InitialUserId, &age, info.data()) == RequestNotFound, "GetParentalControlInfo rejects unknown reqId");
    Require(sceNpManagerIntGetParentalControlInfo(reqId, InitialUserId, &age, info.data()) == SignedOut && age == 77 && info[0] == 0xA5, "GetParentalControlInfo reports signed out");

    std::uint32_t memberType = 0x5a5a5a5au;
    Require(sceNpManagerIntGetPlusMemberType(reqId, -1, &memberType) == InvalidArgument, "GetPlusMemberType rejects invalid user");
    Require(sceNpManagerIntGetPlusMemberType(reqId, InitialUserId, nullptr) == InvalidArgument, "GetPlusMemberType rejects null output");
    Require(sceNpManagerIntGetPlusMemberType(0, InitialUserId, &memberType) == InvalidArgument, "GetPlusMemberType rejects reqId 0");
    Require(sceNpManagerIntGetPlusMemberType(reqId + 500, InitialUserId, &memberType) == RequestNotFound, "GetPlusMemberType rejects unknown reqId");
    Require(sceNpManagerIntGetPlusMemberType(reqId, InitialUserId, &memberType) == SignedOut && memberType == 0x5a5a5a5au, "GetPlusMemberType reports signed out");

    Require(sceNpManagerIntSetPlusMemberTypeNB(-1, 1) == InvalidArgument, "SetPlusMemberTypeNB rejects invalid user");
    Require(sceNpManagerIntSetPlusMemberTypeNB(InitialUserId, 1) == SignedOut, "SetPlusMemberTypeNB reports signed out");
    Require(sceNpManagerIntSignout(-1) == InvalidArgument, "Signout rejects invalid user");
    Require(sceNpManagerIntSignout(InitialUserId) == SignedOut, "Signout reports signed out");
    Require(sceNpManagerIntTemporarySignout(-1) == InvalidArgument, "TemporarySignout rejects invalid user");
    Require(sceNpManagerIntTemporarySignout(InitialUserId) == SignedOut, "TemporarySignout reports signed out");
    Require(sceNpManagerIntClearOnlineIdChangeFlag(-1) == InvalidArgument, "ClearOnlineIdChangeFlag rejects invalid user");
    Require(sceNpManagerIntClearOnlineIdChangeFlag(InitialUserId) == SignedOut, "ClearOnlineIdChangeFlag reports signed out");
    Require(sceNpManagerIntClearUsedFlag(-1) == InvalidArgument, "ClearUsedFlag rejects invalid user");
    Require(sceNpManagerIntClearUsedFlag(InitialUserId) == SignedOut, "ClearUsedFlag reports signed out");

    Require(sceNpManagerIntDeleteRequest(reqId) == 0, "DeleteRequest cleanup");
}

void CheckNpIntExports() {
    std::int32_t appType = -1;
    Require(sceNpIntGetAppType(nullptr) == InvalidArgument, "GetAppType rejects null");
    errno = 76;
    Require(sceNpIntGetAppType(reinterpret_cast<std::int32_t*>(0x10)) == InvalidArgument, "GetAppType rejects unwritable pointer");
    Require(errno == 76, "GetAppType preserves errno");
    Require(sceNpIntGetAppType(&appType) == 0 && appType == 0, "GetAppType writes 0");

    std::uint32_t status = 99;
    Require(sceNpIntGetGamePresenceStatus(-1, &status) == InvalidArgument, "IntGetGamePresenceStatus rejects invalid user");
    Require(sceNpIntGetGamePresenceStatus(InitialUserId, nullptr) == InvalidArgument, "IntGetGamePresenceStatus rejects null");
    errno = 77;
    Require(sceNpIntGetGamePresenceStatus(InitialUserId, reinterpret_cast<std::uint32_t*>(0x10)) == InvalidArgument, "IntGetGamePresenceStatus rejects unwritable pointer");
    Require(errno == 77, "IntGetGamePresenceStatus preserves errno");
    Require(sceNpIntGetGamePresenceStatus(InitialUserId, &status) == 0 && status == 0, "IntGetGamePresenceStatus writes offline 0");

    NpTitleId titleId{};
    std::memcpy(titleId.data, "PPSA01234_00", 13);
    NpTitleSecret secret{};
    for (std::size_t i = 0; i < sizeof(secret.data); ++i) secret.data[i] = static_cast<std::uint8_t>(i ^ 0x5Au);
    Require(sceNpSetNpTitleId(&titleId, &secret) == 0, "sceNpSetNpTitleId stores valid title id and secret");

    NpTitleId outTitleId{};
    NpTitleSecret outSecret{};
    Require(sceNpIntGetNpTitleId(nullptr) == InvalidArgument, "GetNpTitleId rejects null");
    Require(sceNpIntGetNpTitleIdSecret(nullptr) == InvalidArgument, "GetNpTitleIdSecret rejects null");
    errno = 78;
    Require(sceNpIntGetNpTitleId(reinterpret_cast<NpTitleId*>(0x10)) == InvalidArgument && errno == 78, "GetNpTitleId rejects unwritable pointer and preserves errno");
    errno = 79;
    Require(sceNpIntGetNpTitleIdSecret(reinterpret_cast<NpTitleSecret*>(0x10)) == InvalidArgument && errno == 79, "GetNpTitleIdSecret rejects unwritable pointer and preserves errno");
    Require(sceNpIntGetNpTitleId(&outTitleId) == 0 && std::memcmp(&outTitleId, &titleId, sizeof(titleId)) == 0, "GetNpTitleId returns stored title id");
    Require(sceNpIntGetNpTitleIdSecret(&outSecret) == 0 && std::memcmp(&outSecret, &secret, sizeof(secret)) == 0, "GetNpTitleIdSecret returns stored secret");

    CheckCallbackTable8(&sceNpIntRegisterCheckCallback, &sceNpIntUnregisterCheckCallback, "IntCheckCallback");

    Require(sceNpIntRegisterGamePresenceCallback(nullptr, nullptr) == InvalidArgument, "IntRegisterGamePresenceCallback rejects null");
    for (int i = 0; i < 8; ++i) {
        const int id = sceNpIntRegisterGamePresenceCallback(reinterpret_cast<void*>(&DummyCallback0), nullptr);
        Require(id == i + 1, "IntRegisterGamePresenceCallback allocates 8 handles");
    }
    Require(sceNpIntRegisterGamePresenceCallback(reinterpret_cast<void*>(&DummyCallback1), nullptr) == CallbackMax, "IntRegisterGamePresenceCallback enforces 8-slot cap");
}

void CheckTpipExports() {
    Require(sceNpTpipAbortRequest(0) == InvalidArgument, "TpipAbort rejects 0");
    Require(sceNpTpipAbortRequest(-1) == InvalidArgument, "TpipAbort rejects negative");
    Require(sceNpTpipAbortRequest(0x30000001) == RequestNotFound, "TpipAbort rejects unknown id");
    Require(sceNpTpipDeleteRequest(0) == InvalidArgument, "TpipDelete rejects 0");
    Require(sceNpTpipDeleteRequest(-1) == InvalidArgument, "TpipDelete rejects negative");
    Require(sceNpTpipDeleteRequest(0x30000001) == RequestNotFound, "TpipDelete rejects unknown id");

    std::array<int, 32> requests{};
    for (std::size_t i = 0; i < requests.size(); ++i) {
        requests[i] = sceNpTpipCreateRequest();
        Require(requests[i] > 0, "TpipCreateRequest allocates 32 requests");
    }
    Require(sceNpTpipCreateRequest() == RequestMax, "TpipCreateRequest enforces 32-slot cap");

    const int live = requests[0];
    Require(sceNpTpipAbortRequest(live) == 0, "TpipAbort succeeds on live request");

    std::uint8_t dummyParam[8]{};
    std::uint8_t dummyResult[8]{0x5Au, 0x5Au, 0x5Au, 0x5Au, 0x5Au, 0x5Au, 0x5Au, 0x5Au};
    Require(sceNpTpipCheckPlus(0, dummyParam, dummyResult) == InvalidArgument, "TpipCheckPlus rejects reqId 0");
    Require(sceNpTpipCheckPlus(live, nullptr, dummyResult) == InvalidArgument, "TpipCheckPlus rejects null param");
    Require(sceNpTpipCheckPlus(live, dummyParam, nullptr) == InvalidArgument, "TpipCheckPlus rejects null result");
    Require(sceNpTpipCheckPlus(0x30000099, dummyParam, dummyResult) == RequestNotFound, "TpipCheckPlus rejects unknown reqId");
    Require(sceNpTpipCheckPlus(live, dummyParam, dummyResult) == SignedOut && dummyResult[0] == 0x5Au, "TpipCheckPlus reports signed out");

    struct PremiumParam {
        std::uint64_t size;
        std::int32_t userId;
        std::uint8_t padding[4];
        std::uint64_t features;
        std::uint8_t rest[0x20];
    };
    PremiumParam validParam{};
    validParam.size = sizeof(PremiumParam);
    validParam.userId = InitialUserId;
    validParam.features = 1;
    NpCheckPremiumResult premiumResult{};
    std::memset(&premiumResult, 0x5A, sizeof(premiumResult));

    Require(sceNpTpipCheckPremium(0, reinterpret_cast<const NpCheckPremiumParameter*>(&validParam), &premiumResult) == InvalidArgument, "TpipCheckPremium rejects reqId 0");
    Require(sceNpTpipCheckPremium(live, nullptr, &premiumResult) == InvalidArgument, "TpipCheckPremium rejects null param");
    Require(sceNpTpipCheckPremium(live, reinterpret_cast<const NpCheckPremiumParameter*>(&validParam), nullptr) == InvalidArgument, "TpipCheckPremium rejects null result");
    errno = 80;
    Require(sceNpTpipCheckPremium(live, reinterpret_cast<const NpCheckPremiumParameter*>(0x10), &premiumResult) == InvalidArgument && errno == 80, "TpipCheckPremium rejects unreadable param and preserves errno");

    PremiumParam badSize = validParam;
    badSize.size = 0x10;
    Require(sceNpTpipCheckPremium(live, reinterpret_cast<const NpCheckPremiumParameter*>(&badSize), &premiumResult) == InvalidSize, "TpipCheckPremium rejects wrong size");

    PremiumParam badRest = validParam;
    badRest.rest[0] = 1;
    Require(sceNpTpipCheckPremium(live, reinterpret_cast<const NpCheckPremiumParameter*>(&badRest), &premiumResult) == InvalidArgument, "TpipCheckPremium rejects nonzero reserved bytes");

    Require(sceNpTpipCheckPremium(0x30000099, reinterpret_cast<const NpCheckPremiumParameter*>(&validParam), &premiumResult) == RequestNotFound, "TpipCheckPremium rejects unknown reqId");
    Require(sceNpTpipCheckPremium(live, reinterpret_cast<const NpCheckPremiumParameter*>(&validParam), &premiumResult) == SignedOut, "TpipCheckPremium reports signed out");
    Require(premiumResult.opaque[0] == 0x5Au, "TpipCheckPremium leaves result untouched");

    Require(sceNpTpipDeleteRequest(live) == 0, "TpipDelete frees slot");
    Require(sceNpTpipDeleteRequest(live) == RequestNotFound, "TpipDelete rejects double delete");
    Require(sceNpTpipAbortRequest(live) == RequestNotFound, "TpipAbort rejects deleted request");
    const int reused = sceNpTpipCreateRequest();
    Require(reused == live, "TpipCreateRequest reuses freed slot");

    Require(sceNpTpipDeleteRequest(reused) == 0, "TpipDelete reused");
    for (std::size_t i = 1; i < requests.size(); ++i) {
        Require(sceNpTpipDeleteRequest(requests[i]) == 0, "TpipDelete cleanup");
    }
}

}

int main() {
    const std::uint64_t processSize = process.size();
    const std::uint32_t processMagic = 0x4942524fu;
    const std::uint32_t sdkVersion = 0x04500000u;
    std::memcpy(process.data(), &processSize, sizeof(processSize));
    std::memcpy(process.data() + 8, &processMagic, sizeof(processMagic));
    std::memcpy(process.data() + 0x10, &sdkVersion, sizeof(sdkVersion));
    Require(ProcessParametersFixture::Install(process.data(), process.size()), "process parameters were not installed");
    CheckManagerIntCallbacks();
    CheckManagerIntRequestConfig();
    CheckManagerIntOfflineQueries();
    CheckNpIntExports();
    CheckTpipExports();
    return 0;
}
