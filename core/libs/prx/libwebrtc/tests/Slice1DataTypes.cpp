#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/libc.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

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
}

void TestRtpExtensionCtor() {
    WebRtcRtpExtension ext{};
    _ZN6webrtc12RtpExtensionC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(&ext, View("urn:ietf:params:rtp-hdrext:sdes:mid"), 5);
    Require(ReadGuest(ext.uri) == "urn:ietf:params:rtp-hdrext:sdes:mid");
    Require(ext.id == 5 && !ext.encrypt);
    _ZN6webrtc12RtpExtensionD1Ev_nid_postfix(&ext);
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

void TestSdpVideoFormatAndCodecGetParam() {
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

    WebRtcCodec codec{};
    _ZN7cricket16CreateVideoCodecERKN6webrtc14SdpVideoFormatE_nid_postfix(&codec, &fmt);

    WebRtcGuestString keyFound = MakeGuestString("profile-level-id");
    WebRtcGuestString keyMissing = MakeGuestString("level-asymmetry-allowed");
    WebRtcGuestString outVal = MakeGuestString("previous-heap-allocated-string-value");
    Require(_ZNK7cricket5Codec8GetParamERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEEPS7__nid_postfix(&codec, &keyFound, &outVal));
    Require(ReadGuest(outVal) == "42e01f");
    Require(_ZNK7cricket5Codec8GetParamERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEEPS7__nid_postfix(&codec, &keyFound, nullptr));
    Require(!_ZNK7cricket5Codec8GetParamERKNSt8__sce_v212basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEEPS7__nid_postfix(&codec, &keyMissing, &outVal));
    Require(ReadGuest(outVal) == "42e01f");

    ReleaseGuest(outVal);
    ReleaseGuest(keyFound);
    ReleaseGuest(keyMissing);
    ReleaseGuest(name);
    ReleaseGuest(params.root->key);
    ReleaseGuest(params.root->value);
    _ZdlPv_nid_postfix(params.root);
    _ZN7cricket5CodecD1Ev_nid_postfix(&codec);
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

void TestCompoundPacketAppendAndParseResultAndReclaim() {
    g_destroyedPackets = 0;
    WebRtcRtcpCompoundPacket compound{};
    _ZN6webrtc4rtcp14CompoundPacketC1Ev_nid_postfix(&compound);
    void* p1 = new FakeOwnedObject{FakeOwnedVtable, 1};
    void* p2 = new FakeOwnedObject{FakeOwnedVtable, 2};
    void* p3 = new FakeOwnedObject{FakeOwnedVtable, 3};
    _ZN6webrtc4rtcp14CompoundPacket6AppendENSt8__sce_v210unique_ptrINS0_10RtcpPacketENS2_14default_deleteIS4_EEEE_nid_postfix(&compound, &p1);
    _ZN6webrtc4rtcp14CompoundPacket6AppendENSt8__sce_v210unique_ptrINS0_10RtcpPacketENS2_14default_deleteIS4_EEEE_nid_postfix(&compound, &p2);
    _ZN6webrtc4rtcp14CompoundPacket6AppendENSt8__sce_v210unique_ptrINS0_10RtcpPacketENS2_14default_deleteIS4_EEEE_nid_postfix(&compound, &p3);
    Require(p1 == nullptr && p2 == nullptr && p3 == nullptr);
    Require(static_cast<std::size_t>(compound.appendedEnd - compound.appendedBegin) == 3);
    _ZN6webrtc4rtcp14CompoundPacketD1Ev_nid_postfix(&compound);
    Require(g_destroyedPackets == 3);

    g_destroyedPackets = 0;
    void* frame = new FakeOwnedObject{FakeOwnedVtable, 42};
    WebRtcAudioDecoderParseResult parseResult{};
    _ZN6webrtc12AudioDecoder11ParseResultC1EjiNSt8__sce_v210unique_ptrINS0_17EncodedAudioFrameENS2_14default_deleteIS4_EEEE_nid_postfix(&parseResult, 12345u, 7, &frame);
    Require(frame == nullptr && parseResult.timestamp == 12345u && parseResult.priority == 7 && parseResult.frame != nullptr);
    _ZN6webrtc12AudioDecoder11ParseResultD1Ev_nid_postfix(&parseResult);
    Require(g_destroyedPackets == 1);

    WebRtcPointerVector reclaimed{reinterpret_cast<void**>(1), reinterpret_cast<void**>(2), reinterpret_cast<void**>(3)};
    _ZN6webrtc12AudioEncoder24ReclaimContainedEncodersB8__sce_v2Ev_nid_postfix(&reclaimed, nullptr);
    Require(reclaimed.begin == nullptr && reclaimed.end == nullptr && reclaimed.capacityEnd == nullptr);
}

void WriteLe16(std::vector<unsigned char>& buf, std::uint16_t v) {
    buf.push_back(static_cast<unsigned char>(v & 0xFF));
    buf.push_back(static_cast<unsigned char>((v >> 8) & 0xFF));
}

void WriteLe32(std::vector<unsigned char>& buf, std::uint32_t v) {
    buf.push_back(static_cast<unsigned char>(v & 0xFF));
    buf.push_back(static_cast<unsigned char>((v >> 8) & 0xFF));
    buf.push_back(static_cast<unsigned char>((v >> 16) & 0xFF));
    buf.push_back(static_cast<unsigned char>((v >> 24) & 0xFF));
}

void TestFileWrapperAndWavReaderCtor() {
    const std::string tag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const std::string outPath = "anyps5-slice1-fw-" + tag + ".bin";
    WebRtcFileWrapper fw{};
    int err = 0;
    _ZN6webrtc11FileWrapper13OpenWriteOnlyENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEPi_nid_postfix(&fw, View(outPath), &err);
    Require(fw.file != nullptr);
    Require(_ZN6webrtc11FileWrapper5WriteEPKvm_nid_postfix(&fw, "hello", 5));
    Require(_ZN6webrtc11FileWrapper5FlushEv_nid_postfix(&fw));
    Require(_ZN6webrtc11FileWrapper5CloseEv_nid_postfix(&fw));

    WebRtcFileWrapper badFw{};
    int badErr = 0;
    _ZN6webrtc11FileWrapper13OpenWriteOnlyENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEPi_nid_postfix(&badFw, View("/nonexistent-dir-anyps5/file.bin"), &badErr);
    Require(badFw.file == nullptr && badErr != 0);

    WebRtcFileWrapper nulFw{};
    int nulErr = 0;
    std::string nulOutPath = outPath;
    nulOutPath.push_back('\0');
    nulOutPath += "suffix";
    _ZN6webrtc11FileWrapper13OpenWriteOnlyENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEPi_nid_postfix(&nulFw, View(nulOutPath), &nulErr);
    Require(nulFw.file == nullptr && nulErr == EINVAL);
    Require(std::filesystem::file_size(outPath) == 5);

    const auto makeStereoWav = [&](const std::vector<unsigned char>& payload, bool zeroRiffSize) {
        std::vector<unsigned char> wav;
        const auto pushTag = [&](const char* t) {
            for (int i = 0; i < 4; ++i)
                wav.push_back(static_cast<unsigned char>(t[i]));
        };
        pushTag("RIFF");
        WriteLe32(wav, 0);
        pushTag("WAVE");
        pushTag("JUNK");
        WriteLe32(wav, 3);
        wav.push_back(1);
        wav.push_back(2);
        wav.push_back(3);
        wav.push_back(0);
        pushTag("fmt ");
        WriteLe32(wav, 16);
        WriteLe16(wav, 1);
        WriteLe16(wav, 2);
        WriteLe32(wav, 48000);
        WriteLe32(wav, 48000 * 4);
        WriteLe16(wav, 4);
        WriteLe16(wav, 16);
        pushTag("data");
        WriteLe32(wav, static_cast<std::uint32_t>(payload.size()));
        wav.insert(wav.end(), payload.begin(), payload.end());
        if (!zeroRiffSize) {
            const std::uint32_t riffSize = static_cast<std::uint32_t>(wav.size() - 8);
            wav[4] = static_cast<unsigned char>(riffSize & 0xFF);
            wav[5] = static_cast<unsigned char>((riffSize >> 8) & 0xFF);
            wav[6] = static_cast<unsigned char>((riffSize >> 16) & 0xFF);
            wav[7] = static_cast<unsigned char>((riffSize >> 24) & 0xFF);
        }
        return wav;
    };

    const std::int16_t pcm[4] = {100, -200, 300, -400};
    const auto* pcmBytes = reinterpret_cast<const unsigned char*>(pcm);
    const std::vector<unsigned char> wav = makeStereoWav(std::vector<unsigned char>(pcmBytes, pcmBytes + sizeof(pcm)), false);

    const std::string wavPath = "anyps5-slice1-wav-" + tag + ".wav";
    {
        std::ofstream file(wavPath, std::ios::binary);
        file.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    }

    WebRtcWavReader reader{};
    _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&reader, View(wavPath));
    Require(reader.sampleRate == 48000 && reader.numChannels == 2 && reader.format == 1 && reader.numSamplesInFile == 4 && reader.numUnreadSamples == 4);
    std::int16_t readBack[4]{};
    Require(_ZN6webrtc9WavReader11ReadSamplesEmPs_nid_postfix(&reader, 4, readBack) == 4);
    Require(std::memcmp(readBack, pcm, sizeof(pcm)) == 0);
    _ZN6webrtc9WavReader5CloseEv_nid_postfix(&reader);

    std::string nulWavPath = wavPath;
    nulWavPath.push_back('\0');
    nulWavPath += "suffix";
    RequireThrows<std::runtime_error>([&] {
        WebRtcWavReader badReader{};
        _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&badReader, View(nulWavPath));
    });

    const std::string badRiffPath = "anyps5-slice1-badriff-" + tag + ".wav";
    {
        const std::vector<unsigned char> badRiff = makeStereoWav(std::vector<unsigned char>(pcmBytes, pcmBytes + sizeof(pcm)), true);
        std::ofstream file(badRiffPath, std::ios::binary);
        file.write(reinterpret_cast<const char*>(badRiff.data()), static_cast<std::streamsize>(badRiff.size()));
    }
    RequireThrows<std::runtime_error>([&] {
        WebRtcWavReader badReader{};
        _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&badReader, View(badRiffPath));
    });

    const std::string partialFramePath = "anyps5-slice1-partial-" + tag + ".wav";
    {
        const std::vector<unsigned char> partial = makeStereoWav(std::vector<unsigned char>(pcmBytes, pcmBytes + 2), false);
        std::ofstream file(partialFramePath, std::ios::binary);
        file.write(reinterpret_cast<const char*>(partial.data()), static_cast<std::streamsize>(partial.size()));
    }
    RequireThrows<std::runtime_error>([&] {
        WebRtcWavReader badReader{};
        _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&badReader, View(partialFramePath));
    });

    const std::string oneFramePath = "anyps5-slice1-oneframe-" + tag + ".wav";
    {
        const std::vector<unsigned char> oneFrame = makeStereoWav(std::vector<unsigned char>(pcmBytes, pcmBytes + 4), false);
        std::ofstream file(oneFramePath, std::ios::binary);
        file.write(reinterpret_cast<const char*>(oneFrame.data()), static_cast<std::streamsize>(oneFrame.size()));
    }
    WebRtcWavReader oneFrameReader{};
    _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&oneFrameReader, View(oneFramePath));
    Require(oneFrameReader.numSamplesInFile == 2 && oneFrameReader.numChannels == 2);
    _ZN6webrtc9WavReader5CloseEv_nid_postfix(&oneFrameReader);

    RequireThrows<std::runtime_error>([&] {
        WebRtcWavReader badReader{};
        _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(&badReader, View(outPath));
    });

    std::error_code ec;
    std::filesystem::remove(outPath, ec);
    std::filesystem::remove(wavPath, ec);
    std::filesystem::remove(badRiffPath, ec);
    std::filesystem::remove(partialFramePath, ec);
    std::filesystem::remove(oneFramePath, ec);
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestLogSinkOverloads();
    TestRtpExtensionCtor();
    TestSdpAudioFormatAndGetFormatParameter();
    TestSdpVideoFormatAndCodecGetParam();
    TestCompoundPacketAppendAndParseResultAndReclaim();
    TestFileWrapperAndWavReaderCtor();
    std::puts("libwebrtc Slice1DataTypes tests passed");
    return 0;
}
