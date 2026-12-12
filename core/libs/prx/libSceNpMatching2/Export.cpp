#include "prx/libSceNpMatching2/include/Api.hpp"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

static constexpr int SCE_NP_MATCHING2_ERROR_ALREADY_INITIALIZED = static_cast<int>(0x80550C02);
static constexpr int SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED = static_cast<int>(0x80550C03);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT = static_cast<int>(0x80550C0A);
static constexpr int SCE_NP_MATCHING2_ERROR_CONTEXT_MAX = static_cast<int>(0x80550C04);
static constexpr int SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED = static_cast<int>(0x80550C08);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_CONTEXT_ID = static_cast<int>(0x80550C0B);
static constexpr int SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND = static_cast<int>(0x80550C06);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_SERVER_ID = static_cast<int>(0x80550C0C);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_WORLD_ID = static_cast<int>(0x80550C0D);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_LOBBY_ID = static_cast<int>(0x80550C0E);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID = static_cast<int>(0x80550C0F);
static constexpr int SCE_NP_MATCHING2_ERROR_SERVER_NOT_AVAILABLE = static_cast<int>(0x80550C28);
static constexpr int SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND = static_cast<int>(0x80550C3A);
static constexpr int SCE_NP_MATCHING2_ERROR_INVALID_CONTEXT = static_cast<int>(0x80550C3B);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED = static_cast<int>(0x80550E01);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND = static_cast<int>(0x80550E05);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_REQ_NOT_FOUND = static_cast<int>(0x80550E07);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_RESULT_NOT_FOUND = static_cast<int>(0x80550E13);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT = static_cast<int>(0x80550E15);
static constexpr int SCE_NP_MATCHING2_SIGNALING_ERROR_PEER_NOT_FOUND = static_cast<int>(0x80550E19);
static constexpr int SCE_NET_ERROR_RESOLVER_ETIMEDOUT = static_cast<int>(0x804101E2);
static constexpr std::int32_t SCE_NP_SIGNALING_CONN_STATUS_INACTIVE = 0;
static constexpr int MAX_CONTEXTS = 10;
static constexpr std::uint16_t CONTEXT_A_FLAG = 0x100;
static constexpr std::uint64_t CREATE_CONTEXT_PARAMETER_SIZE = 0x28;
static constexpr std::uint64_t CREATE_CONTEXT_PARAMETER_A_SIZE = 0x10;
static constexpr std::uint64_t DEFAULT_POOL_SIZE = 0x80000;
static constexpr std::uint64_t DEFAULT_SSL_POOL_SIZE = 0x40000;
static constexpr std::uint64_t SIGNALING_NET_INFO_SIZE = 0x18;

