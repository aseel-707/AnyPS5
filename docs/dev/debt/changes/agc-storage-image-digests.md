# libSceAgcDriver

## add Functional

- [Digest equality for storage image baselines](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver) - the guest bytes a storage image tracked in 64 KiB units was last in sync with are kept as one 64-bit digest per 4 KiB page. A CPU write outside the write watch that leaves the same digest is not seen, so the image is not reloaded there and its next store overwrites the write. Closes when: the comparison can confirm byte-for-byte equality without a copy of the image
