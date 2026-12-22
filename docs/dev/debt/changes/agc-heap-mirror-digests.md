# libSceAgcDriver

## add Functional

- [Digest equality for heap mirror blocks](../../../core/libs/prx/libSceAgcDriver/Graphics/src/ResidentMirror.cpp) (libSceAgcDriver) - the bytes a resident heap mirror last uploaded are kept as one 64-bit digest per 4 KiB page. A CPU write that changes a page and leaves the same digest is not uploaded, so the GPU reads the older bytes there until the page changes again. Closes when: the comparison can confirm byte-for-byte equality without a copy of the block
