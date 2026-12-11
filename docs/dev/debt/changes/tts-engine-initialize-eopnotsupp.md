# libSceTtsEngine

## change 11 exports (2 without a known name, bound by NID)

- [11 exports (2 without a known name, bound by NID)](../../../core/libs/prx/libSceTtsEngine/Export.cpp) (libSceTtsEngine) - every function export of `libSceTtsEngine.sprx` from the firmware 13.60 export table, names from aerolib.csv only where `tools/nid_names.py` `compute_nid` reproduces the NID. Signatures and parameter layouts are unknown, and the speech engine is not modelled: `sceTtsEngineInitialize` returns `EOPNOTSUPP` (`0x8002002D`) so the library remains uninitialized; the console's error for an unavailable speech engine is unknown.
