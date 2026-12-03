# libcairo

## change [Callable exports]

- [Callable exports](../../../core/libs/prx/libcairo/include/InventoryExports.hpp) - The remaining callable NIDs match the [public 3.20 catalogue](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libcairo.c) and [selected export metadata](https://gist.github.com/kyon-eth/a0bb48f2b3070a5eac8a638810f195f2/a3838ac54ebcc0bbfeb3cc46002a9a2dcce4dbdc) from two version-labelled images (SHA-256 `ec2158e0c5875316d200037d7f4bc48861626451752523f6930d687307c75ef8`). The labels are not authenticated. Prototypes and behavior of these remaining declarations are unverified; they still throw through `NotImplemented_nid_no_patch`.

## change [SurfacePattern.cpp]

- [SurfacePattern.cpp](../../../core/libs/prx/libcairo/SurfacePattern.cpp) - console behaviour of `cairo_pattern_create_for_surface`, `cairo_set_source` and `cairo_mask` is unmeasured. They forward to the bundled Cairo 1.18.0: a null or failed surface gives a pattern in that error, and a null or failed pattern puts the context in that error and draws nothing; a null context reaches Cairo unchanged. Sony's `CAIRO_STATUS_NULL_SURFACE_IMAGE` patch changes only the span renderer for a solid mask. Whether `cairo_mask` reaches it through a linear or radial pattern from [Pattern.cpp](../../../core/libs/prx/libcairo/Pattern.cpp) that Cairo reduces to one colour is untested.

## change `cairo_in_stroke` return 0

- [Surface.cpp](../../../core/libs/prx/libcairo/Surface.cpp) and [Context.cpp](../../../core/libs/prx/libcairo/Context.cpp) - Cairo dereferences these null pointers, and console behaviour is unmeasured. A null surface makes `cairo_surface_status` return `CAIRO_STATUS_NULL_POINTER`, and a null context makes `cairo_path_extents`, `cairo_fill_extents`, `cairo_stroke_extents` and `cairo_clip_extents` store zeros and `cairo_in_stroke` and `cairo_in_fill` return 0, as Cairo answers for an object in error. A null surface in `cairo_surface_create_similar` or `cairo_surface_create_for_rectangle`, and null dashes with a positive count in `cairo_set_dash`, throw through `NotImplemented_nid_no_patch`, because Cairo has no error object to return for them. Every other null handle, key or callback reaches Cairo unchanged.

## change implements `cairo_set_source_rgb`

- [Context.cpp](../../../core/libs/prx/libcairo/Context.cpp) implements `cairo_set_source_rgb`, `cairo_set_source_rgba`, `cairo_set_source_surface`, `cairo_paint`, `cairo_paint_with_alpha`, `cairo_fill`, `cairo_fill_preserve`, `cairo_fill_extents`, `cairo_stroke`, `cairo_stroke_preserve`, `cairo_stroke_extents`, `cairo_in_stroke`, `cairo_in_fill`, `cairo_arc`, `cairo_arc_negative`, `cairo_clip`, `cairo_clip_extents`, `cairo_push_group` and `cairo_pop_group_to_source` by forwarding to Cairo 1.18.0. Pixels come from this build's pixman, so antialiased edges may differ from the console if its pixman differs. Tested with Linux sanitizers; unverified on a console.

## remove `2w5H3b3yPqw`

## remove `6qRL52tLOII`

## remove `Ax867+0HUgA`

## remove `K62jNcRGQdY`

## remove `R0TePTSHd2k`

## remove `akimK5gpdho`

## remove `eZpt6dzI9oo`

## remove `fDNhBmmwSNs`

## remove `gsqESe70WD0`

## remove `uYFjM3ReDRQ`

## remove `xXWrbaaPNNg`

## add Functional

- [Pattern.cpp](../../../core/libs/prx/libcairo/Pattern.cpp) - console behaviour of `cairo_pattern_create_linear`, `cairo_pattern_create_radial`, `cairo_pattern_reference`, `cairo_pattern_destroy`, `cairo_pattern_add_color_stop_rgba`, `cairo_pattern_set_matrix`, `cairo_pattern_set_extend` and `cairo_pattern_set_filter` is unmeasured. They forward to the bundled Cairo 1.18.0, so a null pattern reaches Cairo unchanged and extend and filter values are stored without validation, as Cairo does. `cairo_pattern_set_matrix` copies the guest matrix first and throws through `NotImplemented_nid_no_patch` when it cannot be read.
