#include "prx/libSceVorbisDec/include/Api.hpp"
#include "prx/libSceVorbisDec/include/GuestVorbisFile.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <vorbis/vorbisenc.h>
#include <vorbis/vorbisfile.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>

#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

using namespace VorbisDec;

namespace {

constexpr int FirstSerial = 0x1234abcd;
constexpr int SecondSerial = -0x61c88647;
constexpr int FirstChannels = 3;
constexpr int SecondChannels = 2;
constexpr long FirstRate = 44100;
constexpr long SecondRate = 22050;
constexpr long FirstSamples = 44100;
constexpr long SecondSamples = 11025;
constexpr std::int64_t DecodedBytes = (FirstSamples * FirstChannels + SecondSamples * SecondChannels) * 2;
constexpr unsigned char Pattern = 0xA5;

void Check(bool value, int line) {
    if (value) return;
    std::fprintf(stderr, "VorbisDec check failed at line %d\n", line);
    std::abort();
}
#define Require(value) Check((value), __LINE__)

template <typename TException, typename TCall>
bool Throws(TCall call) {
    try {
        call();
    } catch (const TException&) {
        return true;
    }
    return false;
}

struct ReadGate {
    std::mutex mutex;
    std::condition_variable cv;
    bool armed = false;
    bool entered = false;
    bool release = false;
};

struct OrderRecorder {
    std::mutex mutex;
    std::vector<int> order;
};

struct Source {
    const std::vector<unsigned char>* bytes = nullptr;
    std::size_t position = 0;
    int closes = 0;
    void* probe = nullptr;
    std::int64_t probed = -1;
    bool throwOnRead = false;
    bool throwOnClose = false;
    std::size_t gapStart = 0;
    std::size_t gapSize = 0;
    ReadGate* gate = nullptr;
    OrderRecorder* recorder = nullptr;
    int recordTag = 0;
    bool recorded = false;
    std::size_t maxReadBytes = 0;
};

std::size_t ReadBytes(Source& source, void* buffer, std::size_t size, std::size_t count) {
    if (source.gate) {
        std::unique_lock lock(source.gate->mutex);
        if (source.gate->armed) {
            source.gate->armed = false;
            source.gate->entered = true;
            source.gate->cv.notify_all();
            source.gate->cv.wait(lock, [&] { return source.gate->release; });
        }
    }
    if (source.recorder && source.recordTag != 0 && !source.recorded) {
        source.recorded = true;
        const std::lock_guard lock(source.recorder->mutex);
        source.recorder->order.push_back(source.recordTag);
    }
    if (source.throwOnRead) throw std::runtime_error("read callback");
    if (source.probe) source.probed = sceVorbisDecStreams(source.probe);
    if (size == 0) return 0;
    std::size_t items = std::min(count, (source.bytes->size() + source.gapSize - source.position) / size);
    if (source.maxReadBytes != 0) {
        items = std::min(items, std::max<std::size_t>(1, source.maxReadBytes / size));
    }
    auto* out = static_cast<unsigned char*>(buffer);
    std::size_t remaining = items * size;
    while (remaining != 0) {
        std::size_t chunk = remaining;
        if (source.position < source.gapStart) {
            chunk = std::min(chunk, source.gapStart - source.position);
            std::memcpy(out, source.bytes->data() + source.position, chunk);
        } else if (source.position < source.gapStart + source.gapSize) {
            chunk = std::min(chunk, source.gapStart + source.gapSize - source.position);
            std::memset(out, 0, chunk);
        } else {
            std::memcpy(out, source.bytes->data() + (source.position - source.gapSize), chunk);
        }
        source.position += chunk;
        out += chunk;
        remaining -= chunk;
    }
    return items;
}

int SeekBytes(Source& source, std::int64_t offset, int whence) {
    const auto size = static_cast<std::int64_t>(source.bytes->size() + source.gapSize);
    const std::int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? static_cast<std::int64_t>(source.position) : size;
    if (offset < -base || offset > size - base) return -1;
    source.position = static_cast<std::size_t>(base + offset);
    return 0;
}

std::size_t APS5_VABI GuestRead(void* buffer, std::size_t size, std::size_t count, void* source) {
    return ReadBytes(*static_cast<Source*>(source), buffer, size, count);
}

int APS5_VABI GuestSeek(void* source, std::int64_t offset, int whence) {
    return SeekBytes(*static_cast<Source*>(source), offset, whence);
}

int APS5_VABI GuestClose(void* source) {
    auto& closing = *static_cast<Source*>(source);
    ++closing.closes;
    if (closing.throwOnClose) throw std::runtime_error("close callback");
    return 0;
}

std::int64_t APS5_VABI GuestTell(void* source) {
    return static_cast<std::int64_t>(static_cast<Source*>(source)->position);
}

std::size_t HostRead(void* buffer, std::size_t size, std::size_t count, void* source) {
    return ReadBytes(*static_cast<Source*>(source), buffer, size, count);
}

int HostSeek(void* source, ogg_int64_t offset, int whence) {
    return SeekBytes(*static_cast<Source*>(source), offset, whence);
}

int HostClose(void* source) {
    ++static_cast<Source*>(source)->closes;
    return 0;
}

long HostTell(void* source) {
    return static_cast<long>(static_cast<Source*>(source)->position);
}

constexpr GuestCallbacks SeekableCallbacks{GuestRead, GuestSeek, GuestClose, GuestTell};
constexpr GuestCallbacks StreamingCallbacks{GuestRead, nullptr, GuestClose, nullptr};
const ov_callbacks HostSeekableCallbacks{HostRead, HostSeek, HostClose, HostTell};
const ov_callbacks HostStreamingCallbacks{HostRead, nullptr, HostClose, nullptr};

struct GuestFile {
    alignas(16) std::array<unsigned char, 1024> bytes;

    GuestFile() { bytes.fill(Pattern); }

    void* Get() { return bytes.data(); }

