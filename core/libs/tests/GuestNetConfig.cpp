#include "prx/libSceNet/include/Net.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {

void Require(bool value) {
    if (!value) std::abort();
}

constexpr int kErrorBase = static_cast<int>(0x80410100u);
constexpr int kEfault = 14;
constexpr int kEinval = 22;
constexpr int kEaddrnotavail = 49;
constexpr int kEnotinit = 200;
constexpr int kNoRoute = static_cast<int>(0x8041130Cu);
constexpr int kInvalidAddress = static_cast<int>(0x8041130Eu);
constexpr std::uint32_t kAnyInterface = 0xFFFFFFFFu;

bool Failed(int result, int error) {
    return result == (kErrorBase | error) && *sceNetErrnoLoc() == error;
}

std::uint32_t Ipv4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    const std::uint8_t bytes[4] = {a, b, c, d};
    std::uint32_t value = 0;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

NetIpv6Address Ipv6(std::uint8_t prefix0, std::uint8_t prefix1, std::uint8_t tail) {
    NetIpv6Address addr{};
    addr.bytes[0] = prefix0;
    addr.bytes[1] = prefix1;
    addr.bytes[15] = tail;
    return addr;
}

void CheckFlagsAndMtu() {
    std::uint32_t flags = 0;
    Require(sceNetConfigGetIfFlags(0, &flags) == 0 && flags == 0x8049u);
    Require(sceNetConfigGetIfFlags(1, &flags) == 0 && (flags & 0x1u) != 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0);
    Require(sceNetConfigGetIfFlags(10, &flags) == -1);
    Require(sceNetConfigGetIfFlags(0, nullptr) == kInvalidAddress);
    Require(sceNetConfigGetIfFlags(0, reinterpret_cast<std::uint32_t*>(0x10)) == kInvalidAddress);

    Require(sceNetConfigSetIfFlags(2, 0x42u) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0x42u);
    Require(sceNetConfigUpInterfaceWithFlags(2, 0x8000u) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0x8043u);
    Require(sceNetConfigUnsetIfFlags(2, 0x40u) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0x8003u);
    Require(sceNetConfigDownInterface(2) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0x8002u);
    Require(sceNetConfigUpInterface(2) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && flags == 0x8003u);

    Require(sceNetConfigSetIfFlags(10, 1u) == -1);
    Require(sceNetConfigUnsetIfFlags(10, 1u) == -1);
    Require(sceNetConfigUpInterfaceWithFlags(10, 1u) == -1);
    Require(sceNetConfigUpInterface(-1) == -1);
    Require(sceNetConfigDownInterface(-1) == -1);
    Require(sceNetConfigUpInterface(10) == -1);
    Require(sceNetConfigDownInterface(10) == -1);

    Require(sceNetConfigSetIfmtu(10, 1500) == -1);
    Require(Failed(sceNetConfigSetIfmtu(1, 0), kEinval));
    Require(Failed(sceNetConfigSetIfmtu(1, -5), kEinval));
    Require(Failed(sceNetConfigSetIfmtu(1, 70000), kEinval));
    Require(sceNetConfigSetIfmtu(0, 9000) == 0);
    Require(sceNetConfigSetIfmtu(1, 1400) == 0);

    std::array<NetInterfaceInfo, 4> ifList{};
    const int listed = sceNetGetIfList(-1, ifList.data(), static_cast<std::uint32_t>(ifList.size()));
    Require(listed >= 1);
    bool foundLo = false;
    for (int i = 0; i < listed; ++i) {
        if (std::strcmp(ifList[i].name, "lo0") == 0) {
            foundLo = true;
            Require(ifList[i].mtu == 9000);
        }
        if (std::strcmp(ifList[i].name, "eth0") == 0) {
            Require(ifList[i].mtu == 1400);
        }
    }
    Require(foundLo);
}

