# libkernel

## change [sceKernelGetAppInfo]

- [sceKernelGetAppInfo](../../../core/libs/prx/libkernel/System/src/Process.cpp) (libkernel) - AnyPS5 represents only the caller. Other nonzero pids return `SCE_KERNEL_ERROR_ESRCH` (0x80020003), guest errno 3, with no output, as in `sceKernelGetAppCategoryType`. A PS5 payload (kernel 12.70, software reported as 13.09) saw ESRCH for its pid + 1 and a record for live pid 1. Negative ids and missing pid with null output are unmeasured. For self we use app id 1 from libSceSystemService and the title ID at 0x10, both zero in that payload. Byte 0x1e was 5 there and is zero here. The 0x58 size is from that SDK v0.44 payload alone and could overrun a smaller record. Pid 0 gets its observed all-zero record except the common 0xffffffff marker at 0x50. Its identity and in-game result are unknown. Unwritable output for self or 0 returns EFAULT preserving errno as a host fallback.
