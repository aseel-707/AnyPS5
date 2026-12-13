# libSceSulphaDrv

## change [sceSulphaGetClientInfo, sceSulphaGetConnectedClientCount, sceSulphaMessage, sceSulphaSetBookmark and sceSulphaShutdown]

- [sceSulphaGetClientInfo, sceSulphaGetConnectedClientCount, sceSulphaMessage, sceSulphaSetBookmark and sceSulphaShutdown](../../../core/libs/prx/libSceSulphaDrv/Export.cpp) (libSceSulphaDrv) - pre-initialization checks match firmware 13.42 disassembly (`0x804D0003` for invalid arguments, otherwise `0x804D0002`). After `sceSulphaInit` succeeds, `sceSulphaShutdown` resets state, `sceSulphaGetConnectedClientCount` reports 0 connected clients, `sceSulphaGetClientInfo` checks output writability and returns `0x804D0004` with no remote profiler connected, and `sceSulphaMessage`/`sceSulphaSetBookmark` validate readability and record counts without network transport; initialized console return codes and client-info payload layout are not measured on hardware.

## change [sceSulphaGetNeededMemory and sceSulphaInit]

- [sceSulphaGetNeededMemory and sceSulphaInit](../../../core/libs/prx/libSceSulphaDrv/Export.cpp) (libSceSulphaDrv) - configuration field validation order matches firmware 13.42 disassembly, and unreadable/unwritable guest pointers fault via `GuestFault_nid_no_patch`. `sceSulphaGetNeededMemory` aligns `capacity` to 4 KiB plus 4 KiB control overhead, and `sceSulphaInit` tracks module initialization state and returns `0x804D0001` when already initialized; exact console memory sizing formula, extended `0x230` config fields, and concurrent lock-contention `0x804D0001` behaviour have not been measured on hardware.
