# libSceAppContent

## add Functional

- [sceAppContentDownloadDataGetAvailableSpaceKb, sceAppContentDownloadDataFormat](../../../core/libs/prx/libSceAppContent/Export.cpp) (libSceAppContent) - the host refuses a symbolic link or Windows reparse point as the download root before traversing it. The host returns `SCE_APP_CONTENT_ERROR_NOT_MOUNTED` in that case. A quota walk skips links below the root and charges each regular file in whole KiB, rounding up. Formatting removes links within the directory without following them. Console behaviour for these host filesystem features is unknown. The checks assume the host does not concurrently replace a directory during traversal.
