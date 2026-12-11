# relinker

## change On Windows output, macOS output, and Linux output with `--lazy-binding`, a `PT_SCE_RELRO` range stays writable

- On Windows output and macOS output, a `PT_SCE_RELRO` range stays writable after relocation: the [Windows](../../../core/relinker/elfpatcher/src/windows/WindowsEntryStubBuilder.cpp) and [macOS](../../../core/relinker/elfpatcher/src/macos/MacOsImage.cpp) entry stubs have no equivalent of `PT_GNU_RELRO`. Only Linux output gets `PT_GNU_RELRO`. Matching that on Windows and macOS needs a `VirtualProtect`/`mprotect` call added to the entry stub after relocations finish (follow-up).
