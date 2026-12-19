#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libwebrtc/include/NetworkManager.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/GuestErrno.hpp"

#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

int allocations = 0;
int frees = 0;

void* APS5_VABI TestAllocate(std::size_t size) { ++allocations; return std::malloc(size); }
void APS5_VABI TestFree(void* pointer) { ++frees; std::free(pointer); }
void* APS5_VABI TestCalloc(std::size_t count, std::size_t size) { ++allocations; return std::calloc(count, size); }
void* APS5_VABI TestReallocate(void* pointer, std::size_t size) { return std::realloc(pointer, size); }
void* APS5_VABI TestAlign(std::size_t, std::size_t size) { ++allocations; return std::malloc(size); }
void* APS5_VABI TestRealign(void* pointer, std::size_t size, std::size_t) { return std::realloc(pointer, size); }
int APS5_VABI TestPosixAlign(void** pointer, std::size_t, std::size_t size) {
    ++allocations;
    *pointer = std::malloc(size);
    return *pointer ? 0 : 12;
}

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "libwebrtc string result check failed at line %u\n", location.line());
    std::abort();
}

template<typename TAction> void RequireFault(TAction action, std::source_location location = std::source_location::current()) {
    try {
        action();
    } catch (const std::runtime_error& error) {
        Require(std::string_view(error.what()).find("faults on") != std::string_view::npos, location);
        return;
    }
    Require(false, location);
}

struct GuardedPages {
    unsigned char* base = nullptr;
    std::size_t pageSize = 4096;

    GuardedPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize ? static_cast<std::size_t>(info.dwPageSize) : 4096;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
        DWORD oldProtect = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_READONLY, &oldProtect) != 0);
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        pageSize = size > 0 ? static_cast<std::size_t>(size) : 4096;
        void* mapped = mmap(nullptr, pageSize * 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
        Require(mprotect(base + pageSize, pageSize, PROT_READ) == 0);
        Require(mprotect(base + pageSize * 2, pageSize, PROT_NONE) == 0);
#endif
    }

    ~GuardedPages() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 3);
#endif
    }

    void WriteReadOnly(std::size_t offset, const void* data, std::size_t size) const {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(ReadOnly(), pageSize, PAGE_READWRITE, &oldProtect) != 0);
        std::memcpy(ReadOnly() + offset, data, size);
        Require(VirtualProtect(ReadOnly(), pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(ReadOnly(), pageSize, PROT_READ | PROT_WRITE) == 0);
        std::memcpy(ReadOnly() + offset, data, size);
        Require(mprotect(ReadOnly(), pageSize, PROT_READ) == 0);
#endif
    }

    unsigned char* Writable() const { return base; }
    unsigned char* ReadOnly() const { return base + pageSize; }
    unsigned char* Guard() const { return base + pageSize * 2; }
};

void Release(WebRtcGuestString& string) {
    if (string.capacity > WebRtcGuestStringInlineCapacity)
        GuestStringStorage::Deallocate(string.pointer, string.capacity + 1);
    std::memset(&string, 0x5C, sizeof(string));
}

WebRtcGuestString Blank() {
    WebRtcGuestString string;
    std::memset(&string, 0xA5, sizeof(string));
    return string;
}

WebRtcIpAddress Address(std::int32_t family, std::initializer_list<std::uint8_t> bytes) {
    WebRtcIpAddress address;
    std::memset(&address, 0x5A, sizeof(address));
    address.vtable = &address;
    address.family = family;
    std::size_t index = 0;
    for (std::uint8_t byte : bytes)
        address.address.ip6.bytes[index++] = byte;
    return address;
}

WebRtcIpAddress V4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return Address(WebRtcAfInet, {a, b, c, d});
}

WebRtcIpAddress V6(std::initializer_list<std::uint8_t> bytes) {
    WebRtcIpAddress address = Address(WebRtcAfInet6, {});
    std::memset(address.address.ip6.bytes, 0, sizeof(address.address.ip6.bytes));
    std::size_t index = 0;
    for (std::uint8_t byte : bytes)
        address.address.ip6.bytes[index++] = byte;
    return address;
}

