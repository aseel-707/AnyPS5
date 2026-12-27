# libSceAgcDriver

## add Functional

- [Digest equality for depth plane baselines](../../../core/libs/prx/libSceAgcDriver/Graphics/src/DepthSurface.cpp) (libSceAgcDriver) - the guest bytes a depth plane tracked in 64 KiB blocks was last in sync with are kept as one 64-bit digest per 4 KiB page. A CPU write that leaves the same digest is not seen, so its depth is not reloaded. Closes when: the comparison can confirm byte-for-byte equality without a copy of the plane
