# libc

## change [daemon]

- [daemon](../../../core/libs/prx/libc/src/Process.cpp) (libc) returns -1 with `EPERM` without changing directory or closing descriptors: background forking is unsupported in the sandbox, matching `setsid`. An application process is unmeasured. A [PS5 payload process](https://github.com/boykopovar/AnyPS5/issues/13271#issuecomment-6792156826) (firmware 13.590.001) forks, and all four `nochdir`/`noclose` combinations return 0 in a new session with SIGHUP default: cwd is `/` unless `nochdir` is set, and fds 0-2 point at `/dev/null` unless `noclose` is set. PPSA85300 imports it; VLC 3.0 calls it only with `--daemon` ([libvlc.c](https://github.com/videolan/vlc/blob/6de05adcbaf2e8b85fe86aad4169393098628119/src/libvlc.c#L190-L197)), which the title does not pass ([player.cc](https://github.com/ZiZc3/VLC/blob/f3253020a64368153233ede29183014c0b6c8979/src/player.cc#L960-L981))
