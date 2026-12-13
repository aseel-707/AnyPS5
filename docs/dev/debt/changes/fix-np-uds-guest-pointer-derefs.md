# libSceNpUniversalDataSystem

## add Functional

- [Unreadable guest string and binary inputs](../../../core/libs/prx/libSceNpUniversalDataSystem/src/NpUniversalDataSystem.hpp) (libSceNpUniversalDataSystem) - `EventPropertyArraySetString`, `EventPropertyArraySetBinary`, `EventPropertyObjectSet*` (`key`, string `value`, binary `value`), `IntCreateRecordData` (`recordType`), `IntRecordArraySetString`, `IntRecordArraySetBinary` and `IntRecordObjectSet*` (`key`, string `value`, binary `value`) copy guest strings and binary buffers through `CopyGuestString_nid_no_patch` and chunked `GuestCopyIn_nid_no_patch` under `ErrnoGuard` and raise `GuestFault_nid_no_patch` on unreadable or guard-page-crossing pointers instead of crashing the host; strings are bounded at 1 MiB. `CreateEvent` validates non-null `prop` through the live object registry and returns `0x80553119` (`NULL_OBJECT`) for unknown handles. Console behavior on unreadable string/binary inputs is not measured.
