# libpng16

## change [Callable exports]

- [Callable exports](../../../core/libs/prx/libpng16/Export.cpp) - 62 callable NIDs match the [public 3.20 catalogue](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libpng16.c) and the [selected export metadata](https://gist.github.com/kyon-eth/8ae846265340fb0a1076550d295b72c2/5e39bf8cde7fdaa2013824cbf39a1e5cc9461bb3) from an older `libpng16` image and a later `libSceVshPng` image (SHA-256 `c13b4dd457fed2a469118f148c842061c383addec7ed8c54d08e07f21f5fbb0b`). The later image has a different module and library identity; matching NIDs do not establish forwarding or equivalent behavior. The version labels are not authenticated. The 10 names left in the table have unverified prototypes and behavior and throw through `NotImplemented_nid_no_patch`; the other 52 are forwarded by [Core.cpp](../../../core/libs/prx/libpng16/Core.cpp).

## remove `Ce9OAueql30`

## remove `pgrAmiR9KXc`

## remove `d0FY5xvaA28`

## remove `WqDYv9bWc1E`

## remove `bF8-X1KRT+s`

## remove `joDkiMqALkM`

## remove `MIwCdFQOMJM`

## remove `1FDLh7g440s`

## remove `8VoOXhaFbp8`

## remove `THO0RsxD6hY`

## remove `ntw5MF+O8pg`

## remove `AWHt8gDYjEU`

## remove `nWwBEkoMtCE`

## remove `5BlrhmRn+ww`

## remove `zFwPB6djiUE`

## remove `0ztgt9yYb1s`

## remove `zo2La0t9A5E`

## remove `FTvuO6kEYc8`

## remove `amUx1Imsa9E`

## remove `bxAfmsH5wS4`

## remove `5ux94o4IbC0`

## remove `n+JGk7gk9gs`

## remove `b3DGdzmYGzE`

## remove `UcyA+RDgXHg`

## remove `0wc3eo2S-RE`

## remove `S+plqe4pVgs`

## remove `V5ojK9mvCJI`

## remove `N7gzoBpy+vc`

## remove `6-KDz3WqEAc`

## remove `4B9olYHnHnQ`

## remove `yI6EdumLZDY`

## remove `W0yjXro3i4E`

## remove `-4KVgXHGMdw`

## remove `3uKk4puCQoQ`

## remove `JmOLVFL6pEY`

## remove `4BuSoL+GHSE`

## remove `k6eJxKaYRro`

## remove `7RUwcMgn2J4`

## remove `68d4tUskfS0`

## remove `SSI2xRfgKJo`

## remove `a+Ns-FwjHwM`

## remove `-9BHlFnLjVg`

## remove `SexflgihwlY`

## remove `PosyHI1Qm2A`

## remove `CxxHgMg2FS0`

## remove `RnOtQ1-DQSs`

## remove `0YEXGwJHdY4`

## remove `NYQSe+APp8U`

## remove `djm5QUVG74A`

## remove `0teUd1yBOKg`

## remove `nleYBZY-BsY`

## remove `Bdn6SlO1+NQ`

## add Functional

- [libpng16 core exports](../../../core/libs/prx/libpng16/Core.cpp) forward 52 exports to the bundled libpng 1.6.59 with the [png.h](https://github.com/pnggroup/libpng/blob/cd952f49f95bb27154ae77dbb103032d95f6e580/png.h) prototypes. Console behavior and the console libpng version are not measured. Guest error, warning, read, write and flush callbacks run through host thunks. `png_set_longjmp_fn` still throws, so a libpng error whose guest error callback returns ends in the libpng `abort()`. `png_set_read_fn` and `png_set_write_fn` throw for a null read or write callback, and a flush with a null guest flush callback throws, because the libpng stdio defaults cannot use a guest `FILE`. Closes when: `png_set_longjmp_fn` and guest stdio streams are supported.
