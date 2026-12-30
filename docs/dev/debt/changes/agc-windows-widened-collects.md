# libSceAgcDriver

## change [Widened epoch collects on Windows]

- [Widened epoch collects on Windows](../../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) (libSceAgcDriver) - a collect within a collect epoch walks the whole 64 KiB blocks it needs, as on Linux, so the block's observation record serves the block's other ranges and other threads of the same or an earlier epoch. On Windows a single-pass walk that fits in the page buffer retries a refused widened range under the same mapping lock. The retry still checks the requested pages separately and records only fully covered blocks. Larger walks and two-pass mode retain separate calls.
