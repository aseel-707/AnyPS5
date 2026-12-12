# libkernel

## change [sceKernelAddReadEvent and sceKernelAddWriteEvent on pipes]

- [sceKernelAddReadEvent and sceKernelAddWriteEvent on pipes](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel) take the read end and the write end of a pipe as `kevent` does, with `EV_EOF` once the other end closes, `EPIPE` for a new write event added after the read end closed, and `size` ignored. Other open unsupported descriptors return `SCE_KERNEL_ERROR_EINVAL` (or `SCE_KERNEL_ERROR_EBADF` when `eq` is invalid).

## change [sceKernelAddReadEvent and sceKernelAddWriteEvent on regular files]

- [sceKernelAddReadEvent and sceKernelAddWriteEvent on regular files](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel) ignore `size` (matching FreeBSD 11.4 `filt_vfsread`/`filt_vfswrite`) and poll every millisecond, so a write through another descriptor shows up to 1 ms late and seeking back can re-fire a read event. Directories and other unsupported vnode types return `SCE_KERNEL_ERROR_EINVAL`.

## change [cpuset, cpuset_getid, cpuset_setid]

- [cpuset, cpuset_getid, cpuset_setid](../../../core/libs/prx/libkernel/System/src/Cpuset.cpp) (libkernel) - console root IDs and inheritance are unverified; `CPU_WHICH_JAIL` returns `ESRCH` (matching `cpuset_getaffinity` and `cpuset_setaffinity`). CPU set allocation, assignment and queries follow FreeBSD 11.4 `kern_cpuset.c` (`cpuset` allocates from 2; `cpuset_setid` supports `CPU_WHICH_PID`; `cpuset_getid` supports `CPU_WHICH_PID`, `CPU_WHICH_TID` and `CPU_WHICH_CPUSET`). Output writes use `GuestCopyOut_nid_no_patch` (`EFAULT` on bad pointers), with level/which/id errors returned before copyout.

## change [SO_LINGER on macOS]

- [SO_LINGER on macOS](../../../core/libs/prx/libkernel/Socket/src/SocketOptions.cpp) (libkernel) - `setsockopt` and `sceNetSetsockopt` pass `SO_LINGER` through `SO_LINGER_SEC` directly; XNU stores linger time in a `short` of 1/100 s and returns `EDOM` above 327 seconds where FreeBSD 11.4 accepts up to 65535.
