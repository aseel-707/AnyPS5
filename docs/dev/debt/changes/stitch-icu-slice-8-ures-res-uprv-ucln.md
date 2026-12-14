# libSceIcu

## remove | `ures_getByKey` | `8WDJjbxNvCg` |

## remove | `ures_getStringByKey` | `apt8-c9wFxQ` |

## remove | `ures_open` | `bpD6xUk4QVI` |

## add Resbund

- [Resource bundle C API](../../../core/libs/prx/libSceIcu/ResourceBundleApi.cpp) (`ures_open`, `ures_openDirect`, `ures_close`, `ures_getByKey`, `ures_getStringByKey`, `ures_getByKeyWithFallback`, `ures_getNextResource`, `ures_getNextString`, `ures_resetIterator`, `ures_getVersion`, `ures_getVersionNumber`) and [data swapper](../../../core/libs/prx/libSceIcu/DataSwap.cpp) (`ures_swap`) are backed by bundled ICU 78.1 with a host-side `UResourceBundle*` handle registry and are unverified on a console. The two C++ ABI exports (`ures_getValueWithFallback`, `ures_getAllItemsWithFallback`) remain unimplemented because they take guest `icu_68` C++ objects. Closes when: compared with the console.
- [Low-level resource data exports](../../../core/libs/prx/libSceIcu/ResourceData.cpp) (`res_read`, `res_getResource`, `res_countArrayItems`, `res_getArrayItem`, `res_getTableItemByIndex`, `res_getTableItemByKey`, `res_getStringNoTrace`, `res_getBinaryNoTrace`, `res_getIntVectorNoTrace`, `res_getAlias`) forward to bundled ICU 78.1 `uresdata.cpp` with guest copy-in/copy-out, provenance, and bounds validation (`res_read` calls `GuestFault_nid_no_patch` when `inBytes` is null with an acceptable `pInfo`) and are unverified on a console. Closes when: compared with the console.

## add Functional

- [Internal utility](../../../core/libs/prx/libSceIcu/InternalUtils.cpp) (`uprv_getMaxCharNameLength`, `uprv_getCharNameCharacters`, `uprv_itou`, `uprv_pathIsAbsolute`, `uprv_sortArray`, `uprv_stableBinarySearch`, `uprv_tzset`, `uprv_timezone`, `uprv_tzname`), [data swapper](../../../core/libs/prx/libSceIcu/DataSwap.cpp) (`uprv_ebcdicFromAscii`), and [cleanup](../../../core/libs/prx/libSceIcu/Cleanup.cpp) (`ucln_registerCleanup`, `ucln_cleanupOne`) C APIs are backed by bundled ICU 78.1 with guest ABI callback trampolines and are unverified on a console. The two C++ ABI currency helpers (`uprv_getStaticCurrencyName`, `uprv_parseCurrency`) remain unimplemented. Closes when: compared with the console.

## change [Cleanup](../../../core/libs/prx/libSceIcu/Configuration.cpp)

- [Cleanup](../../../core/libs/prx/libSceIcu/Configuration.cpp) is unverified on a console. `u_cleanup` follows ICU 78.1 [ucln_cmn.cpp](https://github.com/unicode-org/icu/blob/049e0d6a420629ac7db77256987d083a563287b5/icu4c/source/common/ucln_cmn.cpp) for the state this module keeps: it invokes guest library cleanup callbacks registered via [Cleanup.cpp](../../../core/libs/prx/libSceIcu/Cleanup.cpp), clears the functions stored by `u_setMemoryFunctions` and resets the data and time zone files directories. Pointers returned earlier by the directory getters are invalidated, as in ICU. ICU's tracing has no counterpart here. The NID comes from the 3.20 inventory and its presence on current firmware is unproven (see ICU export availability). Closes when: compared with the console.
