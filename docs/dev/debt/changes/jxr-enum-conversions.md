# libSceJxr

## add Functional

- [PKFormatConverter_EnumConversions](../../../core/libs/prx/libSceJxr/src/GlueHelpers.cpp) is not measured on a PS5: its prototype and conversion-table enumeration follow pinned jxrlib [JXRGluePFC.c](https://github.com/4creators/jxrlib/blob/f7521879862b9085318e814c6157490dd9dbbdb4/jxrgluelib/JXRGluePFC.c#L2259-L2284) and [JXRGlue.h](https://github.com/4creators/jxrlib/blob/f7521879862b9085318e814c6157490dd9dbbdb4/jxrgluelib/JXRGlue.h#L627-L629). Returned target GUID pointers resolve to the module's exported `GUID_PKPixelFormat*` globals (`GUID_PKPixelFormatDontCare` with -108 when out of range). Null or invalid guest pointers throw `std::invalid_argument`. Closes when: console ABI and table entries are verified by measurement or disassembly.
