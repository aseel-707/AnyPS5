# libSceFreeTypeOl

## remove `FT_Done_Memory`

## change `FT_Get_Module_Interface`

- [`FT_Get_Module_Interface`](../../../core/libs/prx/libSceFreeTypeOl/ModuleWrappers.cpp) (`5NYsP564wwY`) - returns `nullptr` for null/missing/null-interface modules and faults on invalid guest pointers, but throws `NotImplemented_nid_no_patch` when a module exposes a non-null native host function-pointer table (such as `sfnt`, `psaux`, `pshinter`, `psnames`, `autofitter`). Closes when: guest-callable module interface trampolines are bridged.