void SetString(WebRtcGuestString& string, std::string_view text) {
    std::memset(&string, 0, sizeof(string));
    string.size = text.size();
    if (text.size() <= WebRtcGuestStringInlineCapacity) {
        string.capacity = WebRtcGuestStringInlineCapacity;
        std::memcpy(string.buffer, text.data(), text.size());
        return;
    }
    string.capacity = text.size() | 15;
    string.pointer = static_cast<char*>(GuestStringStorage::Allocate(string.capacity + 1));
    std::memcpy(string.pointer, text.data(), text.size());
    string.pointer[text.size()] = '\0';
}

WebRtcSocketAddress Socket(std::string_view hostname, const WebRtcIpAddress& ip, std::uint16_t port, bool literal) {
    WebRtcSocketAddress address;
    std::memset(&address, 0x3C, sizeof(address));
    SetString(address.hostname, hostname);
    address.ip = ip;
    address.port = port;
    address.scopeId = 0;
    address.literal = literal;
    return address;
}


WebRtcNetwork MakeNetwork(std::string_view description, const WebRtcIpAddress& prefix, std::int32_t prefixLength, std::int32_t type, std::int32_t underlyingType, std::uint16_t id) {
    WebRtcNetwork network;
    std::memset(&network, 0x6B, sizeof(network));
    SetString(network.description, description);
    network.prefix = prefix;
    network.prefixLength = prefixLength;
    network.type = type;
    network.underlyingTypeForVpn = underlyingType;
    network.id = id;
    return network;
}

std::string NetworkText(std::string_view description, const WebRtcIpAddress& prefix, std::int32_t prefixLength, std::int32_t type, std::int32_t underlyingType, std::uint16_t id, std::size_t capacity, std::source_location location = std::source_location::current()) {
    WebRtcNetwork network = MakeNetwork(description, prefix, prefixLength, type, underlyingType, id);
    WebRtcGuestString result = Blank();
    Require(_ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(&result, &network) == &result, location);
    std::string text(WebRtcGuestStringData(result), result.size);
    Require(result.capacity == capacity, location);
    Release(result);
    Release(network.description);
    return text;
}

