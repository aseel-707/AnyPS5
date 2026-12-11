# libSceHidControl

## remove [sceHidControlSetRevokeList]

## add Functional

- [sceHidControlSetRevokeList](../../../core/libs/prx/libSceHidControl/Export.cpp) (libSceHidControl) - removed before firmware 13.42, so its console ioctl layout and entry width are unmeasured. It checks initialization, clears stored entries for `first` on `count == 0`, rejects null pointers, counts above `0x10000`, and unreadable buffers via `GuestReadable_nid_no_patch` and `GuestCopyIn_nid_no_patch` with `0x803b3001` (`ErrorInvalidArgument`) preserving `errno`, and stores up to 64 keyed lists in host memory without a `/dev/hid` device. Closes when: measured against a console firmware that exports `sceHidControlSetRevokeList`.
