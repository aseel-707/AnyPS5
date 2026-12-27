# libSceAgcDriver

## add Functional

- [Windows host import headroom](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp) (libSceAgcDriver) - The effect on private memory and copy fallback still needs a game run. With a separate host heap and a valid Vulkan budget, the automatic Windows limit can exceed the base in "Host import windows and budget" before an allocation failure. Growth uses the reported budget less other use and an eighth, bounded by half of RAM and RAM above 17,500 MiB. Once per second the driver limits additional pins and retire credit to the room below 17,500 MiB private, free RAM and free commit, keeping 1,024 MiB spare. Other allocations can consume that room between samples. The external guard remains necessary. A positive `APS5_HOST_IMPORT_MIB` or the presence of `APS5_NO_ADAPTIVE_HOST_IMPORT` keeps the previous policy.