void TestNetworkToString() {
    Require(NetworkText("Intel Ethernet adapter", V4(192, 168, 1, 0), 24, 1, 0, 3, 47) == "Net[Intel:192.168.1.x/24:Ethernet:id=3]");
    Require(NetworkText("utun2", V6({0xfd, 0x00, 0x12, 0x34, 0x56, 0x78}), 64, 8, 2, 7, 70) == "Net[utun2:fd00:1234:5678:x:x:x:x:x/64:VPN/Wifi:id=7]");
    Require(NetworkText("", Address(0, {}), 0, 32, 0, 65535, 31) == "Net[:/0:Wildcard:id=65535]");
    Require(NetworkText("eth0", V4(10, 0, 0, 0), 8, 3, 0, 1, 31) == "Net[eth0:10.0.0.x/8::id=1]");
    Require(NetworkText("tun0 vpn", V4(10, 8, 0, 0), 24, 8, 64 + 1, 2, 31) == "Net[tun0:10.8.0.x/24:VPN/:id=2]");
    Require(NetworkText(" lo", V4(127, 0, 0, 0), -1, 16, 8, 0, 47) == "Net[:127.0.0.x/-1:Loopback:id=0]");
    const std::string name(40, 'x');
    Require(NetworkText(name + " modem", V4(10, 1, 2, 0), 16, 512, 0, 9, 105) == "Net[" + name + ":10.1.2.x/16:Cellular5G:id=9]");
    Require(NetworkText("wwan", V4(1, 2, 3, 4), 32, 4, 0, 5, 47) == "Net[wwan:1.2.3.x/32:Cellular:id=5]");
    Require(NetworkText("wwan", V4(1, 2, 3, 4), 32, 64, 0, 5, 47) == "Net[wwan:1.2.3.x/32:Cellular2G:id=5]");
    Require(NetworkText("wwan", V4(1, 2, 3, 4), 32, 128, 0, 5, 47) == "Net[wwan:1.2.3.x/32:Cellular3G:id=5]");
    Require(NetworkText("wwan", V4(1, 2, 3, 4), 32, 256, 0, 5, 47) == "Net[wwan:1.2.3.x/32:Cellular4G:id=5]");
    Require(NetworkText("wlan", V4(1, 2, 3, 4), 32, 0, 0, 5, 47) == "Net[wlan:1.2.3.x/32:Unknown:id=5]");

    GuardedPages pages;
    WebRtcGuestString result = Blank();
    RequireFault([&] { _ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(&result, reinterpret_cast<WebRtcNetwork*>(pages.Guard())); });
    RequireFault([&] { _ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(&result, nullptr); });
    WebRtcNetwork network = MakeNetwork("eth0", V4(1, 2, 3, 4), 8, 1, 0, 1);
    RequireFault([&] { _ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(reinterpret_cast<WebRtcGuestString*>(pages.ReadOnly()), &network); });
    WebRtcNetwork unreadable = network;
    unreadable.description.size = 20;
    unreadable.description.capacity = 31;
    unreadable.description.pointer = reinterpret_cast<char*>(pages.Guard());
    RequireFault([&] { _ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(&result, &unreadable); });
    auto* tail = reinterpret_cast<WebRtcNetwork*>(pages.Guard() - offsetof(WebRtcNetwork, id));
    pages.WriteReadOnly(pages.pageSize - offsetof(WebRtcNetwork, id), &network, offsetof(WebRtcNetwork, id));
    RequireFault([&] { _ZNK3rtc7Network8ToStringB8__sce_v2Ev_nid_postfix(&result, tail); });
    Release(network.description);
}

WebRtcCandidate MakeCandidate() {
    WebRtcCandidate candidate;
    std::memset(&candidate, 0x6B, sizeof(candidate));
    SetString(candidate.id, "abcdefgh");
    candidate.component = 1;
    SetString(candidate.protocol, "udp");
    SetString(candidate.relayProtocol, "");
    candidate.address = Socket("", V4(192, 168, 1, 23), 54321, false);
    candidate.priority = 4294967295u;
    SetString(candidate.username, "ufrag");
    SetString(candidate.password, "a-password-longer-than-fifteen");
    candidate.type = 1;
    SetString(candidate.networkName, "eth0");
    candidate.networkType = 1;
    candidate.underlyingTypeForVpn = 0;
    candidate.generation = 4000000000u;
    SetString(candidate.foundation, "1234");
    candidate.relatedAddress = Socket("", V6({0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7}), 9, false);
    SetString(candidate.tcptype, "");
    SetString(candidate.transportName, "audio");
    candidate.networkId = 65535;
    candidate.networkCost = 900;
    SetString(candidate.url, "");
    return candidate;
}

std::string CandidateText(const WebRtcCandidate& candidate, bool sensitive, std::size_t capacity, std::source_location location = std::source_location::current()) {
    WebRtcGuestString result = Blank();
    Require(_ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, &candidate, sensitive) == &result, location);
    std::string text(WebRtcGuestStringData(result), result.size);
    Require(result.reserved == 0, location);
    Require(result.capacity == capacity, location);
    Require(WebRtcGuestStringData(result)[text.size()] == '\0', location);
    Release(result);
    return text;
}

