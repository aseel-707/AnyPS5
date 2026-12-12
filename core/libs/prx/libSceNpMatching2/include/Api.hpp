#pragma once

#include "SceTypes.hpp"

struct NpMatching2InitializeParameter {
    std::uint64_t poolSize;
    std::uint64_t cpuAffinityMask;
    std::int32_t threadPriority;
    std::uint8_t padding[4];
    std::uint64_t threadStackSize;
    std::uint64_t size;
    std::uint64_t sslPoolSize;
};

struct NpMatching2CreateContextParameter {
    const void* npId;
    const void* npCommunicationId;
    const void* npPassphrase;
    std::uint32_t serviceLabel;
    std::uint64_t size;
};

struct NpMatching2CreateContextParameterA {
    std::int32_t userId;
    std::uint32_t serviceLabel;
    std::uint64_t size;
};

struct NpMatching2SignalingNetInfo {
    std::uint64_t size;
    std::uint32_t localAddr;
    std::uint32_t mappedAddr;
    std::int32_t natStatus;
    std::uint32_t padding;
};

struct NpMatching2MemoryInfo {
    std::uint64_t totalMemSize;
    std::uint64_t curMemUsage;
    std::uint64_t maxMemUsage;
};

extern "C" {

int APS5_VABI sceNpMatching2ContextStart(std::uint16_t ctxId, std::uint64_t timeout);
int APS5_VABI sceNpMatching2ContextStop(std::uint16_t ctxId);
int APS5_VABI sceNpMatching2CreateContext(const NpMatching2CreateContextParameter* param, std::uint16_t* ctxId);
int APS5_VABI sceNpMatching2CreateJoinRoom();
int APS5_VABI sceNpMatching2DestroyContext(std::uint16_t ctxId);
int APS5_VABI sceNpMatching2GetRoomDataExternalList();
int APS5_VABI sceNpMatching2GetRoomDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetRoomMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetServerId(std::uint16_t ctxId, std::uint16_t* serverId);
int APS5_VABI sceNpMatching2GetUserInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetWorldInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2Initialize(const NpMatching2InitializeParameter* param);
int APS5_VABI sceNpMatching2JoinRoom();
int APS5_VABI sceNpMatching2KickoutRoomMember(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2LeaveRoom(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2RegisterContextCallback(void* callback, void* userdata);
int APS5_VABI sceNpMatching2RegisterRoomEventCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2RegisterRoomMessageCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2RegisterSignalingCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2SearchRoom();
int APS5_VABI sceNpMatching2SendRoomChatMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SendRoomMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetDefaultRequestOptParam(std::uint16_t ctxId, const void* requestOpt);
int APS5_VABI sceNpMatching2SetRoomDataExternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetRoomDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetRoomMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetUserInfo(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SignalingGetConnectionInfo(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t infoType, void* info);
int APS5_VABI sceNpMatching2Terminate(void);

int APS5_VABI sceNpMatching2AbortContextStart(std::uint16_t ctxId);
int APS5_VABI sceNpMatching2CreateContextA(const NpMatching2CreateContextParameterA* param, std::uint16_t* ctxId);
int APS5_VABI sceNpMatching2CreateContextInternal();
int APS5_VABI sceNpMatching2CreateJoinRoomA();
int APS5_VABI sceNpMatching2GetLobbyInfoList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetLobbyMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetLobbyMemberDataInternalList(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2GetMemoryInfo(NpMatching2MemoryInfo* memInfo);
int APS5_VABI sceNpMatching2GetRoomJoinedSlotMaskLocal(std::uint16_t ctxId, std::uint64_t roomId, std::uint64_t* joinedSlotMask);
int APS5_VABI sceNpMatching2GetRoomMemberDataExternalList();
int APS5_VABI sceNpMatching2GetRoomMemberIdListLocal(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t* memberId, std::uint64_t memberIdNum);
int APS5_VABI sceNpMatching2GetRoomPasswordLocal(std::uint16_t ctxId, std::uint64_t roomId, void* roomPassword);
int APS5_VABI sceNpMatching2GetSignalingOptParamLocal(std::uint16_t ctxId, std::uint64_t roomId, void* optParam);
int APS5_VABI sceNpMatching2GetSslMemoryInfo(NpMatching2MemoryInfo* memInfo);
int APS5_VABI sceNpMatching2GetUserInfoListA();
int APS5_VABI sceNpMatching2GetWorldIdArrayForAllServers(std::uint16_t ctxId, void* worldIds, std::uint64_t worldIdsNum, void* resultNum);
int APS5_VABI sceNpMatching2GrantRoomOwner(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2JoinLobby(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2JoinRoomA(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2LeaveLobby(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2RegisterLobbyEventCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2RegisterLobbyMessageCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2RegisterManualUdpSignalingCallback(std::uint16_t ctxId, void* callback, void* userdata);
int APS5_VABI sceNpMatching2SendLobbyChatMessage(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetExtraInitParam(const void* param);
int APS5_VABI sceNpMatching2SetLobbyMemberDataInternal(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetRoomDataInternalExt(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SetSignalingOptParam(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SignalingAbortConnection(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId);
int APS5_VABI sceNpMatching2SignalingCancelPeerNetInfo(std::uint16_t ctxId, std::uint32_t reqId);
int APS5_VABI sceNpMatching2SignalingEnableManualUdpMode(std::uint16_t ctxId);
int APS5_VABI sceNpMatching2SignalingEstablishConnection(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId);
int APS5_VABI sceNpMatching2SignalingGetConnectionInfoA(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t infoType, void* info);
int APS5_VABI sceNpMatching2SignalingGetConnectionStatus(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::int32_t* connStatus, void* peerAddr, std::uint16_t* peerPort);
int APS5_VABI sceNpMatching2SignalingGetLocalNetInfo(NpMatching2SignalingNetInfo* info);
int APS5_VABI sceNpMatching2SignalingGetPeerNetInfo(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, std::uint32_t* reqId);
int APS5_VABI sceNpMatching2SignalingGetPeerNetInfoResult(std::uint16_t ctxId, std::uint64_t roomId, std::uint16_t memberId, NpMatching2SignalingNetInfo* netInfo);
int APS5_VABI sceNpMatching2SignalingGetPingInfo(std::uint16_t ctxId, const void* request, const void* requestOpt, std::uint32_t* requestId);
int APS5_VABI sceNpMatching2SignalingGetPort(std::uint16_t* port);
int APS5_VABI sceNpMatching2SignalingSetPort(std::uint16_t port);
}

