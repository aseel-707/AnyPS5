# libSceNpUtility

## remove [sceNpAppInfoIntCheckAvailability, sceNpAppInfoIntCheckAvailabilityA, sceNpAppInfoIntCheckAvailabilityAll, sceNpAppInfoIntCheckAvailabilityAllA, sceNpAppInfoIntCheckServiceAvailability, sceNpAppInfoIntCheckServiceAvailabilityA, sceNpAppInfoIntCheckServiceAvailabilityAll and sceNpAppInfoIntCheckServiceAvailabilityAllA]

## remove [sceNpTitleMetadataIntGetInfo]

## remove [sceNpLookupNetConvertJidToNpId and sceNpLookupNetConvertNpIdToJid]

## remove `sceNpBandwidthTestInitStartDownloadInternal`

## remove `sceNpBandwidthTestInitStartUploadInternal`

## change [sceNpAppInfoIntCreateRequest, sceNpAppInfoIntDestroyRequest and sceNpAppInfoIntAbortRequest]

- [sceNpAppInfoIntCreateRequest, sceNpAppInfoIntDestroyRequest and sceNpAppInfoIntAbortRequest](../../../core/libs/prx/libSceNpUtility/Export.cpp) (libSceNpUtility) - the 11.00 wrappers show a single current request: CreateRequest writes an id from 1, DestroyRequest clears it, and AbortRequest returns `0x8055B204` when there is none; all return `0x8055B202` when the family is not initialized. The host keeps one current id and resets it on finalization. Not measured on a PS5.

## change [sceNpBandwidthTestInitStart, sceNpBandwidthTestShutdownWithDetailedInfo]

- [sceNpBandwidthTestInitStart, sceNpBandwidthTestInitStartDownloadInternal, sceNpBandwidthTestInitStartUploadInternal and sceNpBandwidthTestShutdownWithDetailedInfo](../../../core/libs/prx/libSceNpUtility/Export.cpp) (libSceNpUtility) - offline answers, not measured on a PS5: the InitStart variants return `SCE_NP_ERROR_SIGNED_OUT` as `sceNpBandwidthTestInitStartDownload` and `InitStartUpload` do, so no test is ever started, and ShutdownWithDetailedInfo returns `SCE_NP_ERROR_INVALID_ARGUMENT` and writes nothing, as `sceNpBandwidthTestShutdown` does. None reads an argument, so their parameterless declarations stand; their prototypes remain unknown.

## add Functional

- [sceNpAppInfoIntCheckAvailability, sceNpAppInfoIntCheckAvailabilityA, sceNpAppInfoIntCheckAvailabilityAll, sceNpAppInfoIntCheckAvailabilityAllA, sceNpAppInfoIntCheckServiceAvailability, sceNpAppInfoIntCheckServiceAvailabilityA, sceNpAppInfoIntCheckServiceAvailabilityAll and sceNpAppInfoIntCheckServiceAvailabilityAllA](../../../core/libs/prx/libSceNpUtility/Export.cpp) (libSceNpUtility) - check null/list arguments (`0x8055B204`, from firmware 13.42 disassembly), initialization (`0x8055B202`) and active request id (`0x8055B204`), then return `SCE_NP_ERROR_SIGNED_OUT` without writing outputs. Parameters past the checked ones are not declared; the others have neutral names and the widths the module moves. Service payloads and exact offline error are unmodelled. Not measured on a PS5.
- [sceNpTitleMetadataIntGetInfo](../../../core/libs/prx/libSceNpUtility/Export.cpp) (libSceNpUtility) - checks null second/third arguments (`0x8055AA03`, from firmware 13.42 disassembly) and live request id (`0x8055AA09`), then returns `SCE_NP_ERROR_SIGNED_OUT` without writing outputs. Service-side metadata payloads and exact offline error are unmodelled. Not measured on a PS5.
- [sceNpLookupNetConvertJidToNpId and sceNpLookupNetConvertNpIdToJid](../../../core/libs/prx/libSceNpUtility/Export.cpp) (libSceNpUtility) - return `0x80550702` when uninitialized and `SCE_NP_ERROR_SIGNED_OUT` offline without reading arguments; parameterless declarations stand because the full prototypes and service-side Jid/NpId payloads are unverified. Not measured on a PS5.
