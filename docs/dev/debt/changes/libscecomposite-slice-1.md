# libSceComposite

## add Functional

- [Slice 1 compositor lifecycle, memory pools, canvas handles, command buffer and resolution exports](../../../core/libs/prx/libSceComposite/Export.cpp) (libSceComposite) - host-side state model not measured on a PS5 console: `sceCompositorInit`/`Quit`/`CheckCrash`, region/pool/secondary/permanent memory APIs, canvas handle builders/mutators, command buffer lock/reserve/flush/wait queue (256-slot capacity), and render target resolution/4K state use facility `0x80d400xx` error codes and host-allocated backing buffers. Signatures, exact error codes, command-buffer capacity, handle bit layout beyond `0xff00`, and IPC semantics with the console compositor daemon are unverified. [GuestCompositorSlice1.cpp](../../../core/libs/tests/GuestCompositorSlice1.cpp) pins this behaviour. Closes when: measured on a PS5
