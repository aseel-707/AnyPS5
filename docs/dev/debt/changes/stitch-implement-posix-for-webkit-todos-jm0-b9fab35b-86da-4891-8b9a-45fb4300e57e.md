# libScePosixForWebKit

## add Functional

- [ttyname and ttyname_r (Windows)](../../../core/libs/prx/libScePosixForWebKit/Filesystem.cpp) (libScePosixForWebKit) - on Windows, `ttyname` and `ttyname_r` no longer throw `NotImplemented`: open guest sockets and non-console handles report `ENOTTY`, invalid descriptors report `EBADF`, unwritable output buffers report `EFAULT`, short buffers report `ERANGE`, and Win32 console handles report `CONOUT$` (`GetConsoleScreenBufferInfo`), `CONIN$` (`GetNumberOfConsoleInputEvents`), or `CON` as fallback. Console behavior on PS5 for terminal descriptors remains unverified.
