# libSceNet

## change [sceNetConfigAddIfaddr]

- [sceNetConfigAddIfaddr](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - process-local IPv4 interface address table for SetIfaddr, AddIfaddr, DelIfaddr and GetIfaddr; `NetIpv4InterfaceAddress` uses the 16-byte `{address, broadcast, destination, netmask}` layout matching `NetInterfaceInfo`, unmeasured on console. GetRouteInfo and internal statistics remain unimplemented.

## change [sceNetConfigCleanUpAllInterfaces]

- [sceNetConfigCleanUpAllInterfaces](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - resets process-local interface flags, MTUs, IPv4/IPv6 addresses, routes, multicast routes, default routes and Ethernet link modes without modifying host OS interfaces; exact console side effects are unmeasured.

## change [sceNetConfigGetIfFlags]

- [sceNetConfigGetIfFlags](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - serves all 10 process-local interfaces (`0..9`), defaulting `lo0` (0) to `0x8049` and `eth0` (1) to `UP|BROADCAST|RUNNING|MULTICAST`, updated by `sceNetConfigSetIfFlags`, `UnsetIfFlags`, `UpInterface`, `UpInterfaceWithFlags` and `DownInterface`. Out-of-range IDs return -1 and null/unwritable pointers return `0x8041130E`; non-`lo0` values are unmeasured on console.

## add Functional

- [sceNetConfig IPv4/IPv6 routes, MTU and Ethernet link mode](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - `SetDefaultRoute`, `SetDefaultRouteDev`, `DelDefaultRoute`, `DelDefaultRouteDev`, `AddRoute`, `AddRouteWithInterface`, `DelRoute`, `FlushRoute`, `AddMRoute`, `DelMRoute`, `SetIfmtu`, IPv6 `SetIfLinkLocalAddr6`/`SetIfaddr6`/`SetIfaddr6WithFlags`/`AddIfaddr6`/`DelIfaddr6`/`GetIfaddr6`/`SetDefaultRoute6`/`DelDefaultRoute6`/`GetDefaultRoute6`/`AddRoute6`/`DelRoute6`/`FlushRoute6`, and `EtherGetLinkMode`/`EtherSetLinkMode` maintain process-local state without modifying host kernel routing or adapters; exact console error codes and defaults are unmeasured.
