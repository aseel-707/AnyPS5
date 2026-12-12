# libSceNKWebKitRequirements

## add Functional

- [WPE loader](../../../core/libs/prx/libSceNKWebKitRequirements/Wpe.cpp) - `wpe_loader_init` and `wpe_loader_get_loaded_implementation_library_name` follow the dynamic loader contract of [libwpe 1.14.0](https://github.com/WebPlatformForEmbedded/libwpe/blob/b90a8396864c9824a43838a5879f6ab01420c69e/src/loader.c#L100-L139) through `libkernel`'s `dlopen`/`dlsym` (`RTLD_NOW`), preserving `errno` across guest reads and loader calls. Unlike upstream `abort()` on null, `wpe_loader_init` calls `GuestFault_nid_no_patch` on null or unreadable `implLibraryName`; `wpe_pasteboard_get_singleton` queries `_wpe_pasteboard_interface` from an initialized backend and falls back to the generic pasteboard when uninitialized or absent. Console ABI, backend library naming and failure behavior are unverified. Closes when: compared with the console.
