#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/libc.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition)
        return;
    std::fprintf(stderr, "libwebrtc Slice1DataTypes test failed at line %u\n", location.line());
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

WebRtcGuestString MakeGuestString(std::string_view sv) {
    WebRtcGuestString s{};
    s.reserved = 0;
    s.size = sv.size();
    if (sv.size() <= WebRtcGuestStringInlineCapacity) {
        if (!sv.empty())
            std::memcpy(s.buffer, sv.data(), sv.size());
        s.buffer[sv.size()] = '\0';
        s.capacity = WebRtcGuestStringInlineCapacity;
    } else {
        const std::size_t cap = sv.size() | WebRtcGuestStringInlineCapacity;
        auto* ptr = static_cast<char*>(GuestStringStorage::Allocate(cap + 1));
        std::memcpy(ptr, sv.data(), sv.size());
        ptr[sv.size()] = '\0';
        s.pointer = ptr;
        s.capacity = cap;
    }
    return s;
}

std::string ReadGuest(const WebRtcGuestString& s) {
    return std::string(WebRtcGuestStringData(s), s.size);
}

void ReleaseGuest(WebRtcGuestString& s) {
    if (s.capacity > WebRtcGuestStringInlineCapacity)
        GuestStringStorage::Deallocate(s.pointer, s.capacity + 1);
    s.reserved = 0;
    s.buffer[0] = '\0';
    s.size = 0;
    s.capacity = WebRtcGuestStringInlineCapacity;
}

WebRtcStringMap MakeSingleEntryMap(std::string_view key, std::string_view value, WebRtcStringMap& storage) {
    auto* node = new (_Znwm_nid_postfix(sizeof(WebRtcStringMapNode))) WebRtcStringMapNode{};
    node->links.left = nullptr;
    node->links.right = nullptr;
    node->links.parent = reinterpret_cast<WebRtcStringMapNode*>(&storage.root);
    node->links.isBlack = true;
    node->key = MakeGuestString(key);
    node->value = MakeGuestString(value);
    storage.beginNode = node;
    storage.root = node;
    storage.size = 1;
    return storage;
}

struct RecordingLogSink {
    WebRtcLogSink base;
    int slot3Hits = 0;
    int slot4Hits = 0;
    int slot6Hits = 0;
    int slot7Hits = 0;
    std::int32_t lastSeverity = -1;
    std::string lastMessage;
};

void APS5_VABI SinkSlot3(WebRtcLogSink* raw, const WebRtcGuestString* msg, std::int32_t severity) {
    auto* self = reinterpret_cast<RecordingLogSink*>(raw);
    ++self->slot3Hits;
    self->lastSeverity = severity;
    self->lastMessage = ReadGuest(*msg);
}

void APS5_VABI SinkSlot4(WebRtcLogSink* raw, const WebRtcGuestString* msg) {
    auto* self = reinterpret_cast<RecordingLogSink*>(raw);
    ++self->slot4Hits;
    self->lastMessage = ReadGuest(*msg);
}

void APS5_VABI SinkSlot6(WebRtcLogSink* raw, WebRtcStringView msg, std::int32_t severity) {
    auto* self = reinterpret_cast<RecordingLogSink*>(raw);
    ++self->slot6Hits;
    self->lastSeverity = severity;
    self->lastMessage.assign(msg.data, msg.size);
}

void APS5_VABI SinkSlot7(WebRtcLogSink* raw, WebRtcStringView msg) {
    auto* self = reinterpret_cast<RecordingLogSink*>(raw);
    ++self->slot7Hits;
    self->lastMessage.assign(msg.data, msg.size);
}

void* const RecordingSinkVtable[] = {
    nullptr,
    nullptr,
    nullptr,
    reinterpret_cast<void*>(&SinkSlot3),
    reinterpret_cast<void*>(&SinkSlot4),
    nullptr,
    reinterpret_cast<void*>(&SinkSlot6),
    reinterpret_cast<void*>(&SinkSlot7),
    nullptr,
};