void CheckIpv4Addresses() {
    std::array<NetIpv4InterfaceAddress, 2> out{};
    Require(sceNetConfigGetIfaddr(0, out.data(), 2) == 1);
    Require(out[0].address == Ipv4(127, 0, 0, 1));
    Require(out[0].netmask == Ipv4(255, 0, 0, 0));

    Require(sceNetConfigGetIfaddr(-1, out.data(), 2) == -1);
    Require(sceNetConfigGetIfaddr(10, out.data(), 2) == -1);
    Require(Failed(sceNetConfigGetIfaddr(0, nullptr, 1), kEinval));
    Require(Failed(sceNetConfigGetIfaddr(0, out.data(), -1), kEinval));
    Require(Failed(sceNetConfigGetIfaddr(0, reinterpret_cast<NetIpv4InterfaceAddress*>(0x10), 1), kEfault));

    const std::uint32_t addr1 = Ipv4(10, 0, 0, 2);
    const std::uint32_t mask1 = Ipv4(255, 255, 255, 0);
    const std::uint32_t bcast1 = Ipv4(10, 0, 0, 255);
    const std::uint32_t addr2 = Ipv4(10, 0, 1, 2);
    const std::uint32_t mask2 = Ipv4(255, 255, 0, 0);

    Require(sceNetConfigSetIfaddr(-1, &addr1, &bcast1, &mask1) == -1);
    Require(sceNetConfigSetIfaddr(10, &addr1, &bcast1, &mask1) == -1);
    Require(Failed(sceNetConfigSetIfaddr(1, nullptr, &bcast1, &mask1), kEinval));
    Require(Failed(sceNetConfigSetIfaddr(1, reinterpret_cast<const std::uint32_t*>(0x10), &bcast1, &mask1), kEfault));
    Require(Failed(sceNetConfigSetIfaddr(1, &addr1, reinterpret_cast<const std::uint32_t*>(0x10), &mask1), kEfault));
    Require(Failed(sceNetConfigSetIfaddr(1, &addr1, &bcast1, reinterpret_cast<const std::uint32_t*>(0x10)), kEfault));

    errno = 55;
    Require(sceNetConfigSetIfaddr(1, &addr1, &bcast1, &mask1) == 0 && errno == 55);
    Require(sceNetConfigAddIfaddr(1, &addr2, nullptr, &mask2) == 0);
    Require(sceNetConfigGetIfaddr(1, nullptr, 0) == 2);
    Require(sceNetConfigGetIfaddr(1, out.data(), 2) == 2);
    Require(out[0].address == addr1 && out[0].broadcast == bcast1 && out[0].netmask == mask1);
    Require(out[1].address == addr2 && out[1].broadcast == Ipv4(10, 0, 255, 255) && out[1].netmask == mask2);

    Require(sceNetConfigDelIfaddr(-1) == -1);
    Require(sceNetConfigDelIfaddr(10) == -1);
    Require(sceNetConfigDelIfaddr(1) == 0);
    Require(sceNetConfigGetIfaddr(1, out.data(), 2) == 0);
}