void TestCandidateToStringInternal() {
    WebRtcCandidate candidate = MakeCandidate();
    Require(CandidateText(candidate, false, 157) ==
        "Cand[audio:1234:1:udp:4294967295:192.168.1.23:54321:srflx:[2001:db8::7]:9:ufrag:a-password-longer-than-fifteen:65535:900:4000000000]");
    Require(CandidateText(candidate, true, 157) ==
        "Cand[audio:1234:1:udp:4294967295:192.168.1.x:54321:srflx:[2001:db8:0:x:x:x:x:x]:9:ufrag:a-password-longer-than-fifteen:65535:900:4000000000]");

    WebRtcCandidate named = candidate;
    SetString(named.transportName, "");
    SetString(named.foundation, "");
    named.component = 2;
    SetString(named.protocol, "tcp");
    named.priority = 0;
    named.address = Socket("host.local", V4(1, 2, 3, 4), 3478, false);
    named.type = 3;
    named.relatedAddress = named.address;
    SetString(named.username, "");
    SetString(named.password, "");
    named.networkId = 0;
    named.networkCost = 0;
    named.generation = 0;
    Require(CandidateText(named, true, 70) == "Cand[::2:tcp:0:host.local:3478:relay:host.local:3478:::0:0:0]");
    named.type = 0;
    named.relatedAddress = Socket("", Address(0, {}), 0, false);
    Require(CandidateText(named, false, 47) == "Cand[::2:tcp:0:host.local:3478:host::0:::0:0:0]");
    named.type = 2;
    named.address = Socket("1.2.3.4", V4(1, 2, 3, 4), 1, true);
    Require(CandidateText(named, true, 47) == "Cand[::2:tcp:0:1.2.3.x:1:prflx::0:::0:0:0]");
    Require(CandidateText(named, false, 47) == "Cand[::2:tcp:0:1.2.3.4:1:prflx::0:::0:0:0]");

    WebRtcGuestString result = Blank();
    WebRtcCandidate badType = named;
    badType.type = 4;
    try {
        _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, &badType, false);
        Require(false);
    } catch (const std::invalid_argument&) {
    }
    WebRtcCandidate malformed = named;
    malformed.username.size = 16;
    try {
        _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, &malformed, false);
        Require(false);
    } catch (const std::invalid_argument&) {
    }

    GuardedPages pages;
    WebRtcCandidate unreadable = named;
    unreadable.password.size = 20;
    unreadable.password.capacity = 31;
    unreadable.password.pointer = reinterpret_cast<char*>(pages.Guard());
    RequireFault([&] { _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, &unreadable, false); });
    RequireFault([&] { _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, nullptr, false); });
    RequireFault([&] { _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, reinterpret_cast<WebRtcCandidate*>(pages.Guard()), true); });
    RequireFault([&] { _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(reinterpret_cast<WebRtcGuestString*>(pages.ReadOnly()), &named, false); });
    auto* tail = reinterpret_cast<WebRtcCandidate*>(pages.Guard() - offsetof(WebRtcCandidate, networkId));
    pages.WriteReadOnly(pages.pageSize - offsetof(WebRtcCandidate, networkId), &named, offsetof(WebRtcCandidate, networkId));
    RequireFault([&] { _ZNK7cricket9Candidate16ToStringInternalB8__sce_v2Eb_nid_postfix(&result, tail, false); });
    Release(candidate.password);
}
}

int main() {
    const std::array<void*, 10> api {
        reinterpret_cast<void*>(&TestAllocate), reinterpret_cast<void*>(&TestFree),
        reinterpret_cast<void*>(&TestCalloc), reinterpret_cast<void*>(&TestReallocate),
        reinterpret_cast<void*>(&TestAlign), reinterpret_cast<void*>(&TestRealign),
        reinterpret_cast<void*>(&TestPosixAlign), nullptr, nullptr, nullptr};
    ApplicationHeapRegister_nid_no_patch(api.data());
    const int savedErrno = *__error_nid_postfix() = 61;
    TestNetworkToString();
    TestCandidateToStringInternal();
    Require(*__error_nid_postfix() == savedErrno);
    Require(allocations > 0 && allocations == frees);
    return 0;
}
