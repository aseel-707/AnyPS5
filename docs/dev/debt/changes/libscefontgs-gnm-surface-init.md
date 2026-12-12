# libSceFontGs

## change [sceFontGraphicsGnmSurfaceInit]

- [sceFontGraphicsGnmSurfaceInit](../../../core/libs/prx/libSceFontGs/Export.cpp) (libSceFontGs) - Neo mode is not console-measured. The tiling guard for a macro tile over 1 KiB (0x266bc) returns `false` and is statically asserted unreachable for every accepted tile mode and element size. Only the paths SurfaceInit can reach are ported: one fragment, one mip level, depth 1, pitch 0, no flags, so helpers 0x22550 and 0x22910 and the fragment, mip, pitch and block-compressed tiling branches are left out. Its result was compared with the PS4 10.71 body (offset 0x41e0) and its DataFormat, `Texture::init`, tiling and base-address helpers; it matched that machine code run off-console on about 55 million base and Neo configurations, and the console's own function in base mode on the six test configurations.

## add Functional

- [sceFontGraphicsGnmSurfaceInit](../../../core/libs/prx/libSceFontGs/Export.cpp) (libSceFontGs) - returning `FontGsInvalidParameter` (`0x80460002`) when `config` is null or unreadable via `GuestCopyIn_nid_no_patch` or `surface` is unwritable via `GuestCopyOut_nid_no_patch` is a host-safety fallback preserving host errno; console behavior on unmapped pointers is not measured.
