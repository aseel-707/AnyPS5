# libSceNpTrophy2

## change [libSceNpTrophy2 pending exports]

- [libSceNpTrophy2 pending exports](../../../core/libs/prx/libSceNpTrophy2/Export.cpp) - 2 online-only named exports (`sceNpTrophy2SystemCheckNetSyncTitles`, `sceNpTrophy2SystemIsServerAvailable`) remain unimplemented and throw through `NotImplemented_nid_no_patch` because they depend on PSN server sync services.

## change [Additional callable exports]

- [Additional callable exports](../../../core/libs/prx/libSceNpTrophy2/Export.cpp) - 2 online-only entries (`sceNpTrophy2SystemNetSyncTitles`, `sceNpTrophy2SystemRemoveUserDataWithServerData`) remain parameterless throwing placeholders via `NotImplemented_nid_no_patch`.

## remove `sceNpTrophy2SystemBuildBgImageIconUri`

## remove `sceNpTrophy2SystemBuildTitleIconUri`

## remove `sceNpTrophy2SystemDestroyHandle`

## remove `sceNpTrophy2SystemGetTrophyConf`

## remove `sceNpTrophy2SystemGetTrophyData`

## remove `sceNpTrophy2SystemGetTrophyGroupData`

## remove `sceNpTrophy2SystemGetTrophyGroupDetails`

## remove `sceNpTrophy2SystemGetTrophyTitleData`

## remove `sceNpTrophy2SystemListAllTitles`

## remove `sceNpTrophy2SystemListPlayedTitles`

## remove `sceNpTrophy2SystemListTitlesByNpTitleId`

## remove `sceNpTrophy2SystemUnregisterTitleSyncedCallback`

## remove `sceNpTrophy2SystemUnregisterTitleUpdateCallback`

## add Functional

- [System trophy API](../../../core/libs/prx/libSceNpTrophy2/src/SystemApi.cpp) - does not deliver title-sync events and relies on host-assumed system struct layouts (`NpTrophy2SystemTitleConf`, `NpTrophy2SystemGroupConf`, `NpTrophy2SystemTrophyConf`, `NpTrophy2SystemTitleInfo`), error codes (`0x805539xx`), and local icon URI scheme (`trophy2://<titleId>/<serviceLabel>/<entry>`) not yet measured on PS5 hardware. Offline titles can register/unregister title-synced callbacks while `sceNpTrophy2SystemCheckCallback` dispatches title updates only; the 34 offline `sceNpTrophy2System*` exports implement context/handle lifecycle, icon URI building/reading, conf/details/data/set-array queries, local title listing, debug lock/unlock, and local record removal against `TrophyStore`/`StatStore` and `trophyNN.ucp`. Closes when: measured on a PS5. Labels: console, tested
