# libSceAjmi

## remove | `sceAjmiInstanceExtend` |

## remove | `sceAjmiInstanceSwitch` |

## add Context and batch aliases

- Console behavior remains unverified for [sceAjmiInstanceExtend and sceAjmiInstanceSwitch](../../../core/libs/prx/libSceAjmi/Export.cpp), which forward to `sceAjmInstanceExtend` and `sceAjmInstanceSwitch` in `libSceAjm.native` and inherit their firmware 13.42 flag validation (`0x8093000C` on rejected flag combinations) and AJM driver `ioctl` throw ([known gaps](libSceAjm.native.md)). Tests compare invalid-flag returns and driver-request throws across named and NID-patched exports; no console execution is established.
