# libSceFont

## add Functional

- [Graphics frame, resource state, and device usage](../../../core/libs/prx/libSceFont/src/Graphics.cpp) (libSceFont) - `sceFontGraphicsBeginFrame`, `sceFontGraphicsEndFrame`, `sceFontGraphicsDrawingCancel`, `sceFontGraphicsDrawingFinish`, `sceFontGraphicsSetFramePolicy`, `sceFontGraphicsExchangeResource`, `sceFontGraphicsRenderResource`, `sceFontGraphicsGetDeviceUsage`, and the `sceFontGraphicsSetup*` / `sceFontGraphicsUpdate*` families validate guest pointers and descriptors (`FontGraphicsRegion`, `FontGraphicsFillMethod`, `FontGraphicsFillPlot`, `FontGraphicsFillRates`, `FontGraphicsFill`), track per-frame resource state in a host registry, and report device pool usage. Exact console frame-policy semantics, GPU command emission, and inaccessible-pointer error precedence are not measured on a PS5. Closes when: measured on a PS5