void CheckIpv4RoutesAndMroutes() {
    const std::uint32_t gw1 = Ipv4(192, 168, 1, 1);
    const std::uint32_t gw2 = Ipv4(192, 168, 2, 1);
    std::uint32_t outGw = 0;

    Require(Failed(sceNetConfigSetDefaultRoute(nullptr), kEinval));
    Require(Failed(sceNetConfigSetDefaultRoute(reinterpret_cast<const std::uint32_t*>(0x10)), kEfault));
    Require(Failed(sceNetConfigSetDefaultRouteDev(nullptr), kEinval));
    Require(Failed(sceNetConfigSetDefaultRouteDev(reinterpret_cast<const std::uint32_t*>(0x10)), kEfault));

    Require(sceNetConfigSetDefaultRoute(&gw1) == 0);
    Require(sceNetConfigGetDefaultRoute(&outGw) == 1 && outGw == gw1);
    Require(sceNetConfigSetDefaultRouteDev(&gw2) == 0);
    Require(sceNetConfigGetDefaultRoute(&outGw) == 1 && outGw == gw1);
    Require(sceNetConfigDelDefaultRoute() == 0);
    Require(sceNetConfigGetDefaultRoute(&outGw) == 1 && outGw == gw2);
    Require(sceNetConfigDelDefaultRouteDev() == 0);
    Require(sceNetConfigGetDefaultRoute(&outGw) == kNoRoute);

    const std::uint32_t dst1 = Ipv4(10, 20, 0, 0);
    const std::uint32_t mask1 = Ipv4(255, 255, 0, 0);
    const std::uint32_t dst2 = Ipv4(172, 16, 0, 1);

    Require(Failed(sceNetConfigAddRoute(nullptr, &gw1, &mask1, 0), kEinval));
    Require(Failed(sceNetConfigAddRoute(&dst1, nullptr, &mask1, 0), kEinval));
    Require(Failed(sceNetConfigAddRoute(&dst1, &gw1, nullptr, 0), kEinval));
    Require(Failed(sceNetConfigAddRoute(reinterpret_cast<const std::uint32_t*>(0x10), &gw1, &mask1, 0), kEfault));
    Require(sceNetConfigAddRouteWithInterface(-1, &dst1, &gw1, &mask1, 0) == -1);
    Require(sceNetConfigAddRouteWithInterface(10, &dst1, &gw1, &mask1, 0) == -1);

    Require(sceNetConfigAddRoute(&dst1, &gw1, &mask1, 0) == 0);
    Require(sceNetConfigAddRouteWithInterface(1, &dst2, &gw2, nullptr, 1) == 0);
    Require(Failed(sceNetConfigDelRoute(nullptr, &gw1, &mask1), kEinval));
    Require(Failed(sceNetConfigDelRoute(reinterpret_cast<const std::uint32_t*>(0x10), &gw1, &mask1), kEfault));
    Require(sceNetConfigDelRoute(&dst1, &gw1, &mask1) == 0);
    Require(sceNetConfigDelRoute(&dst1, &gw1, &mask1) == kNoRoute);

    Require(sceNetConfigFlushRoute(10) == -1);
    Require(sceNetConfigFlushRoute(1) == 0);
    Require(sceNetConfigDelRoute(&dst2, &gw2, nullptr) == kNoRoute);

    Require(sceNetConfigAddRoute(&dst1, &gw1, &mask1, 0) == 0);
    Require(sceNetConfigSetDefaultRoute(&gw1) == 0);
    Require(sceNetConfigFlushRoute(kAnyInterface) == 0);
    Require(sceNetConfigDelRoute(&dst1, &gw1, &mask1) == kNoRoute);
    Require(sceNetConfigGetDefaultRoute(&outGw) == kNoRoute);

    const std::uint32_t mcast = Ipv4(224, 0, 0, 251);
    Require(Failed(sceNetConfigAddMRoute(nullptr), kEinval));
    Require(Failed(sceNetConfigAddMRoute(reinterpret_cast<const std::uint32_t*>(0x10)), kEfault));
    Require(Failed(sceNetConfigDelMRoute(nullptr), kEinval));
    Require(Failed(sceNetConfigDelMRoute(reinterpret_cast<const std::uint32_t*>(0x10)), kEfault));
    Require(sceNetConfigDelMRoute(&mcast) == kNoRoute);
    Require(sceNetConfigAddMRoute(&mcast) == 0);
    Require(sceNetConfigAddMRoute(&mcast) == 0);
    Require(sceNetConfigDelMRoute(&mcast) == 0);
    Require(sceNetConfigDelMRoute(&mcast) == kNoRoute);
}

