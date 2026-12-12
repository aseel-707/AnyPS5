# libSceJsc

## change [Older callable NIDs]

- [Older callable NIDs](../../../core/libs/prx/libSceJsc/LegacyExports.cpp): 192 exports have unverified signatures and behavior. 191 are named after the symbols the [verified NID name database](https://github.com/zecoxao/sce_symbols/blob/2883963a0a514ba6e77407a08ef4730a65e88254/aerolib.csv) gives for their NIDs, and the NID of each name matches; `NKE5vAmeA-o` has an unverified name. These are throwing import-resolution placeholders; no JavaScriptCore behavior is implemented. No matching NIDs were found in the later module inventory.

## add Functional

- [Inspector::DOMStorageBackendDispatcher](../../../core/libs/prx/libSceJsc/src/InspectorDOMStorageBackendDispatcher.cpp) (libSceJsc) - not compared with a console module; the console WebKit version and ABI layouts of `DOMStorageBackendDispatcher`, `BackendDispatcher`, `FrontendRouter` and `WTF::JSONImpl` are unverified. The six exports follow pinned WebKit [InspectorBackendDispatcher.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/inspector/InspectorBackendDispatcher.cpp) and [DOMStorage.json](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/inspector/protocol/DOMStorage.json) (`ENABLE_INSPECTOR_ALTERNATE_DISPATCHERS=0`); null or unreadable guest pointers throw where WebKit asserts or faults, and ABI-boundary container sizes, guest copies, JSON node traversal, and serialized output are bounded by per-call budgets. Closes when: compared with a console module.
