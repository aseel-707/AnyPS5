# libSceFreeTypeOl

## remove `FT_Done_Memory`

## change Raster5 add/export/remove/support

- [Raster5 renderer module](../../../core/libs/prx/libSceFreeTypeOl/ModuleWrappers.cpp) (`wbyY8kfNfaI`, `6zDeyzjWz-8`, `SKUldaN3e2A`, `Tzm-z36UYKg`) - registers a distinct `raster5` renderer class backed by bundled `ft_raster1_renderer_class` (monochrome only; 5-level anti-aliasing was removed in FreeType 2.6). Whether PS5 `raster5` enables 5-level anti-aliasing is unmeasured. Closes when: measured on hardware.

## remove Smooth LCD and LCD vertical add/export/remove/support

## change `FT_Get_Module_Interface`

- [`FT_Get_Module_Interface`](../../../core/libs/prx/libSceFreeTypeOl/ModuleWrappers.cpp) (`5NYsP564wwY`) - returns `nullptr` for null/missing/null-interface modules and faults on invalid guest pointers, but throws `NotImplemented_nid_no_patch` when a module exposes a non-null native host function-pointer table (such as `sfnt`, `psaux`, `pshinter`, `psnames`, `autofitter`). Closes when: guest-callable module interface trampolines are bridged.

## add Functional

- [`sceFreeTypeOlCMapNew` and `sceFreeTypeOlCMapDone` guest fault reporting](../../../core/libs/prx/libSceFreeTypeOl/Charmap.cpp) (libSceFreeTypeOl) - invalid guest pointers, null callbacks, corrupt `face->internal`, or undersized `GuestCMapClass::size` report faults via `GuestFault_nid_no_patch` while `size > FT_Long::max` returns `FT_Err_Out_Of_Memory`. Closes when: measured on hardware.
