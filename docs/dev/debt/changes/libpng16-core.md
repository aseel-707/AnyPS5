# libpng16

## change [Callable exports]

- [Callable exports](../../../core/libs/prx/libpng16/Export.cpp) - 62 callable NIDs match the [public 3.20 catalogue](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libpng16.c) and the [selected export metadata](https://gist.github.com/kyon-eth/8ae846265340fb0a1076550d295b72c2/5e39bf8cde7fdaa2013824cbf39a1e5cc9461bb3) from an older `libpng16` image and a later `libSceVshPng` image (SHA-256 `c13b4dd457fed2a469118f148c842061c383addec7ed8c54d08e07f21f5fbb0b`). The later image has a different module and library identity; matching NIDs do not establish forwarding or equivalent behavior. The version labels are not authenticated. The names in the table are matched by name hash; all 62 are forwarded by [Core.cpp](../../../core/libs/prx/libpng16/Core.cpp) with the bundled libpng prototypes.

## add Functional

- [libpng16 core exports](../../../core/libs/prx/libpng16/Core.cpp) forward all 62 named exports to the bundled libpng 1.6.59 with the [png.h](https://github.com/pnggroup/libpng/blob/cd952f49f95bb27154ae77dbb103032d95f6e580/png.h) prototypes. Guest error, warning, read, write, flush, longjmp, progressive, user chunk and user transform callbacks run through host thunks; a null read, write or flush callback uses the guest libc `FILE` stream, as the libpng stdio defaults do. The guest `jmp_buf` is the buffer libpng returns for the size the guest passes. Console behavior and the console libpng version are not measured. Closes when: measured on a PS5.
