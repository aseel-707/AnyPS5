#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition)
        return;
    std::fprintf(stderr, "libwebrtc Formatting test failed at line %u\n", location.line());
    std::abort();
}

template<typename TException, typename TAction>
void RequireThrows(TAction action, std::source_location location = std::source_location::current()) {
    try {
        action();
    } catch (const TException&) {
        return;
    }
    Require(false, location);
}

WebRtcStringView View(std::string_view sv) {
    return WebRtcStringView{sv.data(), sv.size()};
}

std::string ConsumeGuest(WebRtcGuestString& s) {
    std::string out(WebRtcGuestStringData(s), s.size);
    if (s.capacity > WebRtcGuestStringInlineCapacity)
        GuestStringStorage::Deallocate(s.pointer, s.capacity + 1);
    s.reserved = 0;
    s.buffer[0] = '\0';
    s.size = 0;
    s.capacity = WebRtcGuestStringInlineCapacity;
    return out;
}

WebRtcIpAddress MakeIpv4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    WebRtcIpAddress ip{};
    ip.family = WebRtcAfInet;
    const std::uint8_t bytes[4] = {a, b, c, d};
    std::memcpy(&ip.address.ip4, bytes, 4);
    return ip;
}

WebRtcIpAddress MakeIpv6(const std::uint8_t (&bytes)[16]) {
    WebRtcIpAddress ip{};
    ip.family = WebRtcAfInet6;
    std::memcpy(ip.address.ip6.bytes, bytes, 16);
    return ip;
}

void TestMediaAndIceStrings() {
    WebRtcGuestString out{};
    Require(ConsumeGuest(*_ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(&out, 0)) == "audio");
    Require(ConsumeGuest(*_ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(&out, 1)) == "video");
    Require(ConsumeGuest(*_ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(&out, 2)) == "data");
    Require(ConsumeGuest(*_ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(&out, 3)) == "unsupported");
    RequireThrows<std::invalid_argument>([&] {
        _ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(&out, 99);
    });

    Require(ConsumeGuest(*_ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(&out, 0)) == "host");
    Require(ConsumeGuest(*_ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(&out, 1)) == "srflx");
    Require(ConsumeGuest(*_ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(&out, 2)) == "prflx");
    Require(ConsumeGuest(*_ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(&out, 3)) == "relay");
    RequireThrows<std::invalid_argument>([&] {
        _ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(&out, -1);
    });
}

void TestH264ProfileLevelId() {
    WebRtcOptionalString opt{};
    const WebRtcH264ProfileLevelId cbp31{0, 31};
    _ZN6webrtc26H264ProfileLevelIdToStringB8__sce_v2ERKNS_18H264ProfileLevelIdE_nid_postfix(&opt, &cbp31);
    Require(opt.engaged && ConsumeGuest(opt.value) == "42e01f");

    const WebRtcH264ProfileLevelId high40{4, 40};
    _ZN6webrtc26H264ProfileLevelIdToStringB8__sce_v2ERKNS_18H264ProfileLevelIdE_nid_postfix(&opt, &high40);
    Require(opt.engaged && ConsumeGuest(opt.value) == "640028");

    const WebRtcH264ProfileLevelId cbp1b{0, 0};
    _ZN6webrtc26H264ProfileLevelIdToStringB8__sce_v2ERKNS_18H264ProfileLevelIdE_nid_postfix(&opt, &cbp1b);
    Require(opt.engaged && ConsumeGuest(opt.value) == "42f00b");

    const WebRtcH264ProfileLevelId invalid{4, 0};
    _ZN6webrtc26H264ProfileLevelIdToStringB8__sce_v2ERKNS_18H264ProfileLevelIdE_nid_postfix(&opt, &invalid);
    Require(!opt.engaged);
}

void TestVideoBitrateAllocation() {
    WebRtcVideoBitrateAllocation alloc{};
    WebRtcGuestString out{};
    Require(ConsumeGuest(*_ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(&out, &alloc)) ==
            "VideoBitrateAllocation [ [] ]");

    alloc.bitrates[0][0].storage.value = 100000;
    alloc.bitrates[0][0].engaged = true;
    alloc.bitrates[0][1].storage.value = 200000;
    alloc.bitrates[0][1].engaged = true;
    alloc.sum = 300000;
    Require(ConsumeGuest(*_ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(&out, &alloc)) ==
            "VideoBitrateAllocation [ [100000, 200000] ]");

    alloc.bitrates[1][0].storage.value = 500000;
    alloc.bitrates[1][0].engaged = true;
    alloc.sum = 800000;
    alloc.isBwLimited = true;
    const std::string multiLayerExpected = "VideoBitrateAllocation [\n  [100000, 200000],\n  [500000] ]";
    Require(ConsumeGuest(*_ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(&out, &alloc)) ==
            multiLayerExpected);
    alloc.isBwLimited = false;
    Require(ConsumeGuest(*_ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(&out, &alloc)) ==
            multiLayerExpected);

    WebRtcVideoBitrateAllocation layerOneOnly{};
    layerOneOnly.bitrates[1][0].storage.value = 100;
    layerOneOnly.bitrates[1][0].engaged = true;
    layerOneOnly.sum = 100;
    Require(ConsumeGuest(*_ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(&out, &layerOneOnly)) ==
            "VideoBitrateAllocation [\n  [],\n  [100] ]");
}

