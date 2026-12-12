#include "prx/libSceNpMatching2/include/Api.hpp"
#include "SceTypes.hpp"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>

namespace {

constexpr int NotInitialized = static_cast<int>(0x80550C03u);
constexpr int ContextNotFound = static_cast<int>(0x80550C06u);
constexpr int ContextNotStarted = static_cast<int>(0x80550C08u);
constexpr int InvalidArgument = static_cast<int>(0x80550C0Au);
constexpr int InvalidContextId = static_cast<int>(0x80550C0Bu);
constexpr int InvalidWorldId = static_cast<int>(0x80550C0Du);
constexpr int InvalidLobbyId = static_cast<int>(0x80550C0Eu);
constexpr int InvalidRoomId = static_cast<int>(0x80550C0Fu);
constexpr int SessionNotFound = static_cast<int>(0x80550C3Au);
constexpr int SignalingNotInitialized = static_cast<int>(0x80550E01u);
constexpr int SignalingContextNotFound = static_cast<int>(0x80550E05u);
constexpr int SignalingReqNotFound = static_cast<int>(0x80550E07u);
constexpr int SignalingResultNotFound = static_cast<int>(0x80550E13u);
constexpr int SignalingInvalidArgument = static_cast<int>(0x80550E15u);
constexpr int SignalingPeerNotFound = static_cast<int>(0x80550E19u);

constexpr std::uint64_t DefaultPoolSize = 0x80000;
constexpr std::uint64_t DefaultSslPoolSize = 0x40000;

int failures = 0;

void Require(bool condition, const char* name, const char* detail) {
    if (condition) return;
    std::fprintf(stderr, "%s: %s\n", name, detail);
    ++failures;
}

using RequestFn = int (APS5_VABI*)(std::uint16_t, const void*, const void*, std::uint32_t*);

bool RequestThrowsNotImplemented(RequestFn fn, std::uint16_t ctxId, const void* request, std::uint32_t* requestId) {
    try {
        fn(ctxId, request, nullptr, requestId);
    } catch (const std::runtime_error& error) {
        return std::string(error.what()).find("not implemented") != std::string::npos;
    }
    return false;
}

void TestMemoryInfo() {
    NpMatching2MemoryInfo mem{};
    NpMatching2MemoryInfo sslMem{};
    auto* const unmappedMem = reinterpret_cast<NpMatching2MemoryInfo*>(std::uintptr_t{0x10});

    Require(sceNpMatching2GetMemoryInfo(&mem) == NotInitialized, "sceNpMatching2GetMemoryInfo", "pre-init did not return NOT_INITIALIZED");
    Require(sceNpMatching2GetSslMemoryInfo(&sslMem) == NotInitialized, "sceNpMatching2GetSslMemoryInfo", "pre-init did not return NOT_INITIALIZED");

    NpMatching2InitializeParameter init28{};
    init28.size = 0x28;
    init28.poolSize = 0;
    Require(sceNpMatching2Initialize(&init28) == 0, "sceNpMatching2Initialize", "0x28 init failed");

    Require(sceNpMatching2GetMemoryInfo(nullptr) == InvalidArgument, "sceNpMatching2GetMemoryInfo", "null pointer accepted");
    Require(sceNpMatching2GetSslMemoryInfo(nullptr) == InvalidArgument, "sceNpMatching2GetSslMemoryInfo", "null pointer accepted");
    errno = 71;
    Require(sceNpMatching2GetMemoryInfo(unmappedMem) == InvalidArgument && errno == 71, "sceNpMatching2GetMemoryInfo", "unwritable pointer accepted or errno clobbered");
    errno = 71;
    Require(sceNpMatching2GetSslMemoryInfo(unmappedMem) == InvalidArgument && errno == 71, "sceNpMatching2GetSslMemoryInfo", "unwritable pointer accepted or errno clobbered");

    Require(sceNpMatching2GetMemoryInfo(&mem) == 0, "sceNpMatching2GetMemoryInfo", "default pool query failed");
    Require(mem.totalMemSize == DefaultPoolSize && mem.curMemUsage == 0 && mem.maxMemUsage == 0, "sceNpMatching2GetMemoryInfo", "unexpected default pool sizes");
    Require(sceNpMatching2GetSslMemoryInfo(&sslMem) == 0, "sceNpMatching2GetSslMemoryInfo", "default ssl pool query failed");
    Require(sslMem.totalMemSize == DefaultSslPoolSize && sslMem.curMemUsage == 0 && sslMem.maxMemUsage == 0, "sceNpMatching2GetSslMemoryInfo", "unexpected default ssl pool sizes");

    NpMatching2CreateContextParameter create{};
    create.size = 0x28;
    std::uint16_t ctx1 = 0;
    std::uint16_t ctx2 = 0;
    Require(sceNpMatching2CreateContext(&create, &ctx1) == 0, "sceNpMatching2CreateContext", "ctx1 create failed");
    Require(sceNpMatching2CreateContext(&create, &ctx2) == 0, "sceNpMatching2CreateContext", "ctx2 create failed");
    Require(sceNpMatching2GetMemoryInfo(&mem) == 0, "sceNpMatching2GetMemoryInfo", "query with two contexts failed");
    const std::uint64_t twoCtxUsage = mem.curMemUsage;
    Require(twoCtxUsage > 0 && mem.maxMemUsage == twoCtxUsage, "sceNpMatching2GetMemoryInfo", "memory usage did not grow with contexts");

    Require(sceNpMatching2DestroyContext(ctx1) == 0, "sceNpMatching2DestroyContext", "ctx1 destroy failed");
    Require(sceNpMatching2GetMemoryInfo(&mem) == 0, "sceNpMatching2GetMemoryInfo", "query after destroy failed");
    Require(mem.curMemUsage < twoCtxUsage && mem.maxMemUsage == twoCtxUsage, "sceNpMatching2GetMemoryInfo", "peak memory usage was not preserved");

    Require(sceNpMatching2Terminate() == 0, "sceNpMatching2Terminate", "terminate after 0x28 init failed");
    Require(sceNpMatching2GetMemoryInfo(&mem) == NotInitialized, "sceNpMatching2GetMemoryInfo", "post-terminate did not return NOT_INITIALIZED");
    Require(sceNpMatching2GetSslMemoryInfo(&sslMem) == NotInitialized, "sceNpMatching2GetSslMemoryInfo", "post-terminate did not return NOT_INITIALIZED");

    NpMatching2InitializeParameter init30{};
    init30.size = 0x30;
    init30.poolSize = 0x100000;
    init30.sslPoolSize = 0x60000;
    Require(sceNpMatching2Initialize(&init30) == 0, "sceNpMatching2Initialize", "0x30 init failed");
    Require(sceNpMatching2GetMemoryInfo(&mem) == 0 && mem.totalMemSize == 0x100000 && mem.curMemUsage == 0 && mem.maxMemUsage == 0, "sceNpMatching2GetMemoryInfo", "custom pool size or reset mismatch");
    Require(sceNpMatching2GetSslMemoryInfo(&sslMem) == 0 && sslMem.totalMemSize == 0x60000 && sslMem.curMemUsage == 0 && sslMem.maxMemUsage == 0, "sceNpMatching2GetSslMemoryInfo", "custom ssl pool size mismatch");
    Require(sceNpMatching2Terminate() == 0, "sceNpMatching2Terminate", "terminate after 0x30 init failed");
}

void TestLocalRoomQueries(std::uint16_t ctxId, std::uint16_t ctxAId) {
    std::uint16_t memberIds[4] = {0x1111, 0x2222, 0x3333, 0x4444};
    unsigned char password[8] = {0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
    unsigned char optParam[16] = {0xBB, 0xBB, 0xBB, 0xBB};

    Require(sceNpMatching2GetRoomMemberIdListLocal(ctxId, 5, nullptr, 4) == InvalidArgument, "sceNpMatching2GetRoomMemberIdListLocal", "null output with non-zero count accepted");
    Require(sceNpMatching2GetRoomMemberIdListLocal(99, 5, nullptr, 0) == ContextNotFound, "sceNpMatching2GetRoomMemberIdListLocal", "unknown context not rejected");
    Require(sceNpMatching2GetRoomMemberIdListLocal(ctxId, 0, nullptr, 0) == InvalidRoomId, "sceNpMatching2GetRoomMemberIdListLocal", "room 0 not rejected");
    Require(sceNpMatching2GetRoomMemberIdListLocal(ctxId, 5, nullptr, 0) == ContextNotStarted, "sceNpMatching2GetRoomMemberIdListLocal", "count query on never-started context failed");
    Require(sceNpMatching2GetRoomMemberIdListLocal(ctxId, 5, memberIds, 4) == ContextNotStarted && memberIds[0] == 0x1111, "sceNpMatching2GetRoomMemberIdListLocal", "never-started context failed or modified output");
    Require(sceNpMatching2GetRoomMemberIdListLocal(ctxAId, 5, memberIds, 4) == ContextNotStarted, "sceNpMatching2GetRoomMemberIdListLocal", "A context did not return CONTEXT_NOT_STARTED");

    Require(sceNpMatching2GetRoomPasswordLocal(99, 5, nullptr) == InvalidArgument, "sceNpMatching2GetRoomPasswordLocal", "null password not rejected before context");
    Require(sceNpMatching2GetRoomPasswordLocal(99, 5, password) == ContextNotFound, "sceNpMatching2GetRoomPasswordLocal", "unknown context not rejected");
    Require(sceNpMatching2GetRoomPasswordLocal(ctxId, 0, password) == InvalidRoomId, "sceNpMatching2GetRoomPasswordLocal", "room 0 not rejected");
    Require(sceNpMatching2GetRoomPasswordLocal(ctxId, 5, password) == ContextNotStarted && password[0] == 0xAA, "sceNpMatching2GetRoomPasswordLocal", "never-started context failed or modified output");
    Require(sceNpMatching2GetRoomPasswordLocal(ctxAId, 5, password) == ContextNotStarted, "sceNpMatching2GetRoomPasswordLocal", "A context did not return CONTEXT_NOT_STARTED");

    Require(sceNpMatching2GetSignalingOptParamLocal(99, 5, nullptr) == InvalidArgument, "sceNpMatching2GetSignalingOptParamLocal", "null optParam not rejected before context");
    Require(sceNpMatching2GetSignalingOptParamLocal(99, 5, optParam) == ContextNotFound, "sceNpMatching2GetSignalingOptParamLocal", "unknown context not rejected");
    Require(sceNpMatching2GetSignalingOptParamLocal(ctxId, 0, optParam) == InvalidRoomId, "sceNpMatching2GetSignalingOptParamLocal", "room 0 not rejected");
    Require(sceNpMatching2GetSignalingOptParamLocal(ctxId, 5, optParam) == ContextNotStarted && optParam[0] == 0xBB, "sceNpMatching2GetSignalingOptParamLocal", "never-started context failed or modified output");
    Require(sceNpMatching2GetSignalingOptParamLocal(ctxAId, 5, optParam) == ContextNotStarted, "sceNpMatching2GetSignalingOptParamLocal", "A context did not return CONTEXT_NOT_STARTED");
}

void TestSignalingAndManualUdp(std::uint16_t ctxId, std::uint16_t ctxAId) {
    Require(sceNpMatching2RegisterManualUdpSignalingCallback(99, nullptr, nullptr) == InvalidContextId, "sceNpMatching2RegisterManualUdpSignalingCallback", "unknown context accepted");
    Require(sceNpMatching2RegisterManualUdpSignalingCallback(ctxId, reinterpret_cast<void*>(0x1234), reinterpret_cast<void*>(0x5678)) == 0, "sceNpMatching2RegisterManualUdpSignalingCallback", "valid context registration failed");
    Require(sceNpMatching2RegisterManualUdpSignalingCallback(ctxAId, nullptr, nullptr) == 0, "sceNpMatching2RegisterManualUdpSignalingCallback", "A context registration failed");

    Require(sceNpMatching2SignalingEnableManualUdpMode(99) == SignalingContextNotFound, "sceNpMatching2SignalingEnableManualUdpMode", "unknown context accepted");
    Require(sceNpMatching2SignalingEnableManualUdpMode(ctxId) == 0, "sceNpMatching2SignalingEnableManualUdpMode", "enabling on regular context failed");
    Require(sceNpMatching2SignalingEnableManualUdpMode(ctxAId) == 0, "sceNpMatching2SignalingEnableManualUdpMode", "enabling on A context failed");

    Require(sceNpMatching2SignalingAbortConnection(99, 5, 1) == SignalingContextNotFound, "sceNpMatching2SignalingAbortConnection", "unknown context accepted");
    Require(sceNpMatching2SignalingAbortConnection(ctxId, 0, 1) == SignalingInvalidArgument, "sceNpMatching2SignalingAbortConnection", "room 0 accepted");
    Require(sceNpMatching2SignalingAbortConnection(ctxId, 5, 0) == SignalingInvalidArgument, "sceNpMatching2SignalingAbortConnection", "member 0 accepted");
    Require(sceNpMatching2SignalingAbortConnection(ctxId, 5, 1) == SignalingPeerNotFound, "sceNpMatching2SignalingAbortConnection", "valid context did not return PEER_NOT_FOUND");

    Require(sceNpMatching2SignalingEstablishConnection(99, 5, 1) == SignalingContextNotFound, "sceNpMatching2SignalingEstablishConnection", "unknown context accepted");
    Require(sceNpMatching2SignalingEstablishConnection(ctxId, 0, 1) == SignalingInvalidArgument, "sceNpMatching2SignalingEstablishConnection", "room 0 accepted");
    Require(sceNpMatching2SignalingEstablishConnection(ctxId, 5, 0) == SignalingInvalidArgument, "sceNpMatching2SignalingEstablishConnection", "member 0 accepted");
    Require(sceNpMatching2SignalingEstablishConnection(ctxId, 5, 1) == SignalingPeerNotFound, "sceNpMatching2SignalingEstablishConnection", "valid context did not return PEER_NOT_FOUND");

    Require(sceNpMatching2SignalingCancelPeerNetInfo(99, 1) == SignalingContextNotFound, "sceNpMatching2SignalingCancelPeerNetInfo", "unknown context accepted");
    Require(sceNpMatching2SignalingCancelPeerNetInfo(ctxId, 0) == SignalingInvalidArgument, "sceNpMatching2SignalingCancelPeerNetInfo", "reqId 0 accepted");
    Require(sceNpMatching2SignalingCancelPeerNetInfo(ctxId, 42) == SignalingReqNotFound, "sceNpMatching2SignalingCancelPeerNetInfo", "valid context did not return REQ_NOT_FOUND");

    std::uint32_t reqId = 77;
    Require(sceNpMatching2SignalingGetPeerNetInfo(99, 5, 1, nullptr) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfo", "null reqId not rejected before context");
    Require(sceNpMatching2SignalingGetPeerNetInfo(99, 5, 1, &reqId) == SignalingContextNotFound, "sceNpMatching2SignalingGetPeerNetInfo", "unknown context accepted");
    Require(sceNpMatching2SignalingGetPeerNetInfo(ctxId, 0, 1, &reqId) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfo", "room 0 accepted");
    Require(sceNpMatching2SignalingGetPeerNetInfo(ctxId, 5, 0, &reqId) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfo", "member 0 accepted");
    Require(sceNpMatching2SignalingGetPeerNetInfo(ctxId, 5, 1, &reqId) == SignalingPeerNotFound && reqId == 77, "sceNpMatching2SignalingGetPeerNetInfo", "valid context did not return PEER_NOT_FOUND without writing");

    NpMatching2SignalingNetInfo netInfo{};
    netInfo.size = sizeof(NpMatching2SignalingNetInfo);
    netInfo.localAddr = 0x12345678u;
    auto* const unmappedInfo = reinterpret_cast<NpMatching2SignalingNetInfo*>(std::uintptr_t{0x10});
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(99, 5, 1, nullptr) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfoResult", "null netInfo not rejected before context");
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(99, 5, 1, &netInfo) == SignalingContextNotFound, "sceNpMatching2SignalingGetPeerNetInfoResult", "unknown context accepted");
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(ctxId, 0, 1, &netInfo) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfoResult", "room 0 accepted");
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(ctxId, 5, 0, &netInfo) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfoResult", "member 0 accepted");
    errno = 71;
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(ctxId, 5, 1, unmappedInfo) == SignalingInvalidArgument && errno == 71, "sceNpMatching2SignalingGetPeerNetInfoResult", "unreadable netInfo accepted or errno clobbered");
    netInfo.size = 0x10;
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(ctxId, 5, 1, &netInfo) == SignalingInvalidArgument, "sceNpMatching2SignalingGetPeerNetInfoResult", "wrong netInfo size accepted");
    netInfo.size = sizeof(NpMatching2SignalingNetInfo);
    Require(sceNpMatching2SignalingGetPeerNetInfoResult(ctxId, 5, 1, &netInfo) == SignalingResultNotFound && netInfo.localAddr == 0x12345678u, "sceNpMatching2SignalingGetPeerNetInfoResult", "valid context did not return RESULT_NOT_FOUND without writing");
}

void TestRoomSessionRequests(std::uint16_t ctxId, std::uint16_t ctxAId) {
    unsigned char validRoomReq[64] = {9};
    unsigned char zeroReq[64] = {};
    unsigned char highRoomByte[64] = {0, 0, 0, 0, 0, 0, 0, 1};
    std::uint32_t requestId = 99;
    const auto* const unmapped = reinterpret_cast<const void*>(std::uintptr_t{0x10});

    const std::initializer_list<RequestFn> roomSessionFns = {
        sceNpMatching2SetRoomDataInternalExt,
        sceNpMatching2GetRoomMemberDataInternal,
        sceNpMatching2SetRoomMemberDataInternal,
        sceNpMatching2KickoutRoomMember,
        sceNpMatching2GrantRoomOwner,
        sceNpMatching2SendRoomChatMessage,
        sceNpMatching2SendRoomMessage,
        sceNpMatching2SetSignalingOptParam,
    };

    for (const RequestFn fn : roomSessionFns) {
        Require(fn(ctxId, nullptr, nullptr, &requestId) == InvalidArgument, "room session request", "null request accepted");
        Require(fn(ctxId, validRoomReq, nullptr, nullptr) == InvalidArgument, "room session request", "null requestId accepted");
        errno = 71;
        Require(fn(ctxId, unmapped, nullptr, &requestId) == InvalidArgument && errno == 71, "room session request", "unreadable request accepted or errno clobbered");
        Require(fn(ctxId, zeroReq, nullptr, &requestId) == InvalidRoomId, "room session request", "room 0 did not return INVALID_ROOM_ID");
        Require(fn(99, zeroReq, nullptr, &requestId) == InvalidRoomId, "room session request", "room 0 not checked before context");
        Require(fn(99, validRoomReq, nullptr, &requestId) == ContextNotFound, "room session request", "unknown context did not return CONTEXT_NOT_FOUND");
        Require(fn(ctxId, validRoomReq, nullptr, &requestId) == SessionNotFound, "room session request", "valid context did not return SESSION_NOT_FOUND");
        Require(fn(ctxAId, highRoomByte, nullptr, &requestId) == SessionNotFound, "room session request", "A context with high room byte did not return SESSION_NOT_FOUND");
    }

    const std::initializer_list<RequestFn> startRequestRoomFns = {
        sceNpMatching2GetRoomDataInternal,
        sceNpMatching2SetRoomDataExternal,
        sceNpMatching2SetRoomDataInternal,
        sceNpMatching2SignalingGetPingInfo,
    };

    for (const RequestFn fn : startRequestRoomFns) {
        Require(fn(ctxId, nullptr, nullptr, &requestId) == InvalidArgument, "start room request", "null request accepted");
        Require(fn(ctxId, validRoomReq, nullptr, nullptr) == InvalidArgument, "start room request", "null requestId accepted");
        errno = 71;
        Require(fn(ctxId, unmapped, nullptr, &requestId) == InvalidArgument && errno == 71, "start room request", "unreadable request accepted or errno clobbered");
        Require(fn(ctxId, zeroReq, nullptr, &requestId) == InvalidRoomId, "start room request", "room 0 did not return INVALID_ROOM_ID");
        Require(fn(99, zeroReq, nullptr, &requestId) == InvalidRoomId, "start room request", "room 0 not checked before context");
        Require(fn(99, validRoomReq, nullptr, &requestId) == ContextNotFound, "start room request", "unknown context did not return CONTEXT_NOT_FOUND");
        Require(RequestThrowsNotImplemented(fn, ctxId, validRoomReq, &requestId), "start room request", "valid context did not throw not implemented");
        Require(RequestThrowsNotImplemented(fn, ctxAId, highRoomByte, &requestId), "start room request", "A context with high room byte did not throw not implemented");
    }
    Require(requestId == 99, "room session request", "refused request modified requestId");
}

void TestLobbyRequests(std::uint16_t ctxId, std::uint16_t ctxAId) {
    unsigned char validWorldReq[32] = {3};
    unsigned char highWorldOutOfBounds[32] = {0, 0, 0, 0, 1};
    unsigned char validLobbyReq[64] = {7};
    unsigned char highLobbyByte[64] = {0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char zeroReq[64] = {};
    std::uint32_t requestId = 88;
    const auto* const unmapped = reinterpret_cast<const void*>(std::uintptr_t{0x10});

    Require(sceNpMatching2GetLobbyInfoList(ctxId, nullptr, nullptr, &requestId) == InvalidArgument, "sceNpMatching2GetLobbyInfoList", "null request accepted");
    Require(sceNpMatching2GetLobbyInfoList(ctxId, validWorldReq, nullptr, nullptr) == InvalidArgument, "sceNpMatching2GetLobbyInfoList", "null requestId accepted");
    errno = 71;
    Require(sceNpMatching2GetLobbyInfoList(ctxId, unmapped, nullptr, &requestId) == InvalidArgument && errno == 71, "sceNpMatching2GetLobbyInfoList", "unreadable request accepted or errno clobbered");
    Require(sceNpMatching2GetLobbyInfoList(ctxId, zeroReq, nullptr, &requestId) == InvalidWorldId, "sceNpMatching2GetLobbyInfoList", "world 0 did not return INVALID_WORLD_ID");
    Require(sceNpMatching2GetLobbyInfoList(99, highWorldOutOfBounds, nullptr, &requestId) == InvalidWorldId, "sceNpMatching2GetLobbyInfoList", "world id read past 32 bits");
    Require(sceNpMatching2GetLobbyInfoList(99, validWorldReq, nullptr, &requestId) == ContextNotFound, "sceNpMatching2GetLobbyInfoList", "unknown context did not return CONTEXT_NOT_FOUND");
    Require(sceNpMatching2GetLobbyInfoList(ctxId, validWorldReq, nullptr, &requestId) == ContextNotStarted, "sceNpMatching2GetLobbyInfoList", "valid context did not return CONTEXT_NOT_STARTED");
    Require(sceNpMatching2GetLobbyInfoList(ctxAId, validWorldReq, nullptr, &requestId) == ContextNotStarted, "sceNpMatching2GetLobbyInfoList", "A context did not return CONTEXT_NOT_STARTED");

    Require(sceNpMatching2JoinLobby(ctxId, nullptr, nullptr, &requestId) == InvalidArgument, "sceNpMatching2JoinLobby", "null request accepted");
    Require(sceNpMatching2JoinLobby(ctxId, validLobbyReq, nullptr, nullptr) == InvalidArgument, "sceNpMatching2JoinLobby", "null requestId accepted");
    errno = 71;
    Require(sceNpMatching2JoinLobby(ctxId, unmapped, nullptr, &requestId) == InvalidArgument && errno == 71, "sceNpMatching2JoinLobby", "unreadable request accepted or errno clobbered");
    Require(sceNpMatching2JoinLobby(ctxId, zeroReq, nullptr, &requestId) == InvalidLobbyId, "sceNpMatching2JoinLobby", "lobby 0 did not return INVALID_LOBBY_ID");
    Require(sceNpMatching2JoinLobby(99, validLobbyReq, nullptr, &requestId) == ContextNotFound, "sceNpMatching2JoinLobby", "unknown context did not return CONTEXT_NOT_FOUND");
    Require(sceNpMatching2JoinLobby(ctxId, validLobbyReq, nullptr, &requestId) == ContextNotStarted, "sceNpMatching2JoinLobby", "valid context did not return CONTEXT_NOT_STARTED");
    Require(sceNpMatching2JoinLobby(ctxAId, highLobbyByte, nullptr, &requestId) == ContextNotStarted, "sceNpMatching2JoinLobby", "A context did not return CONTEXT_NOT_STARTED");

    const std::initializer_list<RequestFn> lobbySessionFns = {
        sceNpMatching2LeaveLobby,
        sceNpMatching2GetLobbyMemberDataInternal,
        sceNpMatching2GetLobbyMemberDataInternalList,
        sceNpMatching2SetLobbyMemberDataInternal,
        sceNpMatching2SendLobbyChatMessage,
    };

    for (const RequestFn fn : lobbySessionFns) {
        Require(fn(ctxId, nullptr, nullptr, &requestId) == InvalidArgument, "lobby session request", "null request accepted");
        Require(fn(ctxId, validLobbyReq, nullptr, nullptr) == InvalidArgument, "lobby session request", "null requestId accepted");
        errno = 71;
        Require(fn(ctxId, unmapped, nullptr, &requestId) == InvalidArgument && errno == 71, "lobby session request", "unreadable request accepted or errno clobbered");
        Require(fn(ctxId, zeroReq, nullptr, &requestId) == InvalidLobbyId, "lobby session request", "lobby 0 did not return INVALID_LOBBY_ID");
        Require(fn(99, zeroReq, nullptr, &requestId) == InvalidLobbyId, "lobby session request", "lobby 0 not checked before context");
        Require(fn(99, validLobbyReq, nullptr, &requestId) == ContextNotFound, "lobby session request", "unknown context did not return CONTEXT_NOT_FOUND");
        Require(fn(ctxId, validLobbyReq, nullptr, &requestId) == SessionNotFound, "lobby session request", "valid context did not return SESSION_NOT_FOUND");
        Require(fn(ctxAId, highLobbyByte, nullptr, &requestId) == SessionNotFound, "lobby session request", "A context did not return SESSION_NOT_FOUND");
    }
    Require(requestId == 88, "lobby request", "refused request modified requestId");
}

}

int main() {
    TestMemoryInfo();

    NpMatching2InitializeParameter init{};
    init.size = 0x30;
    Require(sceNpMatching2Initialize(&init) == 0, "sceNpMatching2Initialize", "init failed");

    NpMatching2CreateContextParameter create{};
    create.size = 0x28;
    NpMatching2CreateContextParameterA createA{1, 0, 0x10};
    std::uint16_t ctxId = 0;
    std::uint16_t ctxAId = 0;
    Require(sceNpMatching2CreateContext(&create, &ctxId) == 0 && ctxId == 1, "sceNpMatching2CreateContext", "ctx create failed");
    Require(sceNpMatching2CreateContextA(&createA, &ctxAId) == 0 && ctxAId == 0x102, "sceNpMatching2CreateContextA", "ctxA create failed");

    TestLocalRoomQueries(ctxId, ctxAId);
    TestSignalingAndManualUdp(ctxId, ctxAId);
    TestRoomSessionRequests(ctxId, ctxAId);
    TestLobbyRequests(ctxId, ctxAId);

    Require(sceNpMatching2Terminate() == 0, "sceNpMatching2Terminate", "final terminate failed");

    if (failures != 0) return 1;
    std::puts("NpMatching2 Slice 1 tests passed");
    return 0;
}
