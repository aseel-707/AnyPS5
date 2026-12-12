# libSceNKWebKit

## add Unknown function info

- [WebCore::SharedBuffer and SharedBufferDataView](../../../core/libs/prx/libSceNKWebKit/src/SharedBuffer.cpp) (libSceNKWebKit) - console ABI is unverified. The 48-byte `SharedBuffer`, 32-byte `DataSegment` (`ThreadSafeRefCounted` plus `Variant<Vector<char>, MappedFileData>`), and 16-byte `SharedBufferDataView` layouts follow pinned PS5 11.x [SharedBuffer.h](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WebCore/platform/SharedBuffer.h) and `SharedBuffer.cpp`. `Ref`/`RefPtr`/`SharedBufferDataView` returns use SysV AMD64 hidden `sret`. Null/unmapped guest pointers, out-of-range `getSomeData`/`SharedBufferDataView` positions, invalid segment variant tags, and `uint32_t` size overflows call `GuestFault_nid_no_patch`. `hintMemoryNotNeededSoon` is a no-op as on PlayStation. `tryCreateArrayBuffer` stays `NotImplemented_nid_no_patch` until `JSC::ArrayBuffer` is implemented. Closes when: compared with a console module.

## remove `_ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE`
## remove `_ZN7WebCore12SharedBufferC1Ev`
## remove `_ZN7WebCore12SharedBufferC2EON3WTF14FileSystemImpl14MappedFileDataE`
## remove `_ZN7WebCore12SharedBufferC2Ev`
## remove `_ZNK7WebCore12SharedBuffer4dataEv`
