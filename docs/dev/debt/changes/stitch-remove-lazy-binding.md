# relinker

## change [placed at `0x400000`]

- Converted Linux main executables are [placed at `0x400000`](../../../core/relinker/relinker/src/pipeline/Conversion.cpp) by default, as `ET_EXEC` without ASLR, not only with `--linux-fixed-base`: the console executable lies inside the 40-bit window that the title's own `sceLibcMspaceCreate` checks (#3043). Where the console loads an executable that does not require an address is not measured; `0x400000` is the base that executables reading their GOT through `app0/imports.txt` assume (#4013). The relinker refuses an image that spans 2 GiB or more, so the executable ends below the guest arena at `0x200000000`.

## change On Windows output, macOS output, and Linux output with `--lazy-binding`

- On Windows output and macOS output, a `PT_SCE_RELRO` range stays writable after relocation: the [Windows](../../../core/relinker/elfpatcher/src/windows/WindowsEntryStubBuilder.cpp) and [macOS](../../../core/relinker/elfpatcher/src/macos/MacOsImage.cpp) entry stubs have no equivalent of `PT_GNU_RELRO`. Only Linux output gets `PT_GNU_RELRO`. Matching that on Windows and macOS needs a `VirtualProtect`/`mprotect` call added to the entry stub after relocations finish (follow-up).
