# libkernel

## add Functional

- [O_SHLOCK and O_EXLOCK in open](../../../core/libs/prx/libkernel/File/src/Open.cpp) (libkernel) - Darwin uses native BSD locking open flags for host files. On Linux and Windows separate open, lock and truncate steps can expose the descriptor to other guest threads before completion. There a locked `O_RDONLY | O_TRUNC` open skips reopening when `fstat` reports size 0 after locking, and truncates non-empty regular files via `/proc/self/fd` or a writable reopen, so a non-empty read-only file fails with `EACCES` only then. The random device (`/dev/random`, `/dev/urandom`) and app0.zar files/directories lock in a process table, as FreeBSD's `vop_stdadvlock` would. Reference order: FreeBSD 11.4's [`vn_open_vnode`](https://github.com/freebsd/freebsd-src/blob/releng/11.4/sys/kern/vfs_vnops.c) and [`kern_openat`](https://github.com/freebsd/freebsd-src/blob/releng/11.4/sys/kern/vfs_syscalls.c). Console behavior is unmeasured.
