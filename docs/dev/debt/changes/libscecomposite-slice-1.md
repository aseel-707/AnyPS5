# libSceComposite

## add Functional

- [Slice 1 compositor lifecycle, memory region, canvas handle, command buffer and resolution exports](../../../core/libs/prx/libSceComposite/Export.cpp) (libSceComposite) - host-side state model not measured on a PS5 console: `sceCompositorInit`/`Quit`, system/video/dmem getters, fixed-lifetime `0x400`-byte dummy buffer, canvas handle builders and guest-arena-checked field mutators, command buffer lock/release/remained queue (256-slot capacity), and guest-arena-checked render target resolution / 4K getters use facility `0x80d400xx` error codes. Signatures, exact error codes, command-buffer capacity, handle bit layout beyond `0xff00`, and IPC semantics with the console compositor daemon are unverified. [GuestCompositorSlice1.cpp](../../../core/libs/tests/GuestCompositorSlice1.cpp) pins this behaviour. Closes when: measured on a PS5