    bool Untouched() const {
        return std::all_of(bytes.begin(), bytes.end(), [](unsigned char value) { return value == Pattern; });
    }
};

struct FilterLog {
    int calls = 0;
    std::int64_t firstChannels = 0;
    std::int64_t lastChannels = 0;
    std::int64_t samples = 0;
};

void Halve(float** pcm, std::int64_t channels, std::int64_t samples) {
    for (std::int64_t channel = 0; channel < channels; ++channel)
        for (std::int64_t index = 0; index < samples; ++index) pcm[channel][index] *= 0.5f;
}

void APS5_VABI GuestHalve(float** pcm, std::int64_t channels, std::int64_t samples, void* param) {
    auto* log = static_cast<FilterLog*>(param);
    if (log->calls++ == 0) log->firstChannels = channels;
    log->lastChannels = channels;
    log->samples += samples;
    Halve(pcm, channels, samples);
}

void HostHalve(float** pcm, long channels, long samples, void*) {
    Halve(pcm, channels, samples);
}

void AppendPage(std::vector<unsigned char>& out, const ogg_page& page) {
    out.insert(out.end(), page.header, page.header + page.header_len);
    out.insert(out.end(), page.body, page.body + page.body_len);
}

void EncodeLink(std::vector<unsigned char>& out, int serial, int channels, long rate, long samples, const char* title,
                void (*configureHeader)(vorbis_info&) = nullptr) {
    vorbis_info info;
    vorbis_info_init(&info);
    Require(vorbis_encode_init_vbr(&info, channels, rate, 0.1f) == 0);
    vorbis_comment comment;
    vorbis_comment_init(&comment);
    vorbis_comment_add_tag(&comment, "TITLE", title);
    vorbis_comment_add_tag(&comment, "ARTIST", "AnyPS5");
    vorbis_dsp_state dsp;
    Require(vorbis_analysis_init(&dsp, &info) == 0);
    vorbis_block block;
    vorbis_block_init(&dsp, &block);
    ogg_stream_state stream;
    ogg_stream_init(&stream, serial);
    ogg_packet identification;
    ogg_packet comments;
    ogg_packet codebooks;
    const vorbis_info encoderInfo = info;
    if (configureHeader) configureHeader(info);
    Require(vorbis_analysis_headerout(&dsp, &comment, &identification, &comments, &codebooks) == 0);
    info = encoderInfo;
    ogg_stream_packetin(&stream, &identification);
    ogg_stream_packetin(&stream, &comments);
    ogg_stream_packetin(&stream, &codebooks);
    ogg_page page;
    while (ogg_stream_flush(&stream, &page) != 0) AppendPage(out, page);
    for (long done = 0;;) {
        const long count = std::min(1024L, samples - done);
        if (count > 0) {
            float** buffer = vorbis_analysis_buffer(&dsp, static_cast<int>(count));
            for (int channel = 0; channel < channels; ++channel) {
                const double frequency = 220.0 * (channel + 1) + 37.0 * serial / 1e9;
                for (long index = 0; index < count; ++index) {
                    buffer[channel][index] = static_cast<float>(0.3 * std::sin(6.283185307179586 * frequency * static_cast<double>(done + index) / static_cast<double>(rate)));
                }
            }
        }
        vorbis_analysis_wrote(&dsp, static_cast<int>(count));
        done += count;
        while (vorbis_analysis_blockout(&dsp, &block) == 1) {
            vorbis_analysis(&block, nullptr);
            vorbis_bitrate_addblock(&block);
            ogg_packet packet;
            while (vorbis_bitrate_flushpacket(&dsp, &packet) == 1) {
                ogg_stream_packetin(&stream, &packet);
                while (ogg_stream_pageout_fill(&stream, &page, 1024) != 0) AppendPage(out, page);
            }
        }
        if (count == 0) break;
    }
    while (ogg_stream_flush(&stream, &page) != 0) AppendPage(out, page);
    ogg_stream_clear(&stream);
    vorbis_block_clear(&block);
    vorbis_dsp_clear(&dsp);
    vorbis_comment_clear(&comment);
    vorbis_info_clear(&info);
}

std::int64_t RequireSameRead(void* vf, OggVorbis_File& reference, int bigEndian = 0, int word = 2, int isSigned = 1) {
    std::array<char, 4096> guest{};
    std::array<char, 4096> host{};
    int guestStream = -1;
    int hostStream = -1;
    const std::int64_t got = sceVorbisDecRead(vf, guest.data(), static_cast<int>(guest.size()), bigEndian, word, isSigned, &guestStream);
    const long expected = ov_read(&reference, host.data(), static_cast<int>(host.size()), bigEndian, word, isSigned, &hostStream);
    Require(got == expected);
    Require(got <= 0 || (guestStream == hostStream && std::memcmp(guest.data(), host.data(), static_cast<std::size_t>(got)) == 0));
    return got;
}

std::int64_t DecodeTogether(void* vf, OggVorbis_File& reference) {
    std::int64_t total = 0;
    for (;;) {
        const std::int64_t got = RequireSameRead(vf, reference);
        Require(got >= 0 || got == OV_HOLE);
        if (got == 0) return total;
        if (got > 0) total += got;
    }
}

void RequireSameTells(void* vf, OggVorbis_File& reference) {
    Require(sceVorbisDecPcmTell(vf) == ov_pcm_tell(&reference));
    Require(sceVorbisDecRawTell(vf) == ov_raw_tell(&reference));
    Require(sceVorbisDecTimeTell(vf) == ov_time_tell(&reference));
}

void TestSeekable(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    GuestFile probe;
    void* vf = guest.Get();
    Source source{&stream};
    source.probe = probe.Get();
    Require(sceVorbisDecOpenCallbacks(&source, vf, nullptr, 0, SeekableCallbacks) == 0);
    Require(source.probed == 0 && source.closes == 0);
    Source referenceSource{&stream};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&referenceSource, &reference, nullptr, 0, HostSeekableCallbacks) == 0);

    Require(sceVorbisDecStreams(vf) == 2 && sceVorbisDecSeekable(vf) == 1);
    Require(sceVorbisDecSerialNumber(vf, 0) == FirstSerial && sceVorbisDecSerialNumber(vf, 1) == SecondSerial);
    Require(sceVorbisDecSerialNumber(vf, -1) == FirstSerial && sceVorbisDecSerialNumber(vf, 7) == SecondSerial);
    Require(sceVorbisDecPcmTotal(vf, 0) == FirstSamples && sceVorbisDecPcmTotal(vf, 1) == SecondSamples);
    Require(sceVorbisDecPcmTotal(vf, -1) == FirstSamples + SecondSamples && sceVorbisDecPcmTotal(vf, 2) == OV_EINVAL);
    Require(sceVorbisDecRawTotal(vf, -1) == ov_raw_total(&reference, -1) && sceVorbisDecRawTotal(vf, -1) > 0);
    Require(sceVorbisDecRawTotal(vf, 0) == ov_raw_total(&reference, 0) && sceVorbisDecRawTotal(vf, 1) == ov_raw_total(&reference, 1));
    Require(sceVorbisDecTimeTotal(vf, 0) == 1.0 && sceVorbisDecTimeTotal(vf, 1) == 0.5 && sceVorbisDecTimeTotal(vf, -1) == 1.5);
    Require(sceVorbisDecBitrate(vf, -1) == ov_bitrate(&reference, -1) && sceVorbisDecBitrate(vf, 1) == ov_bitrate(&reference, 1));
    Require(sceVorbisDecBitrate(vf, -1) > 0 && sceVorbisDecBitrate(vf, 2) == OV_EINVAL);
    Require(sceVorbisDecBitrateInstant(vf) == OV_FALSE);

    GuestInfo* first = sceVorbisDecInfo(vf, 0);
    GuestInfo* second = sceVorbisDecInfo(vf, 1);
    Require(first && second && first != second && sceVorbisDecInfo(vf, 0) == first);
    Require(sceVorbisDecInfo(vf, -1) == first && sceVorbisDecInfo(vf, 2) == nullptr);
    Require(first->version == 0 && first->channels == FirstChannels && first->rate == FirstRate);
    Require(second->version == 0 && second->channels == SecondChannels && second->rate == SecondRate);
    for (int link = 0; link < 2; ++link) {
        const GuestInfo* info = sceVorbisDecInfo(vf, link);
        const vorbis_info* host = ov_info(&reference, link);
        Require(info->bitrate_upper == host->bitrate_upper && info->bitrate_nominal == host->bitrate_nominal);
        Require(info->bitrate_lower == host->bitrate_lower && info->bitrate_window == host->bitrate_window && info->codec_setup != nullptr);
    }
    const GuestComment* comment = sceVorbisDecComment(vf, 1);
    Require(comment && comment->comments == 2 && comment->comment_lengths[0] == 12 && comment->comment_lengths[1] == 13);
    Require(std::strcmp(comment->user_comments[0], "TITLE=second") == 0 && std::strcmp(comment->user_comments[1], "ARTIST=AnyPS5") == 0);
    Require(std::strcmp(comment->vendor, ov_comment(&reference, 1)->vendor) == 0);
    Require(sceVorbisDecComment(vf, -1) == sceVorbisDecComment(vf, 0) && sceVorbisDecComment(vf, 2) == nullptr);
    Require(std::strcmp(sceVorbisDecComment(vf, 0)->user_comments[0], "TITLE=first") == 0);

    const std::int64_t firstRead = RequireSameRead(vf, reference);
    Require(firstRead > 0 && sceVorbisDecBitrateInstant(vf) == ov_bitrate_instant(&reference));
    Require(sceVorbisDecInfo(vf, -1) == first);
    Require(firstRead + DecodeTogether(vf, reference) == DecodedBytes);
    Require(sceVorbisDecPcmTell(vf) == FirstSamples + SecondSamples && sceVorbisDecTimeTell(vf) == 1.5);
    RequireSameTells(vf, reference);
    Require(sceVorbisDecInfo(vf, -1) == second && sceVorbisDecSerialNumber(vf, -1) == SecondSerial);

    Require(sceVorbisDecPcmSeek(vf, 0) == 0 && ov_pcm_seek(&reference, 0) == 0);
    Require(DecodeTogether(vf, reference) == DecodedBytes);

    Require(sceVorbisDecPcmSeek(vf, 1000) == 0 && ov_pcm_seek(&reference, 1000) == 0);
    Require(sceVorbisDecPcmTell(vf) == 1000);
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && RequireSameRead(vf, reference, 1, 2, 0) > 0 && RequireSameRead(vf, reference, 0, 1, 0) > 0);
    Require(sceVorbisDecPcmSeekPage(vf, FirstSamples + 3000) == ov_pcm_seek_page(&reference, FirstSamples + 3000));
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && sceVorbisDecInfo(vf, -1) == second);
    Require(sceVorbisDecTimeSeek(vf, 0.25) == 0 && ov_time_seek(&reference, 0.25) == 0);
    Require(sceVorbisDecPcmTell(vf) == FirstRate / 4);
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && sceVorbisDecInfo(vf, -1) == first);
    Require(sceVorbisDecTimeSeekPage(vf, 1.2) == ov_time_seek_page(&reference, 1.2));
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0);
    const auto middle = static_cast<std::int64_t>(stream.size() / 2);
    Require(sceVorbisDecRawSeek(vf, middle) == 0 && ov_raw_seek(&reference, middle) == 0);
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0);

    Require(sceVorbisDecPcmSeekLap(vf, 5000) == 0 && ov_pcm_seek_lap(&reference, 5000) == 0);
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecPcmSeekPageLap(vf, 30000) == ov_pcm_seek_page_lap(&reference, 30000));
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecRawSeekLap(vf, middle / 2) == ov_raw_seek_lap(&reference, middle / 2));
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecTimeSeekLap(vf, 1.1) == 0 && ov_time_seek_lap(&reference, 1.1) == 0);
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && sceVorbisDecInfo(vf, -1) == second);
    Require(sceVorbisDecTimeSeekPageLap(vf, 0.75) == ov_time_seek_page_lap(&reference, 0.75));
    RequireSameTells(vf, reference);
    Require(RequireSameRead(vf, reference) > 0 && sceVorbisDecInfo(vf, -1) == first);

    Require(sceVorbisDecPcmSeek(vf, -1) == OV_EINVAL && sceVorbisDecPcmSeek(vf, FirstSamples + SecondSamples + 1) == OV_EINVAL);
    Require(sceVorbisDecTimeSeek(vf, -0.5) == OV_EINVAL && sceVorbisDecTimeSeek(vf, 2.0) == OV_EINVAL);
    Require(sceVorbisDecRawSeek(vf, -1) == OV_EINVAL && sceVorbisDecRawSeek(vf, middle * 3) == OV_EINVAL);

    Require(source.closes == 0 && sceVorbisDecClear(vf) == 0 && source.closes == 1);
    Require(sceVorbisDecStreams(vf) == 0 && sceVorbisDecInfo(vf, 0) == nullptr && sceVorbisDecPcmTell(vf) == OV_EINVAL);
    Require(sceVorbisDecClear(vf) == 0 && source.closes == 1);
    Require(ov_clear(&reference) == 0 && referenceSource.closes == 1);
    Require(source.probed == 0 && guest.Untouched() && probe.Untouched());
}

