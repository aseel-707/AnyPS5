# libSceVrHand

## add Functional

- [sceVrHandGetMesh](../../../core/libs/prx/libSceVrHand/Export.cpp) (libSceVrHand) - validates initialized state (`0x8a870001`), parameter size `0x10`, hand side (`0` or `1`), zeroed reserved bytes, and output descriptor size `0x40`; populates counts (`26`, `2405`, `12816`) and deterministic left/right-mirrored mesh buffers via safe guest copies, returning `0x8a870006` on invalid arguments or copy faults. Exact parameter and mesh struct layouts are unverified. Closes when: verified on a PS5.
- [sceVrHandGetResult](../../../core/libs/prx/libSceVrHand/Export.cpp) (libSceVrHand) - validates initialized state (`0x8a870001`), parameter size `0x18`, zero flags and reserved bytes; reports active tracking state/mode, monotonic sequence number when started, and untracked 26-joint hands with identity quaternions via safe guest copies, returning `0x8a870006` on invalid arguments or copy faults. Exact parameter and result struct layouts are unverified. Closes when: verified on a PS5.
