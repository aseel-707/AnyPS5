# libSceCommonDialog

## change [`_ZN3sce16CommonDialogUtil6ClientD0Ev`]

- [`_ZN3sce16CommonDialogUtil6ClientD0Ev`](../../../core/libs/prx/libSceCommonDialog/InventoryExports.cpp) (libSceCommonDialog) — NID `Ib1SMmbr07k`; in firmware 13.42 (#21860), the deleting `sce::CommonDialogUtil::Client` destructor traps with `ud2` on every call, so this calls `GuestFault_nid_no_patch` instead of `NotImplemented_nid_no_patch`.