void CheckIpv6AddressesAndRoutes() {
    std::array<NetIpv6InterfaceAddress, 4> out{};
    Require(sceNetConfigGetIfaddr6(0, out.data(), 4) == 1);
    Require(out[0].address.bytes[15] == 1 && out[0].prefixLength == 128);

    Require(sceNetConfigGetIfaddr6(-1, out.data(), 4) == -1);
    Require(sceNetConfigGetIfaddr6(10, out.data(), 4) == -1);
    Require(Failed(sceNetConfigGetIfaddr6(0, nullptr, 1), kEinval));
    Require(Failed(sceNetConfigGetIfaddr6(0, reinterpret_cast<NetIpv6InterfaceAddress*>(0x10), 1), kEfault));

    Require(sceNetConfigSetIfLinkLocalAddr6(10) == -1);
    Require(sceNetConfigSetIfLinkLocalAddr6(1) == 0);
    Require(sceNetConfigGetIfaddr6(1, out.data(), 4) == 1);
    Require(out[0].address.bytes[0] == 0xFE && out[0].address.bytes[1] == 0x80 && out[0].prefixLength == 64);

    const NetIpv6Address a1 = Ipv6(0x20, 0x01, 0x01);
    const NetIpv6Address a2 = Ipv6(0x20, 0x01, 0x02);
    const NetIpv6Address a3 = Ipv6(0xFD, 0x00, 0x03);

    Require(sceNetConfigSetIfaddr6(-1, &a1, 64) == -1);
    Require(Failed(sceNetConfigSetIfaddr6(1, nullptr, 64), kEinval));
    Require(Failed(sceNetConfigSetIfaddr6(1, &a1, 129), kEinval));
    Require(Failed(sceNetConfigSetIfaddr6(1, reinterpret_cast<const NetIpv6Address*>(0x10), 64), kEfault));

    Require(sceNetConfigSetIfaddr6(1, &a1, 64) == 0);
    Require(sceNetConfigAddIfaddr6(1, &a2, 64) == 0);
    Require(sceNetConfigGetIfaddr6(1, nullptr, 0) == 2);
    Require(sceNetConfigGetIfaddr6(1, out.data(), 4) == 2);
    Require(std::memcmp(out[0].address.bytes, a1.bytes, 16) == 0);
    Require(std::memcmp(out[1].address.bytes, a2.bytes, 16) == 0);

    Require(sceNetConfigSetIfaddr6WithFlags(1, &a3, 48, 0x10u) == 0);
    Require(sceNetConfigGetIfaddr6(1, out.data(), 4) == 1);
    Require(std::memcmp(out[0].address.bytes, a3.bytes, 16) == 0 && out[0].prefixLength == 48);

    Require(sceNetConfigDelIfaddr6(-1, &a3) == -1);
    Require(Failed(sceNetConfigDelIfaddr6(1, reinterpret_cast<const NetIpv6Address*>(0x10)), kEfault));
    Require(Failed(sceNetConfigDelIfaddr6(1, &a1), kEaddrnotavail));
    Require(sceNetConfigDelIfaddr6(1, &a3) == 0);
    Require(sceNetConfigGetIfaddr6(1, out.data(), 4) == 0);
    Require(sceNetConfigAddIfaddr6(1, &a1, 64) == 0);
    Require(sceNetConfigDelIfaddr6(1, nullptr) == 0);
    Require(sceNetConfigGetIfaddr6(1, out.data(), 4) == 0);

    NetIpv6Address outGw{};
    const NetIpv6Address gw6 = Ipv6(0xFE, 0x80, 0xFE);
    Require(sceNetConfigGetDefaultRoute6(&outGw) == kNoRoute);
    Require(sceNetConfigSetDefaultRoute6(-1, &gw6) == -1);
    Require(sceNetConfigSetDefaultRoute6(10, &gw6) == -1);
    Require(Failed(sceNetConfigSetDefaultRoute6(1, nullptr), kEinval));
    Require(Failed(sceNetConfigSetDefaultRoute6(1, reinterpret_cast<const NetIpv6Address*>(0x10)), kEfault));
    Require(sceNetConfigSetDefaultRoute6(1, &gw6) == 0);
    Require(Failed(sceNetConfigGetDefaultRoute6(nullptr), kEinval));
    Require(Failed(sceNetConfigGetDefaultRoute6(reinterpret_cast<NetIpv6Address*>(0x10)), kEfault));
    Require(sceNetConfigGetDefaultRoute6(&outGw) == 1);
    Require(std::memcmp(outGw.bytes, gw6.bytes, 16) == 0);
    Require(sceNetConfigFlushRoute6(1) == 0);
    Require(sceNetConfigGetDefaultRoute6(&outGw) == kNoRoute);

    Require(sceNetConfigSetDefaultRoute6(1, &gw6) == 0);
    Require(sceNetConfigDelDefaultRoute6() == 0);
    Require(sceNetConfigGetDefaultRoute6(&outGw) == kNoRoute);

    Require(Failed(sceNetConfigAddRoute6(nullptr, &gw6, 64), kEinval));
    Require(Failed(sceNetConfigAddRoute6(&a1, nullptr, 64), kEinval));
    Require(Failed(sceNetConfigAddRoute6(&a1, &gw6, 129), kEinval));
    Require(Failed(sceNetConfigAddRoute6(reinterpret_cast<const NetIpv6Address*>(0x10), &gw6, 64), kEfault));
    Require(sceNetConfigAddRoute6(&a1, &gw6, 64) == 0);
    Require(Failed(sceNetConfigDelRoute6(nullptr, 64), kEinval));
    Require(Failed(sceNetConfigDelRoute6(&a1, 129), kEinval));
    Require(Failed(sceNetConfigDelRoute6(reinterpret_cast<const NetIpv6Address*>(0x10), 64), kEfault));
    Require(sceNetConfigDelRoute6(&a1, 64) == 0);
    Require(sceNetConfigDelRoute6(&a1, 64) == kNoRoute);

    Require(sceNetConfigAddRoute6(&a2, &gw6, 64) == 0);
    Require(sceNetConfigFlushRoute6(10) == -1);
    Require(sceNetConfigFlushRoute6(kAnyInterface) == 0);
    Require(sceNetConfigDelRoute6(&a2, 64) == kNoRoute);
}

