# relinker

## change On Windows output, macOS output, and Linux output with `--lazy-binding`, a `PT_SCE_RELRO` range stays writable

- On Windows output, a `PT_SCE_RELRO` range stays writable after relocation: the [Windows](../../../core/relinker/elfpatcher/src/windows/WindowsEntryStubBuilder.cpp) entry stub has no equivalent of `PT_GNU_RELRO`. Linux output gets `PT_GNU_RELRO`, and [macOS](../../../core/relinker/elfpatcher/src/macos/MacOsImage.cpp) output calls `mprotect` after dyld fixups and import tracing. Matching that on Windows needs a `VirtualProtect` call added to the entry stub after relocations finish (follow-up).