namespace {

static_assert(offsetof(NpMatching2InitializeParameter, size) == 0x20);
static_assert(sizeof(NpMatching2InitializeParameter) == 0x30);

static_assert(sizeof(NpMatching2CreateContextParameter) == CREATE_CONTEXT_PARAMETER_SIZE);
static_assert(sizeof(NpMatching2CreateContextParameterA) == CREATE_CONTEXT_PARAMETER_A_SIZE);
static_assert(sizeof(NpMatching2MemoryInfo) == 0x18);
static_assert(sizeof(NpMatching2SignalingNetInfo) == SIGNALING_NET_INFO_SIZE);

struct CallbackEntry {
    void* callback = nullptr;
    void* userdata = nullptr;
};

struct Matching2Context {
    bool isContextA = false;
    bool manualUdpMode = false;
    CallbackEntry roomEventCallback{};
    CallbackEntry roomMessageCallback{};
    CallbackEntry lobbyEventCallback{};
    CallbackEntry lobbyMessageCallback{};
    CallbackEntry signalingCallback{};
    CallbackEntry manualUdpSignalingCallback{};
};

std::mutex matching2Mutex;
bool matching2Initialized = false;
std::unordered_map<std::uint16_t, Matching2Context> contexts;
int nextContextId = 1;
std::uint16_t signalingPort = 0;
CallbackEntry contextCallback{};
NpMatching2MemoryInfo memoryInfo{};
NpMatching2MemoryInfo sslMemoryInfo{};

enum class Leading { ServerId, WorldId, LobbyId, RoomId };

void UpdateMemoryUsage() {
    const std::uint64_t usage = std::min(memoryInfo.totalMemSize, static_cast<std::uint64_t>(contexts.size()) * sizeof(Matching2Context));
    memoryInfo.curMemUsage = usage;
    memoryInfo.maxMemUsage = std::max(memoryInfo.maxMemUsage, usage);
}

int CheckContext(std::uint16_t ctxId) {
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    return contexts.contains(ctxId) ? 0 : SCE_NP_MATCHING2_ERROR_INVALID_CONTEXT_ID;
}

int AllocateContext(std::uint16_t* ctxId, std::uint16_t flag) {
    for (int tried = 0; tried < MAX_CONTEXTS; ++tried) {
        const auto candidate = static_cast<std::uint16_t>((nextContextId - 1 + tried) % MAX_CONTEXTS + 1);
        if (contexts.contains(candidate) || contexts.contains(candidate | CONTEXT_A_FLAG)) continue;
        const std::uint16_t resultId = candidate | flag;
        const bool written = GuestCopyOut_nid_no_patch(ctxId, &resultId, sizeof(resultId));
        if (!written) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
        Matching2Context context{};
        context.isContextA = flag != 0;
        contexts.emplace(resultId, context);
        UpdateMemoryUsage();
        nextContextId = candidate % MAX_CONTEXTS + 1;
        return 0;
    }
    return SCE_NP_MATCHING2_ERROR_CONTEXT_MAX;
}

template <typename T>
bool CopyInGuestValue(T& dst, const void* src) {
    return GuestCopyIn_nid_no_patch(&dst, src, sizeof(dst));
}

int CheckRequest(const void* request, const std::uint32_t* requestId, Leading leading) {
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!request || !requestId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (leading == Leading::ServerId) {
        std::uint16_t serverId = 0;
        if (!CopyInGuestValue(serverId, request)) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
        return serverId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_SERVER_ID : 0;
    }
    if (leading == Leading::WorldId) {
        std::uint32_t worldId = 0;
        if (!CopyInGuestValue(worldId, request)) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
        return worldId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_WORLD_ID : 0;
    }
    if (leading == Leading::LobbyId) {
        std::uint64_t lobbyId = 0;
        if (!CopyInGuestValue(lobbyId, request)) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
        return lobbyId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_LOBBY_ID : 0;
    }
    std::uint64_t roomId = 0;
    if (!CopyInGuestValue(roomId, request)) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return roomId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID : 0;
}

int StartRequest(const char* name, std::uint16_t ctxId, const void* request, const std::uint32_t* requestId, Leading leading) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckRequest(request, requestId, leading)) return error;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    NotImplemented_nid_no_patch(name);
    return 0;
}

int OfflineRequest(std::uint16_t ctxId, const void* request, const std::uint32_t* requestId, Leading leading, int offlineError) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckRequest(request, requestId, leading)) return error;
    return contexts.contains(ctxId) ? offlineError : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
}

int CheckLocal(std::uint16_t ctxId) {
    return contexts.contains(ctxId) ? SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
}

int CheckRoomLocal(std::uint16_t ctxId, std::uint64_t roomId, const void* output) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!output) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    return roomId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED;
}

int CopyMemoryInfoOut(NpMatching2MemoryInfo* memInfo, const NpMatching2MemoryInfo& source) {
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!memInfo) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    const bool copied = GuestCopyOut_nid_no_patch(memInfo, &source, sizeof(source));
    return copied ? 0 : SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
}

int ConnectionInfo(std::uint16_t ctxId, const void* info) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!info) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return contexts.contains(ctxId) ? SCE_NP_MATCHING2_SIGNALING_ERROR_PEER_NOT_FOUND : SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
}

int SignalingPeerOperation(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
    if (roomId == 0 || memberId == 0) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return SCE_NP_MATCHING2_SIGNALING_ERROR_PEER_NOT_FOUND;
}

}

extern "C" {

int APS5_VABI sceNpMatching2ContextStart(std::uint16_t ctxId, std::uint64_t timeout) {
    (void)ctxId;
    (void)timeout;
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    return SCE_NET_ERROR_RESOLVER_ETIMEDOUT;
}

int APS5_VABI sceNpMatching2ContextStop(std::uint16_t ctxId) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED;
}

int APS5_VABI sceNpMatching2CreateContext(const NpMatching2CreateContextParameter* param, std::uint16_t* ctxId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!param || !ctxId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    NpMatching2CreateContextParameter localParam{};
    const bool read = GuestCopyIn_nid_no_patch(&localParam, param, sizeof(localParam));
    if (!read || localParam.size != CREATE_CONTEXT_PARAMETER_SIZE) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return AllocateContext(ctxId, 0);
}