void TestWideStreamPositions(const std::vector<unsigned char>& stream, std::size_t gapSize) {
    Source compact{&stream};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&compact, &reference, nullptr, 0, HostSeekableCallbacks) == 0);
    const auto lastPage = ov_raw_total(&reference, 0);
    Require(lastPage > 0 && static_cast<std::size_t>(lastPage) + 4 <= stream.size());
    Require(std::memcmp(stream.data() + lastPage, "OggS", 4) == 0);

    Source source{&stream};
    source.gapStart = static_cast<std::size_t>(lastPage);
    source.gapSize = gapSize;
    const auto wideLastPage = lastPage + static_cast<std::int64_t>(source.gapSize);
    GuestFile guest;
    void* vf = guest.Get();
    Require(sceVorbisDecOpenCallbacks(&source, vf, nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecSeekable(vf) == 1 && sceVorbisDecRawTotal(vf, 0) == wideLastPage);
    const auto bits = (wideLastPage - reference.dataoffsets[0]) * 8;
    Require(ov_time_total(&reference, 0) == 1.0);
    Require(sceVorbisDecBitrate(vf, 0) == bits);
    Require(sceVorbisDecBitrate(vf, -1) == static_cast<std::int64_t>(static_cast<float>(bits)));
    Require(sceVorbisDecPcmTotal(vf, 0) == FirstSamples);
    Require(RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecRawSeek(vf, wideLastPage) == 0 && ov_raw_seek(&reference, lastPage) == 0);
    Require(sceVorbisDecRawTell(vf) == ov_raw_tell(&reference) + static_cast<std::int64_t>(gapSize));
    Require(sceVorbisDecPcmTell(vf) == ov_pcm_tell(&reference));
    Require(RequireSameRead(vf, reference) >= 0);
    Require(sceVorbisDecRawSeek(vf, 0) == 0 && ov_raw_seek(&reference, 0) == 0);
    Require(RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecClear(vf) == 0 && source.closes == 1);
    Require(ov_clear(&reference) == 0 && guest.Untouched());
}

void TestStreaming(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    void* vf = guest.Get();
    const auto* initial = reinterpret_cast<const char*>(stream.data());
    Source source{&stream, 64};
    Require(sceVorbisDecOpenCallbacks(&source, vf, initial, 64, StreamingCallbacks) == 0);
    Source referenceSource{&stream, 64};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&referenceSource, &reference, initial, 64, HostStreamingCallbacks) == 0);

    Require(sceVorbisDecSeekable(vf) == 0 && sceVorbisDecStreams(vf) == 1);
    Require(sceVorbisDecPcmTotal(vf, -1) == OV_EINVAL && sceVorbisDecRawTotal(vf, 0) == OV_EINVAL && sceVorbisDecTimeTotal(vf, -1) == OV_EINVAL);
    Require(sceVorbisDecRawSeek(vf, 0) == OV_ENOSEEK && sceVorbisDecPcmSeek(vf, 0) == OV_ENOSEEK && sceVorbisDecTimeSeekPage(vf, 0.0) == OV_ENOSEEK);
    Require(sceVorbisDecBitrate(vf, 0) == ov_bitrate(&reference, 0) && sceVorbisDecBitrate(vf, 1) == ov_bitrate(&reference, 1));
    Require(sceVorbisDecSerialNumber(vf, 3) == FirstSerial);
    GuestInfo* info = sceVorbisDecInfo(vf, 0);
    Require(info && info == sceVorbisDecInfo(vf, 5) && info == sceVorbisDecInfo(vf, -1));
    Require(info->channels == FirstChannels && info->rate == FirstRate);
    const GuestComment* comment = sceVorbisDecComment(vf, 4);
    Require(comment && std::strcmp(comment->user_comments[0], "TITLE=first") == 0);

    Require(DecodeTogether(vf, reference) == DecodedBytes);
    Require(info->channels == SecondChannels && info->rate == SecondRate && sceVorbisDecInfo(vf, 0) == info);
    Require(std::strcmp(comment->user_comments[0], "TITLE=second") == 0);
    Require(sceVorbisDecSerialNumber(vf, 0) == SecondSerial);
    RequireSameTells(vf, reference);
    Require(sceVorbisDecClear(vf) == 0 && source.closes == 1);
    Require(ov_clear(&reference) == 0 && referenceSource.closes == 1);
    Require(guest.Untouched());
}

