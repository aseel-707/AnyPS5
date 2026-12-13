# libSceFont

## change [Font graphics fill descriptors]

- [Font graphics fill descriptors](../../../core/libs/prx/libSceFont/src/Graphics.cpp): the region, fill-method, fill-plot and fill-rates initialisers and setters, and `sceFontSetGraphicsErrorCallback`, follow firmware 13.60 `libSceFont.sprx` (read from disassembly, not measured on a console): argument checks in the same order, error codes, tags and the bytes written. `sceFontGraphicsSetup*` and `sceFontGraphicsUpdate*` validate and record these descriptors on active frame resources, while `sceFontGraphicsRenderResource` still throws so exact GPU/rendering semantics of layout selectors, mapping values, region corner flags and fill effects remain unmeasured. The error codes `0x80460086` to `0x80460089` have no public names; the source names them after the argument they reject

## add Functional

- [Graphics frame, resource state, and device usage](../../../core/libs/prx/libSceFont/src/Graphics.cpp) (libSceFont) - `sceFontGraphicsBeginFrame`, `sceFontGraphicsEndFrame`, `sceFontGraphicsDrawingCancel`, `sceFontGraphicsDrawingFinish`, `sceFontGraphicsSetFramePolicy`, `sceFontGraphicsExchangeResource`, `sceFontGraphicsGetDeviceUsage`, and the `sceFontGraphicsSetup*` / `sceFontGraphicsUpdate*` families validate guest pointers and descriptors (`FontGraphicsRegion`, `FontGraphicsFillMethod`, `FontGraphicsFillPlot`, `FontGraphicsFillRates`, `FontGraphicsFill`), track per-frame resource state in a host registry with opaque monotonic handles, and report device pool usage. Exact console frame-policy semantics, GPU command emission, and inaccessible-pointer error precedence are not measured on a PS5. Closes when: measured on a PS5