int APS5_VABI sceNpMatching2CreateJoinRoom() {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2DestroyContext(std::uint16_t ctxId) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts.erase(ctxId);
    UpdateMemoryUsage();
    return 0;
}

int APS5_VABI sceNpMatching2GetRoomDataExternalList() {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2GetRoomDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2GetRoomMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2GetServerId(std::uint16_t ctxId, std::uint16_t* serverId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!serverId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return CheckLocal(ctxId);
}

int APS5_VABI sceNpMatching2GetUserInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!request || !requestId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    if ((ctxId & CONTEXT_A_FLAG) != 0) return SCE_NP_MATCHING2_ERROR_INVALID_CONTEXT;
    std::uint16_t serverId = 0;
    const bool copied = GuestCopyIn_nid_no_patch(&serverId, request, sizeof(serverId));
    if (!copied) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (serverId == 0) return SCE_NP_MATCHING2_ERROR_INVALID_SERVER_ID;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2GetWorldInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return StartRequest(__func__, ctxId, request, requestId, Leading::ServerId);
}

int APS5_VABI sceNpMatching2Initialize(const NpMatching2InitializeParameter* param) {
    std::lock_guard lock(matching2Mutex);
    if (matching2Initialized) return SCE_NP_MATCHING2_ERROR_ALREADY_INITIALIZED;
    if (!param) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    std::uint64_t size = 0;
    const bool copied = GuestCopyIn_nid_no_patch(&size, &param->size, sizeof(size));
    if (!copied || (size != offsetof(NpMatching2InitializeParameter, sslPoolSize) && size != sizeof(NpMatching2InitializeParameter))) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    NpMatching2InitializeParameter localParam{};
    if (!GuestCopyIn_nid_no_patch(&localParam, param, static_cast<std::size_t>(size))) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    memoryInfo = NpMatching2MemoryInfo{localParam.poolSize != 0 ? localParam.poolSize : DEFAULT_POOL_SIZE, 0, 0};
    const std::uint64_t configuredSsl = size == sizeof(NpMatching2InitializeParameter) ? localParam.sslPoolSize : 0;
    sslMemoryInfo = NpMatching2MemoryInfo{configuredSsl != 0 ? configuredSsl : DEFAULT_SSL_POOL_SIZE, 0, 0};
    matching2Initialized = true;
    return 0;
}

int APS5_VABI sceNpMatching2JoinRoom() {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2KickoutRoomMember(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2LeaveRoom(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2RegisterContextCallback(void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    contextCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2RegisterRoomEventCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].roomEventCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2RegisterRoomMessageCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].roomMessageCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2RegisterSignalingCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].signalingCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2SearchRoom() {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2SendRoomChatMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SendRoomMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    std::lock_guard lock(matching2Mutex);
    if (!request) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!requestId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    std::uint64_t roomId = 0;
    if (!CopyInGuestValue(roomId, request)) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (roomId == 0) return SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID;
    return contexts.contains(ctxId) ? SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
}

int APS5_VABI sceNpMatching2SetDefaultRequestOptParam(std::uint16_t ctxId, const void* requestOpt) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!requestOpt) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return CheckContext(ctxId);
}

int APS5_VABI sceNpMatching2SetRoomDataExternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SetRoomDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SetRoomMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SetUserInfo(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return StartRequest(__func__, ctxId, request, requestId, Leading::ServerId);
}

int APS5_VABI sceNpMatching2SignalingGetConnectionInfo(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t infoType, void* info) {
    (void)roomId;
    (void)memberId;
    (void)infoType;
    return ConnectionInfo(ctxId, info);
}

int APS5_VABI sceNpMatching2Terminate(void) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    matching2Initialized = false;
    contexts.clear();
    nextContextId = 1;
    contextCallback = CallbackEntry{};
    memoryInfo = NpMatching2MemoryInfo{};
    sslMemoryInfo = NpMatching2MemoryInfo{};
    return 0;
}

int APS5_VABI sceNpMatching2AbortContextStart(std::uint16_t ctxId) {
    (void)ctxId;
    std::lock_guard lock(matching2Mutex);
    return matching2Initialized ? 0 : SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
}

