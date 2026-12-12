# libSceNKWebKit

## add Functional

- [WebCore::PasteboardCustomData](../../../core/libs/prx/libSceNKWebKit/src/PasteboardCustomData.cpp) (libSceNKWebKit) - follows pinned WebKit [PasteboardCustomData.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f97/Source/WebCore/platform/PasteboardCustomData.cpp) (32-byte `Entry`, 24-byte `PasteboardCustomData`, 16-byte `Variant<String, Ref<SharedBuffer>>`, pinned with `static_assert`), not console-measured. Null, unreadable, unwritable or corrupt guest pointers/headers fault via `GuestFault_nid_no_patch`. `fromSharedBuffer` and `createSharedBuffer`, plus dropping the last reference to a `SharedBuffer` inside `Entry::platformData`, throw `NotImplemented_nid_no_patch` until `WebCore::SharedBuffer` is implemented.

## remove `_ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC1EOS1_`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC1Ev`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC2EOS1_`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_`
## remove `_ZN7WebCore20PasteboardCustomData5EntryC2Ev`
## remove `_ZN7WebCore20PasteboardCustomData5EntryaSEOS1_`
## remove `_ZN7WebCore20PasteboardCustomData5EntryaSERKS1_`
## remove `_ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE`
## remove `_ZN7WebCore20PasteboardCustomDataC1EOS0_`
## remove `_ZN7WebCore20PasteboardCustomDataC1ERKS0_`
## remove `_ZN7WebCore20PasteboardCustomDataC1Ev`
## remove `_ZN7WebCore20PasteboardCustomDataC2EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE`
## remove `_ZN7WebCore20PasteboardCustomDataC2EOS0_`
## remove `_ZN7WebCore20PasteboardCustomDataC2ERKS0_`
## remove `_ZN7WebCore20PasteboardCustomDataC2Ev`
## remove `_ZN7WebCore20PasteboardCustomDataD1Ev`
## remove `_ZN7WebCore20PasteboardCustomDataD2Ev`
## remove `_ZN7WebCore20PasteboardCustomDataaSERKS0_`