void TestFloatAndFilter(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    void* vf = guest.Get();
    Source source{&stream};
    Require(sceVorbisDecOpenCallbacks(&source, vf, nullptr, 0, SeekableCallbacks) == 0);
    Source referenceSource{&stream};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&referenceSource, &reference, nullptr, 0, HostSeekableCallbacks) == 0);

    for (int round = 0; round < 6; ++round) {
        float** pcm = nullptr;
        float** hostPcm = nullptr;
        int guestStream = -1;
        int hostStream = -1;
        const std::int64_t got = sceVorbisDecReadFloat(vf, &pcm, 300, &guestStream);
        const long expected = ov_read_float(&reference, &hostPcm, 300, &hostStream);
        Require(got == expected && got > 0 && got <= 300 && guestStream == hostStream && guestStream == 0);
        for (int channel = 0; channel < FirstChannels; ++channel) {
            Require(std::memcmp(pcm[channel], hostPcm[channel], static_cast<std::size_t>(got) * sizeof(float)) == 0);
        }
    }
    Require(sceVorbisDecReadFloat(vf, nullptr, 50, nullptr) == ov_read_float(&reference, nullptr, 50, nullptr));
    RequireSameTells(vf, reference);

    FilterLog log;
    std::int64_t total = 0;
    for (;;) {
        std::array<char, 4096> guestBytes{};
        std::array<char, 4096> hostBytes{};
        int guestStream = -1;
        int hostStream = -1;
        const std::int64_t got = sceVorbisDecReadFilter(vf, guestBytes.data(), static_cast<int>(guestBytes.size()), 0, 2, 1, &guestStream, GuestHalve, &log);
        const long expected = ov_read_filter(&reference, hostBytes.data(), static_cast<int>(hostBytes.size()), 0, 2, 1, &hostStream, HostHalve, nullptr);
        Require(got == expected && got >= 0);
        if (got == 0) break;
        Require(guestStream == hostStream && std::memcmp(guestBytes.data(), hostBytes.data(), static_cast<std::size_t>(got)) == 0);
        total += got;
    }
    Require(total > 0 && log.calls > 0 && log.samples > 0 && log.firstChannels == FirstChannels && log.lastChannels == SecondChannels);

    Require(sceVorbisDecPcmSeek(vf, 0) == 0 && ov_pcm_seek(&reference, 0) == 0);
    std::array<char, 4096> filtered{};
    std::array<char, 4096> plain{};
    int bitstream = -1;
    const int calls = log.calls;
    const std::int64_t got = sceVorbisDecReadFilter(vf, filtered.data(), static_cast<int>(filtered.size()), 0, 2, 1, &bitstream, nullptr, &log);
    Require(got > 0 && got == ov_read(&reference, plain.data(), static_cast<int>(plain.size()), 0, 2, 1, &bitstream));
    Require(std::memcmp(filtered.data(), plain.data(), static_cast<std::size_t>(got)) == 0 && log.calls == calls);
    Require(sceVorbisDecClear(vf) == 0 && source.closes == 1 && ov_clear(&reference) == 0);
    Require(guest.Untouched());
}

void TestHalfrate(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    void* vf = guest.Get();
    Source source{&stream};
    Require(sceVorbisDecOpenCallbacks(&source, vf, nullptr, 0, SeekableCallbacks) == 0);
    Source referenceSource{&stream};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&referenceSource, &reference, nullptr, 0, HostSeekableCallbacks) == 0);

    Require(sceVorbisDecHalfrateP(vf) == 0);
    Require(RequireSameRead(vf, reference) > 0 && RequireSameRead(vf, reference) > 0);
    Require(sceVorbisDecHalfrate(vf, 1) == 0 && ov_halfrate(&reference, 1) == 0);
    Require(sceVorbisDecHalfrateP(vf) == 1 && ov_halfrate_p(&reference) == 1);
    RequireSameTells(vf, reference);
    const std::int64_t half = DecodeTogether(vf, reference);
    Require(half > 0 && half < DecodedBytes / 2);
    RequireSameTells(vf, reference);
    Require(sceVorbisDecPcmTell(vf) > FirstSamples);
    Require(sceVorbisDecHalfrate(vf, 0) == 0 && sceVorbisDecHalfrateP(vf) == 0);
    Require(sceVorbisDecClear(vf) == 0 && source.closes == 1 && ov_clear(&reference) == 0);
    Require(guest.Untouched());
}