void CheckEtherLinkModeAndCleanup() {
    int mode = -1;
    Require(sceNetConfigEtherGetLinkMode(10, &mode) == -1);
    Require(Failed(sceNetConfigEtherGetLinkMode(1, nullptr), kEinval));
    Require(Failed(sceNetConfigEtherGetLinkMode(1, reinterpret_cast<int*>(0x10)), kEfault));
    Require(sceNetConfigEtherGetLinkMode(1, &mode) == 0 && mode == 0);

    Require(sceNetConfigEtherSetLinkMode(10, 1) == -1);
    Require(Failed(sceNetConfigEtherSetLinkMode(1, -1), kEinval));
    Require(sceNetConfigEtherSetLinkMode(1, 3) == 0);
    Require(sceNetConfigEtherGetLinkMode(1, &mode) == 0 && mode == 3);

    const std::uint32_t gw = Ipv4(10, 0, 0, 1);
    const NetIpv6Address gw6 = Ipv6(0xFE, 0x80, 0x01);
    Require(sceNetConfigSetDefaultRoute(&gw) == 0);
    Require(sceNetConfigSetDefaultRoute6(1, &gw6) == 0);
    Require(sceNetConfigUpInterface(2) == 0);

    Require(sceNetConfigCleanUpAllInterfaces() == 0);
    std::uint32_t flags = 0;
    Require(sceNetConfigGetIfFlags(0, &flags) == 0 && flags == 0x8049u);
    Require(sceNetConfigGetIfFlags(1, &flags) == 0 && (flags & 0x1u) == 0);
    Require(sceNetConfigGetIfFlags(2, &flags) == 0 && (flags & 0x1u) == 0);
    Require(sceNetConfigEtherGetLinkMode(1, &mode) == 0 && mode == 0);
    std::uint32_t outGw = 0;
    NetIpv6Address outGw6{};
    Require(sceNetConfigGetDefaultRoute(&outGw) == kNoRoute);
    Require(sceNetConfigGetDefaultRoute6(&outGw6) == kNoRoute);
    std::array<NetIpv4InterfaceAddress, 2> v4{};
    std::array<NetIpv6InterfaceAddress, 2> v6{};
    Require(sceNetConfigGetIfaddr(1, v4.data(), 2) == 0);
    Require(sceNetConfigGetIfaddr6(1, v6.data(), 2) == 0);
}

}

int main() {
    NetIpv6Address gw6{};
    Require(Failed(sceNetConfigGetDefaultRoute6(&gw6), kEnotinit));
    Require(sceNetInit_nid_postfix() == 0);
    CheckFlagsAndMtu();
    CheckIpv4Addresses();
    CheckIpv4RoutesAndMroutes();
    CheckIpv6AddressesAndRoutes();
    CheckEtherLinkModeAndCleanup();
    Require(sceNetTerm() == 0);
    return 0;
}
