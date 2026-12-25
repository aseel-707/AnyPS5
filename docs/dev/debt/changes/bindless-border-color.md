# libSceAgcDriver

## add Functional

- [Border colors through the bindless heap](../../../core/libs/prx/libSceAgcDriver/Graphics/src/TextureService.cpp) (libSceAgcDriver) - with `APS5_BINDLESS_IMAGES` a sampler that reads the border color table gets the color its table held when the draw or dispatch was recorded, but the heap keeps one color per table entry, because the key a shader builds does not name the table. While unfinished GPU work uses two colors for one entry, from a rewritten table or from the graphics and compute tables, every sampler that reads the entry faults on selection. The table is read as the CPU sees it: a color the GPU wrote and the driver has not stored back is not waited for. An S# that only a pointer-keyed table reaches is not known when the work is recorded, so it faults, or, when another sampler reads the same entry, gets the color that sampler reads.