void TestCrossLap(const std::vector<unsigned char>& stream) {
    GuestFile first;
    GuestFile second;
    GuestFile closed;
    GuestFile otherClosed;
    Source firstSource{&stream};
    Source secondSource{&stream};
    Require(sceVorbisDecOpenCallbacks(&secondSource, second.Get(), nullptr, 0, SeekableCallbacks) == 0);
    firstSource.probe = second.Get();
    Require(sceVorbisDecOpenCallbacks(&firstSource, first.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(firstSource.probed == 2);
    Source firstReferenceSource{&stream};
    Source secondReferenceSource{&stream};
    OggVorbis_File firstReference{};
    OggVorbis_File secondReference{};
    Require(ov_open_callbacks(&firstReferenceSource, &firstReference, nullptr, 0, HostSeekableCallbacks) == 0);
    Require(ov_open_callbacks(&secondReferenceSource, &secondReference, nullptr, 0, HostSeekableCallbacks) == 0);

    Require(RequireSameRead(first.Get(), firstReference) > 0 && RequireSameRead(first.Get(), firstReference) > 0);
    Require(sceVorbisDecPcmSeek(second.Get(), FirstSamples + 2000) == 0 && ov_pcm_seek(&secondReference, FirstSamples + 2000) == 0);
    Require(sceVorbisDecCrossLap(first.Get(), second.Get()) == 0 && ov_crosslap(&firstReference, &secondReference) == 0);
    for (int round = 0; round < 3; ++round) {
        Require(RequireSameRead(second.Get(), secondReference) > 0);
        Require(RequireSameRead(first.Get(), firstReference) > 0);
    }
    RequireSameTells(first.Get(), firstReference);
    RequireSameTells(second.Get(), secondReference);
    Require(sceVorbisDecCrossLap(first.Get(), first.Get()) == 0);
    Require(sceVorbisDecCrossLap(first.Get(), closed.Get()) == OV_EINVAL && sceVorbisDecCrossLap(closed.Get(), second.Get()) == OV_EINVAL);
    Require(sceVorbisDecCrossLap(closed.Get(), otherClosed.Get()) == OV_EINVAL && sceVorbisDecCrossLap(closed.Get(), closed.Get()) == 0);
    Require(sceVorbisDecCrossLap(nullptr, nullptr) == 0);
    OggVorbis_File zeroed{};
    Require(sceVorbisDecCrossLap(closed.Get(), nullptr) == OV_EINVAL && ov_crosslap(&zeroed, nullptr) == OV_EINVAL);
    Require(Throws<std::invalid_argument>([&] { sceVorbisDecCrossLap(first.Get(), nullptr); }));
    Require(Throws<std::invalid_argument>([&] { sceVorbisDecCrossLap(nullptr, closed.Get()); }));
    Require(sceVorbisDecClear(first.Get()) == 0 && sceVorbisDecClear(second.Get()) == 0);
    Require(firstSource.closes == 1 && secondSource.closes == 1);
    Require(ov_clear(&firstReference) == 0 && ov_clear(&secondReference) == 0);
    Require(first.Untouched() && second.Untouched() && closed.Untouched() && otherClosed.Untouched());
}

void TestNeverOpened() {
    GuestFile guest;
    void* vf = guest.Get();
    Require(sceVorbisDecStreams(vf) == 0 && sceVorbisDecSeekable(vf) == 0);
    Require(sceVorbisDecSerialNumber(vf, -1) == 0 && sceVorbisDecSerialNumber(vf, 0) == 0 && sceVorbisDecSerialNumber(vf, 3) == 0);
    Require(sceVorbisDecBitrate(vf, -1) == OV_EINVAL && sceVorbisDecBitrate(vf, 0) == OV_EINVAL && sceVorbisDecBitrateInstant(vf) == OV_EINVAL);
    Require(sceVorbisDecRawTotal(vf, -1) == OV_EINVAL && sceVorbisDecPcmTotal(vf, 0) == OV_EINVAL && sceVorbisDecTimeTotal(vf, -1) == OV_EINVAL);
    Require(sceVorbisDecRawSeek(vf, 0) == OV_EINVAL && sceVorbisDecPcmSeek(vf, 0) == OV_EINVAL && sceVorbisDecPcmSeekPage(vf, 0) == OV_EINVAL);
    Require(sceVorbisDecTimeSeek(vf, 0.0) == OV_EINVAL && sceVorbisDecTimeSeekPage(vf, 0.0) == OV_EINVAL);
    Require(sceVorbisDecRawSeekLap(vf, 0) == OV_EINVAL && sceVorbisDecPcmSeekLap(vf, 0) == OV_EINVAL && sceVorbisDecPcmSeekPageLap(vf, 0) == OV_EINVAL);
    Require(sceVorbisDecTimeSeekLap(vf, 0.0) == OV_EINVAL && sceVorbisDecTimeSeekPageLap(vf, 0.0) == OV_EINVAL);
    Require(sceVorbisDecRawTell(vf) == OV_EINVAL && sceVorbisDecPcmTell(vf) == OV_EINVAL && sceVorbisDecTimeTell(vf) == OV_EINVAL);
    Require(sceVorbisDecInfo(vf, -1) == nullptr && sceVorbisDecInfo(vf, 0) == nullptr);
    Require(sceVorbisDecComment(vf, -1) == nullptr && sceVorbisDecComment(vf, 0) == nullptr);
    std::array<char, 64> buffer{};
    int bitstream = 7;
    Require(sceVorbisDecRead(vf, buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) == OV_EINVAL && bitstream == 7);
    float** pcm = nullptr;
    Require(sceVorbisDecReadFloat(vf, &pcm, 64, &bitstream) == OV_EINVAL && pcm == nullptr && bitstream == 7);
    FilterLog log;
    Require(sceVorbisDecReadFilter(vf, buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream, GuestHalve, &log) == OV_EINVAL);
    Require(log.calls == 0 && bitstream == 7);
    Require(sceVorbisDecHalfrate(vf, 1) == OV_EINVAL && sceVorbisDecHalfrateP(vf) == OV_EINVAL);
    Require(sceVorbisDecClear(vf) == 0 && sceVorbisDecClear(nullptr) == 0);
    Require(guest.Untouched());

    Source source;
    Require(Throws<std::invalid_argument>([&] { sceVorbisDecOpenCallbacks(&source, nullptr, nullptr, 0, SeekableCallbacks); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecStreams(nullptr); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecInfo(nullptr, 0); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecPcmSeek(nullptr, 0); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecComment(nullptr, 0); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecPcmTell(nullptr); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecTimeTotal(nullptr, 0); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecTimeTell(nullptr); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecPcmTotal(nullptr, 0); }));
    Require(Throws<std::invalid_argument>([] { sceVorbisDecBitrate(nullptr, 0); }));
    float** nullPcm = nullptr;
    Require(Throws<std::invalid_argument>([&] { sceVorbisDecReadFloat(nullptr, &nullPcm, 64, &bitstream); }));
}

void TestFailedOpens(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    void* vf = guest.Get();
    std::vector<unsigned char> noise(8192);
    std::uint32_t state = 0x2545f491;
    for (auto& value : noise) {
        state = state * 1664525u + 1013904223u;
        value = static_cast<unsigned char>(state >> 24);
    }
    Source noiseSource{&noise};
    Require(sceVorbisDecOpenCallbacks(&noiseSource, vf, nullptr, 0, SeekableCallbacks) == OV_ENOTVORBIS);
    Require(noiseSource.closes == 0 && sceVorbisDecStreams(vf) == 0 && sceVorbisDecInfo(vf, 0) == nullptr);
    Require(sceVorbisDecClear(vf) == 0 && noiseSource.closes == 0);

    Source untold{&stream};
    constexpr GuestCallbacks NoTell{GuestRead, GuestSeek, GuestClose, nullptr};
    Require(sceVorbisDecOpenCallbacks(&untold, vf, nullptr, 0, NoTell) == OV_EINVAL);
    Require(untold.closes == 0 && sceVorbisDecStreams(vf) == 0 && sceVorbisDecClear(vf) == 0 && untold.closes == 0);

    constexpr GuestCallbacks NoRead{nullptr, GuestSeek, GuestClose, GuestTell};
    Source unread{&stream};
    OggVorbis_File reference{};
    const ov_callbacks hostNoRead{nullptr, HostSeek, HostClose, HostTell};
    Require(sceVorbisDecOpenCallbacks(&unread, vf, nullptr, 0, NoRead) == ov_open_callbacks(&unread, &reference, nullptr, 0, hostNoRead));
    Require(unread.closes == 0 && sceVorbisDecStreams(vf) == 0);

    Require(sceVorbisDecOpenCallbacks(nullptr, vf, nullptr, 0, SeekableCallbacks) == OV_ENOTVORBIS);

    Source previous{&stream};
    Source next{&stream};
    Require(sceVorbisDecOpenCallbacks(&previous, vf, nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecOpenCallbacks(&next, vf, nullptr, 0, StreamingCallbacks) == 0);
    Require(previous.closes == 0 && sceVorbisDecSeekable(vf) == 0 && sceVorbisDecStreams(vf) == 1);
    Require(sceVorbisDecClear(vf) == 0 && previous.closes == 0 && next.closes == 1);

    Source unsized{&stream};
    Require(sceVorbisDecOpenCallbacks(&unsized, vf, nullptr, std::int64_t{1} << 32, SeekableCallbacks) == 0);
    Require(sceVorbisDecStreams(vf) == 2 && sceVorbisDecClear(vf) == 0 && unsized.closes == 1);

    const auto* initial = reinterpret_cast<const char*>(stream.data());
    const auto size = static_cast<std::int64_t>(stream.size());
    Require(sceVorbisDecOpenCallbacks(nullptr, vf, initial, size, SeekableCallbacks) == 0);
    Require(ov_open_callbacks(nullptr, &reference, initial, static_cast<long>(size), HostSeekableCallbacks) == 0);
    Require(sceVorbisDecSeekable(vf) == 0 && DecodeTogether(vf, reference) == DecodedBytes);
    Require(sceVorbisDecClear(vf) == 0 && ov_clear(&reference) == 0);
    Require(guest.Untouched());
}

void TestThrowingCallbacks(const std::vector<unsigned char>& stream) {
    GuestFile guest;
    Source source{&stream};
    Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), nullptr, 0, SeekableCallbacks) == 0);
    std::array<char, 4096> buffer{};
    int bitstream = -1;
    source.throwOnRead = true;
    bool threw = false;
    for (int call = 0; call < 1024 && !threw; ++call) {
        threw = Throws<std::runtime_error>([&] { sceVorbisDecRead(guest.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream); });
    }
    Require(threw);
    source.throwOnRead = false;
    source.throwOnClose = true;
    Require(Throws<std::runtime_error>([&] { sceVorbisDecClear(guest.Get()); }));
    Require(source.closes == 1 && sceVorbisDecStreams(guest.Get()) == 0);
    Require(sceVorbisDecClear(guest.Get()) == 0 && source.closes == 1);
    Require(guest.Untouched());
}

void TestStreamingBitrates() {
    std::vector<unsigned char> stream;
    EncodeLink(stream, FirstSerial, FirstChannels, FirstRate, FirstSamples, "wide rates", [](vorbis_info& header) {
        header.rate = 2000000000;
        header.bitrate_upper = 2000000000;
        header.bitrate_nominal = 0;
        header.bitrate_lower = 1500000000;
    });
    GuestFile guest;
    Source source{&stream};
    Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), nullptr, 0, StreamingCallbacks) == 0);
    Require(sceVorbisDecBitrate(guest.Get(), 0) == 1750000000);
    Require(sceVorbisDecBitrate(guest.Get(), -1) == 1750000000);

    Source referenceSource{&stream};
    OggVorbis_File reference{};
    Require(ov_open_callbacks(&referenceSource, &reference, nullptr, 0, HostStreamingCallbacks) == 0);
    bool wide = false;
    while (RequireSameRead(guest.Get(), reference) > 0) {
        if (reference.samptrack == 0) continue;
        const auto expected = static_cast<std::int64_t>(reference.bittrack / reference.samptrack * reference.vi->rate + 0.5);
        Require(sceVorbisDecBitrateInstant(guest.Get()) == expected);
        Require(sceVorbisDecBitrateInstant(guest.Get()) == OV_FALSE);
        if (expected > INT32_MAX) {
            wide = true;
            break;
        }
        Require(ov_bitrate_instant(&reference) == expected);
    }
    Require(wide);
    Require(sceVorbisDecClear(guest.Get()) == 0 && ov_clear(&reference) == 0);
}