void TestLogSinkOverloads() {
    RecordingLogSink sink{};
    sink.base.vtable = RecordingSinkVtable;

    WebRtcGuestString msg = MakeGuestString("hello-from-slot-2");
    _ZN3rtc7LogSink12OnLogMessageERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS_15LoggingSeverityEPKc_nid_postfix(&sink.base, &msg, 2, "tag");
    Require(sink.slot3Hits == 1 && sink.lastSeverity == 2 && sink.lastMessage == "tag: hello-from-slot-2");
    ReleaseGuest(msg);

    _ZN3rtc7LogSink12OnLogMessageENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEENS_15LoggingSeverityEPKc_nid_postfix(&sink.base, View("view-sev-tag"), 3, "tag");
    Require(sink.slot3Hits == 2 && sink.slot6Hits == 0 && sink.lastSeverity == 3 && sink.lastMessage == "tag: view-sev-tag");

    _ZN3rtc7LogSink12OnLogMessageENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEENS_15LoggingSeverityE_nid_postfix(&sink.base, View("view-sev"), 1);
    Require(sink.slot7Hits == 1 && sink.lastMessage == "view-sev");

    _ZN3rtc7LogSink12OnLogMessageENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&sink.base, View("view-to-heap-string-exceeding-inline-capacity"));
    Require(sink.slot4Hits == 1 && sink.lastMessage == "view-to-heap-string-exceeding-inline-capacity");

    WebRtcGuestString badMsg{};
    badMsg.size = 128;
    badMsg.capacity = WebRtcGuestStringInlineCapacity;
    RequireThrows<std::invalid_argument>([&] {
        _ZN3rtc7LogSink12OnLogMessageERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS_15LoggingSeverityEPKc_nid_postfix(&sink.base, &badMsg, 2, "tag");
    });

    const std::string longTag(70000, 'T');
    _ZN3rtc7LogSink12OnLogMessageENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEENS_15LoggingSeverityEPKc_nid_postfix(&sink.base, View("ok"), 2, longTag.c_str());
    Require(sink.slot3Hits == 3 && sink.lastMessage.size() == longTag.size() + 4);
}

void TestFieldTrialEdgeCases() {
    WebRtcGuestString out{};
    const WebRtcStringView unreadable{reinterpret_cast<const char*>(static_cast<std::uintptr_t>(0x1000)), 400000000};
    RequireThrows<std::invalid_argument>([&] {
        _ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&out, unreadable);
    });
}

void TestSdpAudioFormatAndGetFormatParameter() {
    WebRtcSdpAudioFormat plain{};
    _ZN6webrtc14SdpAudioFormatC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEim_nid_postfix(&plain, View("opus"), 48000, 2);
    Require(ReadGuest(plain.name) == "opus" && plain.clockrateHz == 48000 && plain.numChannels == 2 && plain.parameters.size == 0);
    _ZN6webrtc14SdpAudioFormatD1Ev_nid_postfix(&plain);

    WebRtcStringMap params{};
    MakeSingleEntryMap("minptime", "10", params);

    WebRtcSdpAudioFormat copied{};
    _ZN6webrtc14SdpAudioFormatC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEimRKNS1_3mapINS1_12basic_stringIcS4_NS1_9allocatorIcEEEESA_NS1_4lessISA_EENS8_INS1_4pairIKSA_SA_EEEEEE_nid_postfix(
        &copied, View("opus"), 48000, 2, &params);
    Require(copied.parameters.size == 1 && params.size == 1);

    WebRtcOptionalString found{};
    _ZN6webrtc18GetFormatParameterERKNS_14SdpAudioFormatENSt8__sce_v217basic_string_viewIcNS3_11char_traitsIcEEEE_nid_postfix(&found, &copied, View("minptime"));
    Require(found.engaged && ReadGuest(found.value) == "10");
    ReleaseGuest(found.value);

    WebRtcOptionalString missing{};
    _ZN6webrtc18GetFormatParameterERKNS_14SdpAudioFormatENSt8__sce_v217basic_string_viewIcNS3_11char_traitsIcEEEE_nid_postfix(&missing, &copied, View("stereo"));
    Require(!missing.engaged);

    WebRtcSdpAudioFormat moved{};
    _ZN6webrtc14SdpAudioFormatC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEimONS1_3mapINS1_12basic_stringIcS4_NS1_9allocatorIcEEEESA_NS1_4lessISA_EENS8_INS1_4pairIKSA_SA_EEEEEE_nid_postfix(
        &moved, View("audio-codec-with-long-name"), 16000, 1, &params);
    Require(moved.parameters.size == 1 && params.size == 0 && params.root == nullptr);
    Require(ReadGuest(moved.name) == "audio-codec-with-long-name");

    _ZN6webrtc14SdpAudioFormatD1Ev_nid_postfix(&copied);
    _ZN6webrtc14SdpAudioFormatD1Ev_nid_postfix(&moved);
}

