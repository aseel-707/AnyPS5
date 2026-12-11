# libSceAmpr

## change [sceAmprAmmSetPageTablePoolOccupancyNotificationThreshold]

- [sceAmprAmmSetPageTablePoolOccupancyNotificationThreshold](../../../core/libs/prx/libSceAmpr/Export.cpp) (libSceAmpr) - validates `threshold` in `[0, 100]` (`SCE_KERNEL_ERROR_EINVAL` outside that range) and configures the kernel-side AMM page-table pool occupancy notification threshold in `libkernel/Apr`. Occupancy is approximated as the count of distinct 2 MiB virtual regions covered by active AMM mappings and PRT reservations (capped at 512 entries), with edge-triggered notification state updated on AMM map, unmap, remap, and PRT mutations; console threshold bounds, error codes, and kernel notification delivery are unverified.

## change [sceAmprAmmGetUsageStatsData]

- [sceAmprAmmGetUsageStatsData](../../../core/libs/prx/libSceAmpr/Export.cpp) (libSceAmpr) - queries `AmmGetUsageStats_nid_no_patch` in `libkernel/Apr` to fill the caller-sized 24-byte statistics structure with 512 page-table pool entries, live allocated entry count, high watermark across active AMM mappings and PRT reservations (2 MiB region granularity), and ring idle flags `0x7`. The pool capacity and ring idle flags follow [KytyPS5](https://github.com/KytyPS5/KytyPS5/blob/main/src/libs/libAmpr.cpp) and are not measured on a console.

## add Functional

- [std::time_get<char> exports](../../../core/libs/prx/libSceAmpr/TimeGet.cpp) (libSceAmpr) - `_ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE_` and `_ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5_` implement the Dinkumware `std::time_get<char>` facet ABI using `libc` locale primitives and guest-safe memory copies. Only the `"C"` locale is supported via `_Locinfo`, matching `libc` and `libSceLibcInternal`; non-classic locales throw.