void TestBitrateHalfTies() {
    constexpr long rate = 8192;
    constexpr long samples = 16 * rate;
    std::array<bool, 2> tested{};
    for (int candidate = 0; candidate < 16 && !(tested[0] && tested[1]); ++candidate) {
        std::vector<unsigned char> stream;
        EncodeLink(stream, 1 + candidate * 97000000, 1, rate, samples, "bitrate");
        Source host{&stream};
        OggVorbis_File reference{};
        Require(ov_open_callbacks(&host, &reference, nullptr, 0, HostSeekableCallbacks) == 0);
        Require(ov_time_total(&reference, 0) == 16.0);
        const auto bytes = reference.offsets[1] - reference.dataoffsets[0];
        Require(ov_clear(&reference) == 0);
        if (bytes % 2 == 0) continue;
        const auto lower = bytes / 2;
        const auto parity = lower % 2;
        if (tested[parity]) continue;

        GuestFile guest;
        Source source{&stream};
        Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), nullptr, 0, SeekableCallbacks) == 0);
        const auto expected = lower + parity;
        for (const int link : {-1, 0}) {
            const auto bitrate = sceVorbisDecBitrate(guest.Get(), link);
            if (bitrate != expected)
                std::fprintf(stderr, "Bitrate for link %d: %lld, expected %lld from %lld bytes in 16 seconds\n",
                             link, static_cast<long long>(bitrate), static_cast<long long>(expected),
                             static_cast<long long>(bytes));
            Require(bitrate == expected);
        }
        Require(sceVorbisDecClear(guest.Get()) == 0);
        tested[parity] = true;
    }
    Require(tested[0] && tested[1]);
}

struct GuardedPages {
    std::size_t pageSize = 4096;
    unsigned char* base = nullptr;

    GuardedPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
        DWORD previous = 0;
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_READONLY, &previous) != 0);
        Require(VirtualProtect(base + pageSize * 2, pageSize, PAGE_NOACCESS, &previous) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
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

    int* ReadOnlyInt() const { return reinterpret_cast<int*>(base + pageSize); }
    int* NoAccessInt() const { return reinterpret_cast<int*>(base + pageSize * 2); }
    int* StraddlingInt() const { return reinterpret_cast<int*>(base + pageSize - sizeof(int) / 2); }
};

void TestDecodePriority(const std::vector<unsigned char>& stream) {
    GuestFile first;
    GuestFile second;
    GuestFile unopened;
    int priority = -1;

    Require(sceVorbisDecGetDecodePriority(nullptr, &priority) == OV_EINVAL && priority == -1);
    Require(sceVorbisDecGetDecodePriority(unopened.Get(), &priority) == OV_EINVAL && priority == -1);
    Require(sceVorbisDecGetDecodePriority(unopened.Get(), nullptr) == OV_EINVAL);
    Require(sceVorbisDecSetDecodePriority(nullptr, 40) == OV_EINVAL);
    Require(sceVorbisDecSetDecodePriority(unopened.Get(), 40) == OV_EINVAL);

    Source firstSource{&stream};
    Source secondSource{&stream};
    Require(sceVorbisDecOpenCallbacks(&firstSource, first.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecOpenCallbacks(&secondSource, second.Get(), nullptr, 0, SeekableCallbacks) == 0);

    Require(sceVorbisDecGetDecodePriority(first.Get(), nullptr) == OV_EINVAL);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 40);
    Require(sceVorbisDecGetDecodePriority(second.Get(), &priority) == 0 && priority == 40);

    Require(sceVorbisDecSetDecodePriority(first.Get(), 20) == 0);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 20);
    Require(sceVorbisDecGetDecodePriority(second.Get(), &priority) == 0 && priority == 40);

    Require(sceVorbisDecSetDecodePriority(first.Get(), 100) == 0);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 100);

    Require(sceVorbisDecSetDecodePriority(second.Get(), 65) == 0);
    Require(sceVorbisDecGetDecodePriority(second.Get(), &priority) == 0 && priority == 65);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 100);

    for (const int invalid : {19, 101, 0, -1, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
        Require(sceVorbisDecSetDecodePriority(first.Get(), invalid) == OV_EINVAL);
        Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 100);
    }

    GuardedPages pages;
    errno = ENOENT;
    Require(sceVorbisDecGetDecodePriority(first.Get(), pages.ReadOnlyInt()) == OV_EFAULT);
    Require(errno == ENOENT);
    Require(sceVorbisDecGetDecodePriority(first.Get(), pages.NoAccessInt()) == OV_EFAULT);
    Require(errno == ENOENT);
    Require(sceVorbisDecGetDecodePriority(first.Get(), pages.StraddlingInt()) == OV_EFAULT);
    Require(errno == ENOENT);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 100);

    Source reopenedSource{&stream};
    Require(sceVorbisDecOpenCallbacks(&reopenedSource, first.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == 0 && priority == 40);

    Require(sceVorbisDecClear(first.Get()) == 0);
    Require(sceVorbisDecClear(second.Get()) == 0);
    priority = 77;
    Require(sceVorbisDecGetDecodePriority(first.Get(), &priority) == OV_EINVAL && priority == 77);
    Require(sceVorbisDecSetDecodePriority(first.Get(), 40) == OV_EINVAL);
    Require(first.Untouched() && second.Untouched() && unopened.Untouched());
}

void TestLastDecodeError(const std::vector<unsigned char>& stream) {
    GuestFile first;
    GuestFile second;
    GuestFile streaming;
    GuestFile unopened;

    Require(sceVorbisDecGetLastDecodeError(nullptr) == OV_EINVAL);
    Require(sceVorbisDecGetLastDecodeError(unopened.Get()) == OV_EINVAL);

    Source firstSource{&stream};
    Source secondSource{&stream};
    Source streamSource{&stream};
    Require(sceVorbisDecOpenCallbacks(&firstSource, first.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecOpenCallbacks(&secondSource, second.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecOpenCallbacks(&streamSource, streaming.Get(), nullptr, 0, StreamingCallbacks) == 0);

    Require(sceVorbisDecGetLastDecodeError(first.Get()) == 0);
    Require(sceVorbisDecGetLastDecodeError(second.Get()) == 0);
    Require(sceVorbisDecGetLastDecodeError(streaming.Get()) == 0);

    std::array<char, 4096> buffer{};
    int bitstream = -1;
    Require(sceVorbisDecRead(first.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) > 0);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == 0);

    Require(sceVorbisDecPcmSeek(first.Get(), -1) == OV_EINVAL);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == OV_EINVAL);
    Require(sceVorbisDecGetLastDecodeError(second.Get()) == 0);

    Require(sceVorbisDecPcmTell(first.Get()) >= 0);
    Require(sceVorbisDecInfo(first.Get(), -1) != nullptr);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == OV_EINVAL);

    Require(sceVorbisDecSetDecodePriority(first.Get(), 10) == OV_EINVAL);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == OV_EINVAL);

    Require(sceVorbisDecRead(first.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) > 0);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == 0);

    Require(sceVorbisDecPcmSeek(streaming.Get(), 0) == OV_ENOSEEK);
    Require(sceVorbisDecGetLastDecodeError(streaming.Get()) == OV_ENOSEEK);
    Require(sceVorbisDecRead(streaming.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) > 0);
    Require(sceVorbisDecGetLastDecodeError(streaming.Get()) == 0);

    Require(sceVorbisDecCrossLap(first.Get(), unopened.Get()) == OV_EINVAL);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == OV_EINVAL);
    Require(sceVorbisDecCrossLap(first.Get(), second.Get()) == 0);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == 0);
    Require(sceVorbisDecGetLastDecodeError(second.Get()) == 0);

    std::vector<unsigned char> corrupted = stream;
    std::size_t holeOffset = 0;
    for (std::size_t index = 4096; index + 4 <= corrupted.size(); ++index) {
        if (std::memcmp(corrupted.data() + index, "OggS", 4) == 0) {
            holeOffset = index;
            break;
        }
    }
    Require(holeOffset != 0);
    corrupted[holeOffset] = 'X';
    corrupted[holeOffset + 1] = 'Y';

    GuestFile holeFile;
    Source holeSource{&corrupted};
    Require(sceVorbisDecOpenCallbacks(&holeSource, holeFile.Get(), nullptr, 0, StreamingCallbacks) == 0);
    Require(sceVorbisDecGetLastDecodeError(holeFile.Get()) == 0);
    bool sawHole = false;
    for (int step = 0; step < 512; ++step) {
        const std::int64_t got = sceVorbisDecRead(holeFile.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        if (got == OV_HOLE) {
            sawHole = true;
            Require(sceVorbisDecGetLastDecodeError(holeFile.Get()) == OV_HOLE);
            break;
        }
        Require(got > 0);
        Require(sceVorbisDecGetLastDecodeError(holeFile.Get()) == 0);
    }
    Require(sawHole);

    Source reopenedSource{&stream};
    Require(sceVorbisDecOpenCallbacks(&reopenedSource, holeFile.Get(), nullptr, 0, SeekableCallbacks) == 0);
    Require(sceVorbisDecGetLastDecodeError(holeFile.Get()) == 0);

    Require(sceVorbisDecClear(first.Get()) == 0);
    Require(sceVorbisDecClear(second.Get()) == 0);
    Require(sceVorbisDecClear(streaming.Get()) == 0);
    Require(sceVorbisDecClear(holeFile.Get()) == 0);
    Require(sceVorbisDecGetLastDecodeError(first.Get()) == OV_EINVAL);
    Require(first.Untouched() && second.Untouched() && streaming.Untouched() && holeFile.Untouched() && unopened.Untouched());
}