int APS5_VABI sceNpMatching2CreateContextA(const NpMatching2CreateContextParameterA* param, std::uint16_t* ctxId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!param || !ctxId) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    NpMatching2CreateContextParameterA localParam{};
    const bool read = GuestCopyIn_nid_no_patch(&localParam, param, sizeof(localParam));
    if (!read || localParam.size != CREATE_CONTEXT_PARAMETER_A_SIZE) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return AllocateContext(ctxId, CONTEXT_A_FLAG);
}

int APS5_VABI sceNpMatching2CreateContextInternal(void) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2CreateJoinRoomA(void) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2GetLobbyInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::WorldId, SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED);
}

int APS5_VABI sceNpMatching2GetLobbyMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2GetLobbyMemberDataInternalList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2GetMemoryInfo(NpMatching2MemoryInfo* memInfo) {
    std::lock_guard lock(matching2Mutex);
    return CopyMemoryInfoOut(memInfo, memoryInfo);
}

int APS5_VABI sceNpMatching2GetRoomJoinedSlotMaskLocal(std::uint16_t ctxId, std::uint64_t roomId, std::uint64_t* joinedSlotMask) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!joinedSlotMask) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    return roomId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_SERVER_ID : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED;
}

int APS5_VABI sceNpMatching2GetRoomMemberDataExternalList(void) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2GetRoomMemberIdListLocal(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t* memberId, std::uint64_t memberIdNum) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!memberId && memberIdNum != 0) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    return roomId == 0 ? SCE_NP_MATCHING2_ERROR_INVALID_ROOM_ID : SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED;
}

int APS5_VABI sceNpMatching2GetRoomPasswordLocal(std::uint16_t ctxId, std::uint64_t roomId, void* roomPassword) {
    return CheckRoomLocal(ctxId, roomId, roomPassword);
}

int APS5_VABI sceNpMatching2GetSignalingOptParamLocal(std::uint16_t ctxId, std::uint64_t roomId, void* optParam) {
    return CheckRoomLocal(ctxId, roomId, optParam);
}

int APS5_VABI sceNpMatching2GetSslMemoryInfo(NpMatching2MemoryInfo* memInfo) {
    std::lock_guard lock(matching2Mutex);
    return CopyMemoryInfoOut(memInfo, sslMemoryInfo);
}

int APS5_VABI sceNpMatching2GetUserInfoListA(void) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpMatching2GetWorldIdArrayForAllServers(std::uint16_t ctxId, void* worldIds, std::uint64_t worldIdsNum, void* resultNum) {
    (void)worldIdsNum;
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_FOUND;
    if (!worldIds || !resultNum) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return SCE_NP_MATCHING2_ERROR_SERVER_NOT_AVAILABLE;
}

int APS5_VABI sceNpMatching2GrantRoomOwner(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2JoinLobby(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_CONTEXT_NOT_STARTED);
}

int APS5_VABI sceNpMatching2JoinRoomA(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return StartRequest(__func__, ctxId, request, requestId, Leading::RoomId);
}

int APS5_VABI sceNpMatching2LeaveLobby(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2RegisterLobbyEventCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].lobbyEventCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2RegisterLobbyMessageCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].lobbyMessageCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2RegisterManualUdpSignalingCallback(std::uint16_t ctxId, void* callback, void* userdata) {
    std::lock_guard lock(matching2Mutex);
    if (const int error = CheckContext(ctxId)) return error;
    contexts[ctxId].manualUdpSignalingCallback = CallbackEntry{callback, userdata};
    return 0;
}

int APS5_VABI sceNpMatching2SendLobbyChatMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

namespace {
constexpr std::uint64_t EXTRA_INIT_FIRST = 8000000;
constexpr std::uint64_t EXTRA_INIT_SECOND_DEFAULT = 20000000;
constexpr std::uint16_t EXTRA_INIT_FLAG_VALUE = 0x245b;

struct ExtraInitParam {
    std::uint8_t flags;
    std::uint8_t reserved[7];
    std::uint64_t value;
};

std::mutex extraInitMutex;
std::uint64_t extraInitPair[2] = {EXTRA_INIT_FIRST, EXTRA_INIT_SECOND_DEFAULT};
std::uint16_t extraInitFlagValue = 0;
}