void TestSdpVideoFormat() {
    WebRtcGuestString name = MakeGuestString("H264");
    WebRtcStringMap params{};
    MakeSingleEntryMap("profile-level-id", "42e01f", params);
    WebRtcScalabilityModeVector modes{};
    modes.sizeAndIsAllocated = 2 << 1;
    modes.inlined[0] = 1;
    modes.inlined[1] = 2;

    WebRtcSdpVideoFormat fmt{};
    _ZN6webrtc14SdpVideoFormatC1ERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEERKNS1_3mapIS7_S7_NS1_4lessIS7_EENS5_INS1_4pairIS8_S7_EEEEEERKN4absl13InlinedVectorINS_15ScalabilityModeELm34ENS5_ISL_EEEE_nid_postfix(
        &fmt, &name, &params, &modes);
    Require(ReadGuest(fmt.name) == "H264" && fmt.parameters.size == 1 && (fmt.scalabilityModes.sizeAndIsAllocated >> 1) == 2);

    ReleaseGuest(name);
    ReleaseGuest(params.root->key);
    ReleaseGuest(params.root->value);
    _ZdlPv_nid_postfix(params.root);
    _ZN6webrtc14SdpVideoFormatD1Ev_nid_postfix(&fmt);
}

int g_destroyedPackets = 0;

struct FakeOwnedObject {
    const void* vtable;
    int id;
};

void APS5_VABI DeleteFakeOwned(void* obj) {
    ++g_destroyedPackets;
    delete reinterpret_cast<FakeOwnedObject*>(obj);
}

void* const FakeOwnedVtable[] = {
    nullptr,
    reinterpret_cast<void*>(&DeleteFakeOwned),
};

void TestParseResultAndReclaim() {
    g_destroyedPackets = 0;
    void* frame = new FakeOwnedObject{FakeOwnedVtable, 42};
    WebRtcAudioDecoderParseResult parseResult{};
    _ZN6webrtc12AudioDecoder11ParseResultC1EjiNSt8__sce_v210unique_ptrINS0_17EncodedAudioFrameENS2_14default_deleteIS4_EEEE_nid_postfix(&parseResult, 12345u, 7, &frame);
    Require(frame == nullptr && parseResult.timestamp == 12345u && parseResult.priority == 7 && parseResult.frame != nullptr);
    _ZN6webrtc12AudioDecoder11ParseResultD1Ev_nid_postfix(&parseResult);
    Require(g_destroyedPackets == 1);

    void* keptFrame = new FakeOwnedObject{FakeOwnedVtable, 99};
    RequireThrows<std::invalid_argument>([&] {
        _ZN6webrtc12AudioDecoder11ParseResultC1EjiNSt8__sce_v210unique_ptrINS0_17EncodedAudioFrameENS2_14default_deleteIS4_EEEE_nid_postfix(nullptr, 1u, 0, &keptFrame);
    });
    Require(keptFrame != nullptr);
    DeleteFakeOwned(keptFrame);
    Require(g_destroyedPackets == 2);

    WebRtcAudioEncoder encoder{reinterpret_cast<const void*>(0x5a5a)};
    const WebRtcAudioEncoderPointerView reclaimed = _ZN6webrtc12AudioEncoder24ReclaimContainedEncodersB8__sce_v2Ev_nid_postfix(&encoder);
    Require(reclaimed.data == nullptr && reclaimed.size == 0);
    Require(encoder.vtable == reinterpret_cast<const void*>(0x5a5a));
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestLogSinkOverloads();
    TestFieldTrialEdgeCases();
    TestSdpAudioFormatAndGetFormatParameter();
    TestSdpVideoFormat();
    TestParseResultAndReclaim();
    std::puts("libwebrtc Slice1DataTypes tests passed");
    return 0;
}