struct ReentrantFilterContext {
    void* innerHandle = nullptr;
    std::int64_t innerBytes = 0;
    int calls = 0;
};

void APS5_VABI GuestReentrantFilter(float**, std::int64_t, std::int64_t, void* param) {
    auto* context = static_cast<ReentrantFilterContext*>(param);
    if (context->calls++ != 0) return;
    std::array<char, 1024> nested{};
    int bitstream = -1;
    context->innerBytes = sceVorbisDecRead(context->innerHandle, nested.data(), static_cast<int>(nested.size()), 0, 2, 1, &bitstream);
}

void WaitGateEntered(ReadGate& gate) {
    std::unique_lock lock(gate.mutex);
    gate.cv.wait(lock, [&] { return gate.entered; });
}

void ReleaseGate(ReadGate& gate) {
    {
        const std::lock_guard lock(gate.mutex);
        gate.release = true;
    }
    gate.cv.notify_all();
}

void WaitThreadStarted(std::atomic<bool>& started) {
    while (!started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
}

void OpenUnbufferedAudioStream(Source& source, void* vf) {
    source.maxReadBytes = 1;
    Require(sceVorbisDecOpenCallbacks(&source, vf, nullptr, 0, StreamingCallbacks) == 0);
    source.maxReadBytes = 0;
}

void TestDecodePriorityScheduling(const std::vector<unsigned char>& stream) {
    {
        GuestFile blocker;
        GuestFile low;
        GuestFile midFirst;
        GuestFile midSecond;
        GuestFile high;
        ReadGate gate;
        OrderRecorder recorder;

        Source blockerSource{&stream};
        Source lowSource{&stream};
        Source midFirstSource{&stream};
        Source midSecondSource{&stream};
        Source highSource{&stream};

        OpenUnbufferedAudioStream(blockerSource, blocker.Get());
        OpenUnbufferedAudioStream(lowSource, low.Get());
        OpenUnbufferedAudioStream(midFirstSource, midFirst.Get());
        OpenUnbufferedAudioStream(midSecondSource, midSecond.Get());
        OpenUnbufferedAudioStream(highSource, high.Get());

        Require(sceVorbisDecSetDecodePriority(low.Get(), 20) == 0);
        Require(sceVorbisDecSetDecodePriority(midFirst.Get(), 60) == 0);
        Require(sceVorbisDecSetDecodePriority(midSecond.Get(), 60) == 0);
        Require(sceVorbisDecSetDecodePriority(high.Get(), 100) == 0);

        gate.armed = true;
        blockerSource.gate = &gate;
        lowSource.recorder = &recorder;
        lowSource.recordTag = 20;
        midFirstSource.recorder = &recorder;
        midFirstSource.recordTag = 61;
        midSecondSource.recorder = &recorder;
        midSecondSource.recordTag = 62;
        highSource.recorder = &recorder;
        highSource.recordTag = 100;

        std::int64_t blockerGot = 0;
        std::int64_t lowGot = 0;
        std::int64_t midFirstGot = 0;
        std::int64_t midSecondGot = 0;
        std::int64_t highGot = 0;
        FilterLog filterLog;

        std::thread blockerThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            blockerGot = sceVorbisDecRead(blocker.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitGateEntered(gate);

        std::atomic<bool> lowStarted{false};
        std::thread lowThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            lowStarted.store(true, std::memory_order_release);
            lowGot = sceVorbisDecRead(low.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(lowStarted);

        std::atomic<bool> midFirstStarted{false};
        std::thread midFirstThread([&] {
            float** pcm = nullptr;
            int bitstream = -1;
            midFirstStarted.store(true, std::memory_order_release);
            midFirstGot = sceVorbisDecReadFloat(midFirst.Get(), &pcm, 512, &bitstream);
        });
        WaitThreadStarted(midFirstStarted);

        std::atomic<bool> midSecondStarted{false};
        std::thread midSecondThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            midSecondStarted.store(true, std::memory_order_release);
            midSecondGot = sceVorbisDecReadFilter(midSecond.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream, GuestHalve, &filterLog);
        });
        WaitThreadStarted(midSecondStarted);

        std::atomic<bool> highStarted{false};
        std::thread highThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            highStarted.store(true, std::memory_order_release);
            highGot = sceVorbisDecRead(high.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(highStarted);

        ReleaseGate(gate);
        blockerThread.join();
        lowThread.join();
        midFirstThread.join();
        midSecondThread.join();
        highThread.join();

        Require(blockerGot > 0 && lowGot > 0 && midFirstGot > 0 && midSecondGot > 0 && highGot > 0);
        Require(filterLog.calls > 0);
        const std::vector<int> expected{100, 61, 62, 20};
        Require(recorder.order == expected);

        Require(sceVorbisDecClear(blocker.Get()) == 0);
        Require(sceVorbisDecClear(low.Get()) == 0);
        Require(sceVorbisDecClear(midFirst.Get()) == 0);
        Require(sceVorbisDecClear(midSecond.Get()) == 0);
        Require(sceVorbisDecClear(high.Get()) == 0);
    }

    {
        GuestFile blocker;
        GuestFile first;
        GuestFile second;
        ReadGate gate;
        OrderRecorder recorder;

        Source blockerSource{&stream};
        Source firstSource{&stream};
        Source secondSource{&stream};

        OpenUnbufferedAudioStream(blockerSource, blocker.Get());
        OpenUnbufferedAudioStream(firstSource, first.Get());
        OpenUnbufferedAudioStream(secondSource, second.Get());

        Require(sceVorbisDecSetDecodePriority(first.Get(), 95) == 0);
        Require(sceVorbisDecSetDecodePriority(second.Get(), 25) == 0);
        Require(sceVorbisDecSetDecodePriority(first.Get(), 25) == 0);
        Require(sceVorbisDecSetDecodePriority(second.Get(), 95) == 0);

        gate.armed = true;
        blockerSource.gate = &gate;
        firstSource.recorder = &recorder;
        firstSource.recordTag = 1;
        secondSource.recorder = &recorder;
        secondSource.recordTag = 2;

        std::int64_t blockerGot = 0;
        std::int64_t firstGot = 0;
        std::int64_t secondGot = 0;

        std::thread blockerThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            blockerGot = sceVorbisDecRead(blocker.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitGateEntered(gate);

        std::atomic<bool> firstStarted{false};
        std::thread firstThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            firstStarted.store(true, std::memory_order_release);
            firstGot = sceVorbisDecRead(first.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(firstStarted);

        std::atomic<bool> secondStarted{false};
        std::thread secondThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            secondStarted.store(true, std::memory_order_release);
            secondGot = sceVorbisDecRead(second.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(secondStarted);

        ReleaseGate(gate);
        blockerThread.join();
        firstThread.join();
        secondThread.join();

        Require(blockerGot > 0 && firstGot > 0 && secondGot > 0);
        const std::vector<int> expected{2, 1};
        Require(recorder.order == expected);

        Require(sceVorbisDecClear(blocker.Get()) == 0);
        Require(sceVorbisDecClear(first.Get()) == 0);
        Require(sceVorbisDecClear(second.Get()) == 0);
    }

    {
        GuestFile blocker;
        GuestFile low;
        GuestFile high;
        ReadGate gate;
        OrderRecorder recorder;

        Source blockerSource{&stream};
        Source lowSource{&stream};
        Source highSource{&stream};

        OpenUnbufferedAudioStream(blockerSource, blocker.Get());
        OpenUnbufferedAudioStream(lowSource, low.Get());
        OpenUnbufferedAudioStream(highSource, high.Get());

        Require(sceVorbisDecSetDecodePriority(low.Get(), 20) == 0);
        Require(sceVorbisDecSetDecodePriority(high.Get(), 100) == 0);

        gate.armed = true;
        blockerSource.gate = &gate;
        blockerSource.throwOnRead = true;
        lowSource.recorder = &recorder;
        lowSource.recordTag = 20;
        highSource.recorder = &recorder;
        highSource.recordTag = 100;

        bool threw = false;
        std::int64_t lowGot = 0;
        std::int64_t highGot = 0;

        std::thread blockerThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            threw = Throws<std::runtime_error>([&] {
                sceVorbisDecRead(blocker.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
            });
        });
        WaitGateEntered(gate);

        std::atomic<bool> lowStarted{false};
        std::thread lowThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            lowStarted.store(true, std::memory_order_release);
            lowGot = sceVorbisDecRead(low.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(lowStarted);

        std::atomic<bool> highStarted{false};
        std::thread highThread([&] {
            std::array<char, 4096> buffer{};
            int bitstream = -1;
            highStarted.store(true, std::memory_order_release);
            highGot = sceVorbisDecRead(high.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream);
        });
        WaitThreadStarted(highStarted);

        ReleaseGate(gate);
        blockerThread.join();
        lowThread.join();
        highThread.join();

        Require(threw && lowGot > 0 && highGot > 0);
        const std::vector<int> expected{100, 20};
        Require(recorder.order == expected);

        Require(sceVorbisDecClear(blocker.Get()) == 0);
        Require(sceVorbisDecClear(low.Get()) == 0);
        Require(sceVorbisDecClear(high.Get()) == 0);
    }

    {
        GuestFile outer;
        GuestFile inner;
        Source outerSource{&stream};
        Source innerSource{&stream};
        Require(sceVorbisDecOpenCallbacks(&outerSource, outer.Get(), nullptr, 0, SeekableCallbacks) == 0);
        Require(sceVorbisDecOpenCallbacks(&innerSource, inner.Get(), nullptr, 0, SeekableCallbacks) == 0);
        Require(sceVorbisDecSetDecodePriority(outer.Get(), 80) == 0);
        Require(sceVorbisDecSetDecodePriority(inner.Get(), 30) == 0);

        ReentrantFilterContext context{inner.Get(), 0, 0};
        std::array<char, 4096> buffer{};
        int bitstream = -1;
        const std::int64_t got = sceVorbisDecReadFilter(outer.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream, GuestReentrantFilter, &context);
        Require(got > 0 && context.calls > 0 && context.innerBytes > 0);

        Require(sceVorbisDecClear(outer.Get()) == 0);
        Require(sceVorbisDecClear(inner.Get()) == 0);
    }
}


class GuardedPage {
public:
    unsigned char* data = nullptr;
    std::size_t size = 0;

    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        data = static_cast<unsigned char*>(VirtualAlloc(nullptr, size * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(data != nullptr);
        DWORD previous = 0;
        Require(VirtualProtect(data + size, size, PAGE_NOACCESS, &previous) != 0);
#else
        const auto pageSize = sysconf(_SC_PAGESIZE);
        Require(pageSize > 0);
        size = static_cast<std::size_t>(pageSize);
        auto* mapping = mmap(nullptr, size * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapping != MAP_FAILED);
        data = static_cast<unsigned char*>(mapping);
        Require(mprotect(data + size, size, PROT_NONE) == 0);
#endif
    }

    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(data, 0, MEM_RELEASE);
#else
        munmap(data, size * 2);
#endif
    }

    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;
};

void TestGuestPointers(const std::vector<unsigned char>& stream) {
    {
        GuestFile guest;
        Source source{&stream};
        errno = 71;
        Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), reinterpret_cast<const char*>(0x10), 64, SeekableCallbacks) == OV_EFAULT);
        Require(errno == 71);
    }

    {
        GuestFile guest;
        Source source{&stream};
        bool threw = false;
        int result = 0;
        errno = 71;
        try {
            result = sceVorbisDecOpenCallbacks(&source, guest.Get(), reinterpret_cast<const char*>(0x10), std::int64_t{1} << 48, SeekableCallbacks);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        Require(!threw && result == OV_EFAULT);
        Require(errno == 71);
    }

    {
        GuestFile guest;
        GuardedPage page;
        const auto prefix = std::min(stream.size(), page.size);
        Source source{&stream, prefix};
        std::memcpy(page.data, stream.data(), prefix);
        Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), reinterpret_cast<const char*>(page.data), static_cast<std::int64_t>(prefix), StreamingCallbacks) == 0);
        Require(sceVorbisDecStreams(guest.Get()) == 1 && sceVorbisDecClear(guest.Get()) == 0);
        errno = 71;
        Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), reinterpret_cast<const char*>(page.data + page.size - 8), 16, SeekableCallbacks) == OV_EFAULT);
        Require(errno == 71);
    }

    {
        GuestFile guest;
        Source source{&stream};
        Require(sceVorbisDecOpenCallbacks(&source, guest.Get(), nullptr, 0, SeekableCallbacks) == 0);
        std::array<char, 256> buffer{};
        int bitstream = 0;

        errno = 71;
        Require(sceVorbisDecRead(guest.Get(), nullptr, static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) == OV_EFAULT);
        Require(errno == 71);

        errno = 71;
        Require(sceVorbisDecRead(guest.Get(), reinterpret_cast<char*>(0x10), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream) == OV_EFAULT);
        Require(errno == 71);

        errno = 71;
        Require(sceVorbisDecRead(guest.Get(), buffer.data(), static_cast<int>(buffer.size()), 0, 2, 1, reinterpret_cast<int*>(0x10)) == OV_EFAULT);
        Require(errno == 71);

        errno = 71;
        Require(sceVorbisDecReadFilter(guest.Get(), nullptr, static_cast<int>(buffer.size()), 0, 2, 1, &bitstream, nullptr, nullptr) == OV_EFAULT);
        Require(errno == 71);

        errno = 71;
        Require(sceVorbisDecReadFilter(guest.Get(), reinterpret_cast<char*>(0x10), static_cast<int>(buffer.size()), 0, 2, 1, &bitstream, nullptr, nullptr) == OV_EFAULT);
        Require(errno == 71);

        float** pcmChannels = nullptr;
        errno = 71;
        Require(sceVorbisDecReadFloat(guest.Get(), reinterpret_cast<float***>(0x10), 64, &bitstream) == OV_EFAULT);
        Require(errno == 71);

        errno = 71;
        Require(sceVorbisDecReadFloat(guest.Get(), &pcmChannels, 64, reinterpret_cast<int*>(0x10)) == OV_EFAULT);
        Require(errno == 71);
        Require(sceVorbisDecPcmTell(guest.Get()) == 0);

        Require(sceVorbisDecClear(guest.Get()) == 0);
    }
}

}

int main() {
    std::vector<unsigned char> stream;
    EncodeLink(stream, FirstSerial, FirstChannels, FirstRate, FirstSamples, "first");
    TestWideStreamPositions(stream, std::size_t{1} << 31);
    TestWideStreamPositions(stream, std::size_t{1} << 32);
    EncodeLink(stream, SecondSerial, SecondChannels, SecondRate, SecondSamples, "second");

    TestSeekable(stream);
    TestStreaming(stream);
    TestFloatAndFilter(stream);
    TestHalfrate(stream);
    TestCrossLap(stream);
    TestNeverOpened();
    TestFailedOpens(stream);
    TestThrowingCallbacks(stream);
    TestStreamingBitrates();
    TestBitrateHalfTies();
    TestDecodePriority(stream);
    TestDecodePriorityScheduling(stream);
    TestLastDecodeError(stream);
    TestGuestPointers(stream);

    std::puts("All VorbisDec guest tests passed");
    return 0;
}
