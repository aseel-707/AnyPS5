# libkernel

## change a read event on a listening socket, here and in `kevent`

- [sceKernelAddReadEvent and sceKernelAddWriteEvent](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel): a read event on a listening socket, here and in `kevent`, reports pending connections in `data` (`filt_solisten`): Linux TCP uses `TCP_INFO` `tcpi_unacked`, macOS uses host kqueue (which also counts connections in handshake), and Windows or non-TCP Linux listeners report 1. A write event reports send-buffer free space (`filt_sowrite`): Linux uses `SO_SNDBUF` minus `SIOCOUTQ` (includes packet overhead), macOS uses host kqueue, and Windows reports full `SO_SNDBUF`. A `size` above 1 sets a socket's low watermark (capped at `INT64_MAX`) on stream, datagram and seqpacket sockets and is replaced on re-add; datagram read marks compare against the next datagram size on Linux/macOS where FreeBSD counts all buffered bytes.
