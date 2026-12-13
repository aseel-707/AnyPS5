# libSceGameUpdate

## change [sceGameUpdateCheckTitle]

- [sceGameUpdateCheckTitle](../../../core/libs/prx/libSceGameUpdate/Export.cpp) has an unverified signature and unimplemented check behaviour: valid arguments throw through `NotImplemented_nid_no_patch`. Only its name and NID `sGNKn-jXzHQ` are established by the [13.60 export inventory](https://github.com/xdCloudy/PS5-13.60-Function-Stub-Library/blob/bfec40deb4c47a17d7603ee2bc79aa6862c0c56b/data/firmware-13.60/libscegameupdate-16da6af946.jsonl); the four-argument signature, `titleId`/parameter validation, and unreadable-pointer fallback (`0x80412803`) are not measured on a console. Closes when: measured on a PS5
