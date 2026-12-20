# libkernel

## change [sceKernelAddReadEvent and sceKernelAddWriteEvent on pipes]

- [sceKernelAddReadEvent and sceKernelAddWriteEvent on pipes](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel) take the read end and the write end of a pipe as `kevent` does, with `EV_EOF` once the other end closes, `EPIPE` for a new write event added after the read end closed, and `size` ignored. Other open unsupported descriptors return `SCE_KERNEL_ERROR_EINVAL` (or `SCE_KERNEL_ERROR_EBADF` when `eq` is invalid).

## change [sceKernelAddReadEvent and sceKernelAddWriteEvent on regular files]

- [sceKernelAddReadEvent and sceKernelAddWriteEvent on regular files](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel) ignore `size` (matching FreeBSD 11.4 `filt_vfsread`/`filt_vfswrite`) and poll every millisecond, so a write through another descriptor shows up to 1 ms late and seeking back can re-fire a read event. Directories and other unsupported vnode types return `SCE_KERNEL_ERROR_EINVAL`.
