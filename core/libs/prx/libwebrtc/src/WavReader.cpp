/* Derived from common_audio/wav_file.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/* Derived from common_audio/include/audio_util.h@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/* Derived from rtc_base/system/file_wrapper.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/*
 *  Copyright (c) 2014 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 *  Copyright (c) 2013 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 *  Copyright (c) 2012 The WebRTC project authors. All Rights Reserved.
 *
 *  Use of this source code is governed by a BSD-style license
 *  that can be found in the LICENSE file in the root of the source
 *  tree. An additional intellectual property rights grant can be found
 *  in the file PATENTS.  All contributing project authors may
 *  be found in the AUTHORS file in the root of the source tree.
 */

/*
 * Copyright (c) 2011, The WebRTC project authors. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *   * Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *   * Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in
 *     the documentation and/or other materials provided with the
 *     distribution.
 *
 *   * Neither the name of Google nor the names of its contributors may
 *     be used to endorse or promote products derived from this software
 *     without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestPtr.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

constexpr std::size_t MaxChunkSize = 4096;
constexpr std::int32_t FormatPcm = 1;
constexpr std::int32_t FormatIeeeFloat = 3;
constexpr int SeekSet = 0;
constexpr int SeekCur = 1;

std::uint16_t ReadLe16(const unsigned char* data) {
    return static_cast<std::uint16_t>(data[0] | (static_cast<std::uint16_t>(data[1]) << 8));
}

std::uint32_t ReadLe32(const unsigned char* data) {
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) | (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
}

class ErrnoGuard {
public:
    ErrnoGuard() : savedErrno(errno) {}
    ~ErrnoGuard() { errno = savedErrno; }

private:
    int savedErrno;
};

std::int16_t FloatToS16(float value) {
    value *= 32768.f;
    value = std::min(value, 32767.f);
    value = std::max(value, -32768.f);
    return static_cast<std::int16_t>(value + std::copysign(0.5f, value));
}

WebRtcWavReader CopyInReader(const WebRtcWavReader* reader, const char* function) {
    ErrnoGuard errnoGuard;
    WebRtcWavReader local{};
    if (!GuestPtr<const WebRtcWavReader>(reader).CopyIn(local))
        throw std::invalid_argument(function);
    return local;
}

bool WritableReader(WebRtcWavReader* reader) {
    if (!reader)
        return false;
    ErrnoGuard errnoGuard;
    const GuestArena::HostWrite hostWrite(reader, sizeof(*reader));
    return hostWrite.Open() && GuestWritable_nid_no_patch(reader, sizeof(*reader));
}

void CopyOutReader(WebRtcWavReader* reader, const WebRtcWavReader& local, const char* function) {
    ErrnoGuard errnoGuard;
    if (!GuestPtr<WebRtcWavReader>(reader).CopyOut(local))
        throw std::invalid_argument(function);
}

FileStream* RequireStream(const WebRtcWavReader& reader, const char* function) {
    if (!reader.file.file)
        throw std::invalid_argument(function);
    return reader.file.file;
}

}

extern "C" {

void APS5_VABI _ZN6webrtc9WavReaderC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(WebRtcWavReader* reader, WebRtcStringView filename) {
    constexpr const char* message = "WavReader constructor requires a writable reader and readable filename";
    if (!WritableReader(reader))
        throw std::invalid_argument(message);
    if (filename.size != 0 && !filename.data)
        throw std::invalid_argument(message);
    std::string path(filename.size, '\0');
    std::size_t offset = 0;
    while (offset < filename.size) {
        const std::size_t chunk = std::min<std::size_t>(4096, filename.size - offset);
        ErrnoGuard errnoGuard;
        if (!GuestBytes(filename.data + offset).CopyIn(path.data() + offset, chunk))
            throw std::invalid_argument(message);
        offset += chunk;
    }
    if (path.find('\0') != std::string::npos)
        throw std::runtime_error("WavReader: Failed to open WAV file");
    FileStream* const stream = fopen_nid_postfix(path.c_str(), "rb");
    if (!stream)
        throw std::runtime_error("WavReader: Failed to open WAV file");

    auto fail = [&](const char* reason) -> void {
        fclose_nid_postfix(stream);
        throw std::runtime_error(reason);
    };

    unsigned char riffHeader[12]{};
    if (fread_nid_postfix(riffHeader, 1, sizeof(riffHeader), stream) != sizeof(riffHeader))
        fail("WavReader: Failed to read WAV RIFF header");
    if (std::memcmp(riffHeader, "RIFF", 4) != 0 || std::memcmp(riffHeader + 8, "WAVE", 4) != 0)
        fail("WavReader: Invalid WAV RIFF/WAVE header");
    const std::uint32_t riffSize = ReadLe32(riffHeader + 4);
    if (riffSize < 36)
        fail("WavReader: Invalid WAV RIFF chunk size");
    const std::uint64_t riffEnd = static_cast<std::uint64_t>(riffSize) + 8;

    std::int64_t filePos = 12;
    bool hasFmt = false;
    bool hasData = false;
    std::int32_t format = 0;
    std::size_t numChannels = 0;
    std::int32_t sampleRate = 0;
    std::size_t bytesPerSample = 0;
    std::size_t numSamplesInFile = 0;
    std::int64_t dataStartPos = 0;

    while (!hasData) {
        if (static_cast<std::uint64_t>(filePos) + 8 > riffEnd)
            fail("WavReader: WAV chunk exceeds RIFF size");
        unsigned char chunkHeader[8]{};
        if (fread_nid_postfix(chunkHeader, 1, sizeof(chunkHeader), stream) != sizeof(chunkHeader))
            fail("WavReader: Unexpected EOF while reading WAV chunks");
        filePos += 8;
        const std::uint32_t chunkSize = ReadLe32(chunkHeader + 4);
        if (std::memcmp(chunkHeader, "fmt ", 4) == 0) {
            if (chunkSize < 16)
                fail("WavReader: Invalid fmt chunk size");
            const std::uint64_t fmtExtent = static_cast<std::uint64_t>(chunkSize) + static_cast<std::uint64_t>(chunkSize & 1u);
            if (static_cast<std::uint64_t>(filePos) + fmtExtent > riffEnd)
                fail("WavReader: fmt chunk exceeds RIFF size");
            unsigned char fmt[16]{};
            if (fread_nid_postfix(fmt, 1, sizeof(fmt), stream) != sizeof(fmt))
                fail("WavReader: Failed to read fmt chunk");
            filePos += 16;
            const std::uint16_t audioFormat = ReadLe16(fmt);
            const std::uint16_t channels = ReadLe16(fmt + 2);
            const std::uint32_t rate = ReadLe32(fmt + 4);
            const std::uint32_t byteRate = ReadLe32(fmt + 8);
            const std::uint16_t blockAlign = ReadLe16(fmt + 12);
            const std::uint16_t bitsPerSample = ReadLe16(fmt + 14);
            if (audioFormat != FormatPcm && audioFormat != FormatIeeeFloat)
                fail("WavReader: Unsupported WAV audio format");
            if (channels == 0 || rate == 0 || rate > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
                fail("WavReader: Invalid WAV channel count or sample rate");
            if ((audioFormat == FormatPcm && bitsPerSample != 16) || (audioFormat == FormatIeeeFloat && bitsPerSample != 32))
                fail("WavReader: Unsupported WAV bits per sample");
            const std::size_t sampleBytes = bitsPerSample / 8;
            const std::size_t expectedBlockAlign = static_cast<std::size_t>(channels) * sampleBytes;
            if (blockAlign != expectedBlockAlign || byteRate != static_cast<std::uint64_t>(rate) * expectedBlockAlign)
                fail("WavReader: Inconsistent WAV fmt header fields");
            const std::int64_t remaining = static_cast<std::int64_t>(chunkSize - 16) + static_cast<std::int64_t>(chunkSize & 1u);
            if (remaining > 0) {
                if (fseek_nid_postfix(stream, remaining, SeekCur) != 0)
                    fail("WavReader: Failed to skip extra fmt bytes");
                filePos += remaining;
            }
            format = static_cast<std::int32_t>(audioFormat);
            numChannels = channels;
            sampleRate = static_cast<std::int32_t>(rate);
            bytesPerSample = sampleBytes;
            hasFmt = true;
        } else if (std::memcmp(chunkHeader, "data", 4) == 0) {
            if (!hasFmt)
                fail("WavReader: data chunk encountered before fmt chunk");
            if (static_cast<std::uint64_t>(filePos) + static_cast<std::uint64_t>(chunkSize) > riffEnd)
                fail("WavReader: data chunk exceeds RIFF size");
            if (chunkSize % bytesPerSample != 0)
                fail("WavReader: data chunk size is not a multiple of sample size");
            const std::size_t sampleCount = chunkSize / bytesPerSample;
            if (sampleCount % numChannels != 0)
                fail("WavReader: data chunk contains incomplete channel frame");
            dataStartPos = filePos;
            numSamplesInFile = sampleCount;
            hasData = true;
        } else {
            const std::uint64_t skipExtent = static_cast<std::uint64_t>(chunkSize) + static_cast<std::uint64_t>(chunkSize & 1u);
            if (static_cast<std::uint64_t>(filePos) + skipExtent > riffEnd)
                fail("WavReader: WAV chunk exceeds RIFF size");
            const std::int64_t skip = static_cast<std::int64_t>(skipExtent);
            if (skip > 0) {
                if (fseek_nid_postfix(stream, skip, SeekCur) != 0)
                    fail("WavReader: Failed to skip WAV chunk");
                filePos += skip;
            }
        }
    }

    WebRtcWavReader local{};
    local.vtable = nullptr;
    local.sampleRate = sampleRate;
    local.numChannels = numChannels;
    local.format = format;
    local.numSamplesInFile = numSamplesInFile;
    local.numUnreadSamples = numSamplesInFile;
    local.file.file = stream;
    local.dataStartPos = dataStartPos;
    try {
        CopyOutReader(reader, local, message);
    } catch (...) {
        fclose_nid_postfix(stream);
        throw;
    }
}

void APS5_VABI _ZN6webrtc9WavReader5ResetEv_nid_postfix(WebRtcWavReader* reader) {
    WebRtcWavReader local = CopyInReader(reader, "WavReader::Reset requires an open file");
    FileStream* const stream = RequireStream(local, "WavReader::Reset requires an open file");
    if (!WritableReader(reader))
        throw std::invalid_argument("WavReader::Reset requires a writable reader");
    if (fseek_nid_postfix(stream, local.dataStartPos, SeekSet) != 0)
        throw std::runtime_error("WavReader::Reset: Failed to set position in the file to WAV data start position");
    local.numUnreadSamples = local.numSamplesInFile;
    CopyOutReader(reader, local, "WavReader::Reset requires a writable reader");
}

std::size_t APS5_VABI _ZN6webrtc9WavReader11ReadSamplesEmPs_nid_postfix(WebRtcWavReader* reader, std::size_t numSamples, std::int16_t* samples) {
    WebRtcWavReader local = CopyInReader(reader, "WavReader::ReadSamples requires an open file");
    std::size_t numSamplesLeftToRead = numSamples;
    std::size_t nextChunkStart = 0;
    if (numSamplesLeftToRead > 0 && local.numUnreadSamples > 0) {
        RequireStream(local, "WavReader::ReadSamples requires an open file");
        if (!samples)
            throw std::invalid_argument("WavReader::ReadSamples requires a sample buffer");
        if (!WritableReader(reader))
            throw std::invalid_argument("WavReader::ReadSamples requires a writable reader");
        const std::size_t plannedSamples = std::min(numSamplesLeftToRead, local.numUnreadSamples);
        if (plannedSamples > std::numeric_limits<std::size_t>::max() / sizeof(std::int16_t))
            throw std::invalid_argument("WavReader::ReadSamples requires a writable sample buffer");
        ErrnoGuard errnoGuard;
        const std::size_t sampleBytes = plannedSamples * sizeof(std::int16_t);
        const GuestArena::HostWrite hostWrite(samples, sampleBytes);
        if (!hostWrite.Open() || !GuestWritable_nid_no_patch(samples, sampleBytes))
            throw std::invalid_argument("WavReader::ReadSamples requires a writable sample buffer");
    }
    const bool isFloat = local.format == FormatIeeeFloat;
    const std::size_t sampleSize = isFloat ? sizeof(float) : sizeof(std::int16_t);
    while (numSamplesLeftToRead > 0 && local.numUnreadSamples > 0) {
        FileStream* const stream = RequireStream(local, "WavReader::ReadSamples requires an open file");
        const std::size_t chunkSize = std::min(std::min(MaxChunkSize, numSamplesLeftToRead), local.numUnreadSamples);
        std::array<std::int16_t, MaxChunkSize> outSamples{};
        std::size_t numBytesRead;
        std::size_t numSamplesRead;
        if (isFloat) {
            std::array<float, MaxChunkSize> samplesToConvert;
            numBytesRead = fread_nid_postfix(samplesToConvert.data(), 1, chunkSize * sampleSize, stream);
            numSamplesRead = numBytesRead / sampleSize;
            for (std::size_t j = 0; j < numSamplesRead; ++j)
                outSamples[j] = FloatToS16(samplesToConvert[j]);
        } else {
            if (local.format != FormatPcm)
                throw std::runtime_error("WavReader::ReadSamples: the WAV format is neither PCM nor IEEE float");
            numBytesRead = fread_nid_postfix(outSamples.data(), 1, chunkSize * sampleSize, stream);
            numSamplesRead = numBytesRead / sampleSize;
        }
        if (numBytesRead % sampleSize != 0)
            throw std::runtime_error("WavReader::ReadSamples: Corrupt file: file ended in the middle of a sample.");
        if (numSamplesRead != chunkSize && !feof_nid_postfix(stream))
            throw std::runtime_error("WavReader::ReadSamples: Corrupt file: payload size does not match header.");
        {
            ErrnoGuard errnoGuard;
            if (!GuestPtr<std::int16_t>(samples + nextChunkStart).CopyOut(outSamples.data(), numSamplesRead))
                throw std::invalid_argument("WavReader::ReadSamples requires a writable sample buffer");
        }
        nextChunkStart += numSamplesRead;
        local.numUnreadSamples -= numSamplesRead;
        numSamplesLeftToRead -= numSamplesRead;
        CopyOutReader(reader, local, "WavReader::ReadSamples requires a writable reader");
        if (numSamplesRead < chunkSize)
            break;
    }
    return numSamples - numSamplesLeftToRead;
}

void APS5_VABI _ZN6webrtc9WavReader5CloseEv_nid_postfix(WebRtcWavReader* reader) {
    CopyInReader(reader, "WavReader::Close requires a reader");
    const auto fileAddress = reinterpret_cast<std::uintptr_t>(reader) + offsetof(WebRtcWavReader, file);
    _ZN6webrtc11FileWrapper5CloseEv_nid_postfix(reinterpret_cast<WebRtcFileWrapper*>(fileAddress));
}

}
