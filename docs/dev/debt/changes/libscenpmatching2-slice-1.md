# libSceNpMatching2

## change [The signaling calls before initialization]

- [The signaling calls before initialization](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - `sceNpMatching2SignalingGetConnectionInfo`, `GetConnectionInfoA`, `GetConnectionStatus`, `GetLocalNetInfo`, `AbortConnection`, `CancelPeerNetInfo`, `EnableManualUdpMode`, `EstablishConnection`, `GetPeerNetInfo` and `GetPeerNetInfoResult` return 0x80550E01 (signaling NOT_INITIALIZED) before `sceNpMatching2Initialize` and after `sceNpMatching2Terminate`. Firmware 13.42's `libSceNpMatching2.sprx` (read from disassembly and run under a CPU emulator on x86-64, not on a console) tests the signaling byte 0x90040 first in each of them; only `sceNpMatching2Initialize` sets it (through 0xd0) and `sceNpMatching2Terminate` clears it (through 0x150), so it follows `matching2Initialized` here. A failure inside those internal routines, which can leave the two flags apart, is not modelled.

## change [sceNpMatching2SendRoomMessage]

- [sceNpMatching2SendRoomMessage](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - firmware 13.42 [run natively](https://github.com/boykopovar/AnyPS5/pull/12623#issuecomment-6501291543) refused a null parameter with `INVALID_ARGUMENT` before checking initialization, unlike the other requests. Initialized calls validate `requestId`, leading `roomId`, and context, then return `SESSION_NOT_FOUND` (0x80550C3A) with no room joined offline; `INVALID_ARGUMENT` on an unreadable request pointer is a host-safety fallback. Not measured on a console

## change [29 request and query calls before initialization]

- [8 request and query calls before initialization](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - return 0x80550C03 (`SCE_NP_MATCHING2_ERROR_NOT_INITIALIZED`) while the library is not initialized and throw once it is: what they do then is unknown. Firmware 13.42's `libSceNpMatching2.sprx` (read from disassembly and run under a CPU emulator on x86-64, not on a console) tests its initialized byte at 0x9049c before anything else in each of them; only `sceNpMatching2Initialize` sets it and `sceNpMatching2Terminate` clears it, which `main` models as `matching2Initialized`. The calls:

## remove `sceNpMatching2GetRoomMemberDataInternal`

## remove `sceNpMatching2KickoutRoomMember`

## remove `sceNpMatching2SendRoomChatMessage`

## remove `sceNpMatching2SetRoomMemberDataInternal`

## remove `sceNpMatching2GetLobbyInfoList`

## remove `sceNpMatching2GetLobbyMemberDataInternal`

## remove `sceNpMatching2GetLobbyMemberDataInternalList`

## remove `sceNpMatching2GetMemoryInfo`

## remove `sceNpMatching2GetRoomMemberIdListLocal`

## remove `sceNpMatching2GetRoomPasswordLocal`

## remove `sceNpMatching2GetSignalingOptParamLocal`

## remove `sceNpMatching2GetSslMemoryInfo`

## remove `sceNpMatching2GrantRoomOwner`

## remove `sceNpMatching2JoinLobby`

## remove `sceNpMatching2LeaveLobby`

## remove `sceNpMatching2RegisterManualUdpSignalingCallback`

## remove `sceNpMatching2SendLobbyChatMessage`

## remove `sceNpMatching2SetLobbyMemberDataInternal`

## remove `sceNpMatching2SetRoomDataInternalExt`

## remove `sceNpMatching2SetSignalingOptParam`

## add Functional

- [sceNpMatching2GetMemoryInfo, sceNpMatching2GetSslMemoryInfo](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - report pool and SSL pool sizes configured in `sceNpMatching2Initialize` (defaulting to 0x80000 and 0x40000 when 0) and track per-context host usage; returning `INVALID_ARGUMENT` (0x80550C0A) on unwritable output pointers via `GuestCopyOut_nid_no_patch` is a host-safety fallback and is not measured on a console.
- [sceNpMatching2GetRoomMemberIdListLocal, sceNpMatching2GetRoomPasswordLocal, sceNpMatching2GetSignalingOptParamLocal](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - offline only, not measured on a console: with no context started, validate initialization, output pointer, context and non-zero room id, then return `CONTEXT_NOT_STARTED` (0x80550C08) without writing outputs.
- [sceNpMatching2RegisterManualUdpSignalingCallback, sceNpMatching2SignalingEnableManualUdpMode, sceNpMatching2SignalingAbortConnection, sceNpMatching2SignalingCancelPeerNetInfo, sceNpMatching2SignalingEstablishConnection, sceNpMatching2SignalingGetPeerNetInfo, sceNpMatching2SignalingGetPeerNetInfoResult](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - offline only, not measured on a console: manual UDP callback and mode are recorded per context; signaling peer and peer-net-info calls return `PEER_NOT_FOUND` (0x80550E19), `REQ_NOT_FOUND` (0x80550E07) or `RESULT_NOT_FOUND` (0x80550E13) with no peers or requests offline; `INVALID_ARGUMENT` (0x80550E15) on an unreadable `netInfo` pointer is a host-safety fallback.
- [Room and lobby offline requests (Slice 1)](../../../core/libs/prx/libSceNpMatching2/Export.cpp) (libSceNpMatching2) - offline only, not measured on a console: `GetLobbyInfoList` and `JoinLobby` validate leading world/lobby id and context then return `CONTEXT_NOT_STARTED` (0x80550C08); session-bound room and lobby requests (`SetRoomDataInternalExt`, `GetRoomMemberDataInternal`, `SetRoomMemberDataInternal`, `KickoutRoomMember`, `GrantRoomOwner`, `SendRoomChatMessage`, `SetSignalingOptParam`, `LeaveLobby`, `GetLobbyMemberDataInternal`, `GetLobbyMemberDataInternalList`, `SetLobbyMemberDataInternal`, `SendLobbyChatMessage`) return `SESSION_NOT_FOUND` (0x80550C3A) with no room or lobby joined offline; `INVALID_ARGUMENT` on unreadable request pointers is a host-safety fallback.
