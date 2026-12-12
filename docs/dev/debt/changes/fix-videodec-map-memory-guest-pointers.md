# libSceVideodec

## change [sceVideodecMapMemory]

- [sceVideodecMapMemory](../../../core/libs/prx/libSceVideodec/Export.cpp) (libSceVideodec) - validates `ctrl` and `memory` (sizes `0x20`, `0x28`, `0x48` and zero flags at `+0x20` for the larger layouts) following firmware 13.42's `libSceVideodec.sprx` (read from disassembly, not run on a console), verifies the live decoder handle under its lock, records the memory block descriptor on the decoder, and returns 0 without passing the memory to FFmpeg (as `libSceVideodec2` ignores decoder memory). A truncated `memory` descriptor that passes the header and flag checks but cannot be read in full (`0x20`, `0x28`, or `0x48` bytes) faults via `GuestFault_nid_no_patch`. The `printf` line on failed checks is not reproduced, unreadable `ctrl` or initial `memory` header/flag pointers return `VideodecErrorArgumentPointer`, and underlying console mapping failures are not modelled.

## change [sceVideodec pointer safety]

- [sceVideodec pointer safety](../../../core/libs/prx/libSceVideodec/Export.cpp) (libSceVideodec) - `sceVideodecCreateDecoder`, `sceVideodecDecode`, `sceVideodecDeleteDecoder`, `sceVideodecFlush`, `sceVideodecMapMemory`, `sceVideodecReset`, and `sceVideodecQueryResourceInfo` validate caller input and output pointers using `GuestCopyIn_nid_no_patch` and `GuestCopyOut_nid_no_patch`, returning `VideodecErrorArgumentPointer` or `VideodecErrorFrameBufferPointer` on invalid or unwritable memory rather than causing host access violations. What the console returns for an unreadable or unwritable pointer is not measured; these functions return the pointer errors instead.
