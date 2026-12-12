# libSceNpTrophy

## add Functional

- [sceNpTrophyCaptureScreenshot](../../../core/libs/prx/libSceNpTrophy/Export.cpp) (libSceNpTrophy) - validates the handle, target count (1..4), readable guest target array (returning 0x80551604 with errno preserved on unreadable memory as a host-safety fallback), and each target's registered context and trophy ID, then throws through `NotImplemented_nid_no_patch` because host screenshot capture is not implemented. Not measured on a console.

## change [sceNpTrophyCaptureScreenshot, sceNpTrophyConfigGetTrophyDetails, sceNpTrophyConfigGetTrophyFlagArray, sceNpTrophyConfigGetTrophyGroupArray, sceNpTrophyConfigGetTrophyGroupDetails, sceNpTrophyConfigGetTrophySetInfo, sceNpTrophyConfigGetTrophySetInfoInGroup, sceNpTrophyConfigGetTrophySetVersion, sceNpTrophyConfigGetTrophyTitleDetails, sceNpTrophyIntAbortHandle, sceNpTrophyIntCheckNetSyncTitles, sceNpTrophyIntCreateHandle]

- [sceNpTrophyConfigGetTrophyDetails, sceNpTrophyConfigGetTrophyFlagArray, sceNpTrophyConfigGetTrophyGroupArray, sceNpTrophyConfigGetTrophyGroupDetails, sceNpTrophyConfigGetTrophySetInfo, sceNpTrophyConfigGetTrophySetInfoInGroup, sceNpTrophyConfigGetTrophySetVersion, sceNpTrophyConfigGetTrophyTitleDetails, sceNpTrophyIntAbortHandle, sceNpTrophyIntCheckNetSyncTitles, sceNpTrophyIntCreateHandle](../../../core/libs/prx/libSceNpTrophy/Export.cpp) (libSceNpTrophy) - names and NIDs are present in the [PS5 3.20 export inventory](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libSceNpTrophy.c), but no credible prototypes were found. The declarations have no parameters solely to resolve known imports; this is not an ABI claim and callers must not call them until signatures are verified

## change [sceNpTrophySetInfoGetTrophyFlagArray]

- [sceNpTrophySetInfoGetTrophyFlagArray](../../../core/libs/prx/libSceNpTrophy/Export.cpp) - the 64-byte trophy flag input is copied from guest memory before OR-folding its four 16-byte lanes; the 16-byte result is written via a checked guest copy, leaving adjacent output bytes untouched and preserving host `errno`. Unreadable inputs or unwritable outputs call `GuestFault_nid_no_patch`, matching firmware 13.42 faulting on null inputs; inaccessible non-null memory behavior is not native-verified.

## change [sceNpTrophyGetGameInfo]

- [sceNpTrophyGetGameInfo](../../../core/libs/prx/libSceNpTrophy/Export.cpp) (libSceNpTrophy) - unencrypted `TROPCONF.SFM` packages populate title, description, per-grade counts and grade-weighted progress (15/30/90 points); encrypted `TROPCONF.ESFM` packages still fall back to `TROPnnn.PNG`/`GRnnn.PNG` counts with zero grade counts, empty strings and unweighted progress.

## change [sceNpTrophyGetGroupInfo]

- [sceNpTrophyGetGroupInfo](../../../core/libs/prx/libSceNpTrophy/Export.cpp) (libSceNpTrophy) - unencrypted `TROPCONF.SFM` packages answer both base (-1) and DLC groups with per-group counts, metadata and grade-weighted progress; encrypted `TROPCONF.ESFM` packages still answer only base group -1 and throw `NotImplemented_nid_no_patch` for DLC groups.

## change [sceNpTrophyGetTrophyInfo]

- [sceNpTrophyGetTrophyInfo](../../../core/libs/prx/libSceNpTrophy/Export.cpp) (libSceNpTrophy) - unencrypted `TROPCONF.SFM` packages report grade, group, hidden flag, name and description even with groups; encrypted `TROPCONF.ESFM` packages still report unknown grade, non-hidden, empty text and throw when groups exist. Unlock timestamps remain 0.