void TestFieldTrialFindFullName() {
    WebRtcGuestString out{};
    _ZN6webrtc11field_trial25InitFieldTrialsFromStringEPKc_nid_postfix(nullptr);
    Require(ConsumeGuest(*_ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&out, View("TrialA"))).empty());

    _ZN6webrtc11field_trial25InitFieldTrialsFromStringEPKc_nid_postfix("TrialA/Enabled/TrialB/VeryLongGroupNameExceedingInline/");
    Require(ConsumeGuest(*_ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&out, View("TrialA"))) == "Enabled");
    Require(ConsumeGuest(*_ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&out, View("TrialB"))) == "VeryLongGroupNameExceedingInline");
    Require(ConsumeGuest(*_ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&out, View("Missing"))).empty());
    _ZN6webrtc11field_trial25InitFieldTrialsFromStringEPKc_nid_postfix(nullptr);
}

void TestIpAndSocketFormatting() {
    WebRtcGuestString out{};
    const WebRtcIpAddress unspec{};
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &unspec)).empty());

    const WebRtcIpAddress v4 = MakeIpv4(192, 168, 1, 42);
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &v4)) == "192.168.1.42");

    const std::uint8_t loopback6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const WebRtcIpAddress v6Loopback = MakeIpv6(loopback6);
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &v6Loopback)) == "::1");

    const std::uint8_t doc6[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x01};
    const WebRtcIpAddress v6Doc = MakeIpv6(doc6);
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &v6Doc)) == "2001:db8::1");

    const std::uint8_t mapped6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 192, 0, 2, 1};
    const WebRtcIpAddress v6Mapped = MakeIpv6(mapped6);
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &v6Mapped)) == "::ffff:192.0.2.1");

    const std::uint8_t compat6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 192, 0, 2, 1};
    const WebRtcIpAddress v6Compat = MakeIpv6(compat6);
    Require(ConsumeGuest(*_ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(&out, &v6Compat)) == "::192.0.2.1");
    Require(ConsumeGuest(*_ZN3rtc14MakeNetworkKeyENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEERKNS_9IPAddressEi_nid_postfix(&out, View("eth0"), &v6Compat, 96)) == "eth0%::192.0.2.1/96");

    Require(ConsumeGuest(*_ZN3rtc14MakeNetworkKeyENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEERKNS_9IPAddressEi_nid_postfix(&out, View("eth0"), &v4, 24)) == "eth0%192.168.1.42/24");

    WebRtcSocketAddress sock4{};
    _ZN3rtc13SocketAddressC1ERKNS_9IPAddressEi_nid_postfix(&sock4, &v4, 8080);
    Require(ConsumeGuest(*_ZNK3rtc13SocketAddress17ToSensitiveStringB8__sce_v2Ev_nid_postfix(&out, &sock4)) == "192.168.1.x:8080");

    WebRtcSocketAddress sock6{};
    _ZN3rtc13SocketAddressC1ERKNS_9IPAddressEi_nid_postfix(&sock6, &v6Doc, 443);
    Require(ConsumeGuest(*_ZNK3rtc13SocketAddress17ToSensitiveStringB8__sce_v2Ev_nid_postfix(&out, &sock6)) == "[2001:db8:0:x:x:x:x:x]:443");

    WebRtcSocketAddress sockHost{};
    _ZN3rtc13SocketAddressC1Ev_nid_postfix(&sockHost);
    std::memcpy(sockHost.hostname.buffer, "host.local", 11);
    sockHost.hostname.size = 10;
    sockHost.hostname.capacity = WebRtcGuestStringInlineCapacity;
    sockHost.port = 5000;
    sockHost.literal = false;
    Require(ConsumeGuest(*_ZNK3rtc13SocketAddress17ToSensitiveStringB8__sce_v2Ev_nid_postfix(&out, &sockHost)) == "host.local:5000");
}

void TestVideoFrameBufferStorageRepresentation() {
    WebRtcVideoFrameBuffer buffer{};
    WebRtcGuestString out{};
    Require(ConsumeGuest(*_ZNK6webrtc16VideoFrameBuffer22storage_representationB8__sce_v2Ev_nid_postfix(&out, &buffer)) == "?");
    RequireThrows<std::invalid_argument>([&] {
        _ZNK6webrtc16VideoFrameBuffer22storage_representationB8__sce_v2Ev_nid_postfix(&out, nullptr);
    });
    RequireThrows<std::invalid_argument>([&] {
        _ZNK6webrtc16VideoFrameBuffer22storage_representationB8__sce_v2Ev_nid_postfix(nullptr, &buffer);
    });
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestMediaAndIceStrings();
    TestH264ProfileLevelId();
    TestVideoBitrateAllocation();
    TestFieldTrialFindFullName();
    TestIpAndSocketFormatting();
    TestVideoFrameBufferStorageRepresentation();
    std::puts("libwebrtc Formatting tests passed");
    return 0;
}
