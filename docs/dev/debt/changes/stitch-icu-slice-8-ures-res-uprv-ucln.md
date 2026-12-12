# libSceIcu

## remove | `ures_getByKey` | `8WDJjbxNvCg` |

## remove | `ures_getStringByKey` | `apt8-c9wFxQ` |

## remove | `ures_open` | `bpD6xUk4QVI` |

## add Resbund

- [Resource bundle C API](../../../core/libs/prx/libSceIcu/ResourceBundleApi.cpp) (`ures_open`, `ures_openDirect`, `ures_close`, `ures_getByKey`, `ures_getStringByKey`, `ures_getByKeyWithFallback`, `ures_getNextResource`, `ures_getNextString`, `ures_resetIterator`, `ures_getVersion`, `ures_getVersionNumber`, `ures_swap`) is backed by bundled ICU 78.1 with a host-side `UResourceBundle*` handle registry and is unverified on a console. The two C++ ABI exports (`ures_getValueWithFallback`, `ures_getAllItemsWithFallback`) remain unimplemented because they take guest `icu_68` C++ objects. Closes when: compared with the console.
- [Low-level resource data exports](../../../core/libs/prx/libSceIcu/ResourceData.cpp) (`res_read`, `res_getResource`, `res_countArrayItems`, `res_getArrayItem`, `res_getTableItemByIndex`, `res_getTableItemByKey`, `res_getStringNoTrace`, `res_getBinaryNoTrace`, `res_getIntVectorNoTrace`, `res_getAlias`) forward to bundled ICU 78.1 `uresdata.cpp` with guest copy-in/copy-out, provenance, and bounds validation (`res_read` calls `GuestFault_nid_no_patch` when `inBytes` is null with an acceptable `pInfo`) and are unverified on a console. Closes when: compared with the console.

## add Functional

- [Internal utility and cleanup C APIs](../../../core/libs/prx/libSceIcu/InternalUtils.cpp) (`uprv_compareASCIIPropertyNames`, `uprv_ebcdicFromAscii`, `uprv_getMaxCharNameLength`, `uprv_getCharNameCharacters`, `uprv_itou`, `uprv_pathIsAbsolute`, `uprv_sortArray`, `uprv_stableBinarySearch`, `uprv_tzset`, `uprv_timezone`, `uprv_tzname`, `ucln_registerCleanup`, `ucln_cleanupOne`) are backed by bundled ICU 78.1 with guest ABI callback trampolines and are unverified on a console. The two C++ ABI currency helpers (`uprv_getStaticCurrencyName`, `uprv_parseCurrency`) remain unimplemented. Closes when: compared with the console.