int APS5_VABI sceNpMatching2SetExtraInitParam(const void* param) {
    if (!param) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    ExtraInitParam local{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&local, param, sizeof(local));
    errno = savedErrno;
    if (!copied) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(extraInitMutex);
    if (local.flags & 1) extraInitFlagValue = EXTRA_INIT_FLAG_VALUE;
    extraInitPair[0] = EXTRA_INIT_FIRST;
    extraInitPair[1] = local.value != 0 ? local.value : EXTRA_INIT_SECOND_DEFAULT;
    return 0;
}

int APS5_VABI sceNpMatching2SetLobbyMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::LobbyId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SetRoomDataInternalExt(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SetSignalingOptParam(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SignalingAbortConnection(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId) {
    return SignalingPeerOperation(ctxId, roomId, memberId);
}

int APS5_VABI sceNpMatching2SignalingCancelPeerNetInfo(std::uint16_t ctxId, std::uint32_t reqId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
    if (reqId == 0) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return SCE_NP_MATCHING2_SIGNALING_ERROR_REQ_NOT_FOUND;
}

int APS5_VABI sceNpMatching2SignalingEnableManualUdpMode(std::uint16_t ctxId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    const auto it = contexts.find(ctxId);
    if (it == contexts.end()) return SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
    it->second.manualUdpMode = true;
    return 0;
}

int APS5_VABI sceNpMatching2SignalingEstablishConnection(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId) {
    return SignalingPeerOperation(ctxId, roomId, memberId);
}

int APS5_VABI sceNpMatching2SignalingGetConnectionInfoA(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t infoType, void* info) {
    (void)roomId;
    (void)memberId;
    (void)infoType;
    return ConnectionInfo(ctxId, info);
}

int APS5_VABI sceNpMatching2SignalingGetConnectionStatus(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t* connStatus, void* peerAddr, std::uint16_t* peerPort) {
    (void)roomId;
    (void)memberId;
    (void)peerAddr;
    (void)peerPort;
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!connStatus) NotImplemented_nid_no_patch(__func__);
    if (const int error = CheckContext(ctxId)) return error;
    const std::int32_t status = SCE_NP_SIGNALING_CONN_STATUS_INACTIVE;
    const bool copied = GuestCopyOut_nid_no_patch(connStatus, &status, sizeof(status));
    if (!copied) return SCE_NP_MATCHING2_ERROR_INVALID_ARGUMENT;
    return 0;
}

extern "C" bool NpMatching2IsInitialized_nid_no_patch() {
    std::lock_guard lock(matching2Mutex);
    return matching2Initialized;
}

int APS5_VABI sceNpMatching2SignalingGetPeerNetInfo(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::uint32_t* reqId) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!reqId) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
    if (roomId == 0 || memberId == 0) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return SCE_NP_MATCHING2_SIGNALING_ERROR_PEER_NOT_FOUND;
}

int APS5_VABI sceNpMatching2SignalingGetPeerNetInfoResult(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, NpMatching2SignalingNetInfo* netInfo) {
    std::lock_guard lock(matching2Mutex);
    if (!matching2Initialized) return SCE_NP_MATCHING2_SIGNALING_ERROR_NOT_INITIALIZED;
    if (!netInfo) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    if (!contexts.contains(ctxId)) return SCE_NP_MATCHING2_SIGNALING_ERROR_CTX_NOT_FOUND;
    if (roomId == 0 || memberId == 0) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    std::uint64_t size = 0;
    const bool copied = GuestCopyIn_nid_no_patch(&size, &netInfo->size, sizeof(size));
    if (!copied || size != SIGNALING_NET_INFO_SIZE) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return SCE_NP_MATCHING2_SIGNALING_ERROR_RESULT_NOT_FOUND;
}

int APS5_VABI sceNpMatching2SignalingGetPingInfo(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId) {
    (void)requestOpt;
    return OfflineRequest(ctxId, request, requestId, Leading::RoomId, SCE_NP_MATCHING2_ERROR_SESSION_NOT_FOUND);
}

int APS5_VABI sceNpMatching2SignalingGetPort(std::uint16_t* port) {
    if (port == nullptr) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(matching2Mutex);
    const std::uint16_t currentPort = signalingPort;
    const bool copied = GuestCopyOut_nid_no_patch(port, &currentPort, sizeof(currentPort));
    if (!copied) return SCE_NP_MATCHING2_SIGNALING_ERROR_INVALID_ARGUMENT;
    return 0;
}

int APS5_VABI sceNpMatching2SignalingSetPort(std::uint16_t port) {
    std::lock_guard lock(matching2Mutex);
    signalingPort = port;
    return 0;
}

}
