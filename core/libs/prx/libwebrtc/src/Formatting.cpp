/* Derived from api/media_types.cc, api/candidate.cc, api/video_codecs/h264_profile_level_id.cc, and api/video/video_bitrate_allocation.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/*
 *  Copyright (c) 2016 The WebRTC project authors. All Rights Reserved.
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
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <cerrno>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() { errno = savedErrno; }
};

void InitGuestString(WebRtcGuestString& string) {
    string.reserved = 0;
    string.buffer[0] = '\0';
    string.size = 0;
    string.capacity = WebRtcGuestStringInlineCapacity;
}

void ReleaseGuestString(WebRtcGuestString& string) {
    if (string.capacity > WebRtcGuestStringInlineCapacity)
        GuestStringStorage::Deallocate(string.pointer, string.capacity + 1);
    InitGuestString(string);
}

WebRtcGuestString BuildGuestString(std::string_view text) {
    WebRtcGuestString out{};
    InitGuestString(out);
    if (text.size() <= WebRtcGuestStringInlineCapacity) {
        if (!text.empty())
            std::memcpy(out.buffer, text.data(), text.size());
        out.buffer[text.size()] = '\0';
        out.size = text.size();
        return out;
    }
    const std::size_t capacity = text.size() | WebRtcGuestStringInlineCapacity;
    if (capacity > std::numeric_limits<std::size_t>::max() - 1)
        throw std::bad_alloc();
    auto* data = static_cast<char*>(GuestStringStorage::Allocate(capacity + 1));
    std::memcpy(data, text.data(), text.size());
    data[text.size()] = '\0';
    out.pointer = data;
    out.size = text.size();
    out.capacity = capacity;
    return out;
}

WebRtcGuestString* WriteGuestStringResult(WebRtcGuestString* result, std::string_view text, const char* message) {
    if (!result)
        throw std::invalid_argument(message);
    WebRtcGuestString built = BuildGuestString(text);
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(result, &built, sizeof(built))) {
        ReleaseGuestString(built);
        throw std::invalid_argument(message);
    }
    return result;
}

constexpr std::int32_t H264ProfileConstrainedBaseline = 0;
constexpr std::int32_t H264ProfileBaseline = 1;
constexpr std::int32_t H264ProfileMain = 2;
constexpr std::int32_t H264ProfileConstrainedHigh = 3;
constexpr std::int32_t H264ProfileHigh = 4;
constexpr std::int32_t H264ProfilePredictiveHigh444 = 5;

constexpr std::int32_t H264Level1_b = 0;

bool IsValidH264Level(std::int32_t level) {
    switch (level) {
    case 10:
    case 11:
    case 12:
    case 13:
    case 20:
    case 21:
    case 22:
    case 30:
    case 31:
    case 32:
    case 40:
    case 41:
    case 42:
    case 50:
    case 51:
    case 52:
        return true;
    default:
        return false;
    }
}

}

extern "C" {

WebRtcGuestString* APS5_VABI _ZN7cricket17MediaTypeToStringB8__sce_v2ENS_9MediaTypeE_nid_postfix(WebRtcGuestString* result, std::int32_t type) {
    constexpr const char* message = "cricket::MediaTypeToString requires a writable result";
    switch (type) {
    case 0:
        return WriteGuestStringResult(result, "audio", message);
    case 1:
        return WriteGuestStringResult(result, "video", message);
    case 2:
        return WriteGuestStringResult(result, "data", message);
    case 3:
        return WriteGuestStringResult(result, "unsupported", message);
    default:
        throw std::invalid_argument("cricket::MediaTypeToString invalid MediaType");
    }
}

WebRtcGuestString* APS5_VABI _ZN6webrtc24IceCandidateTypeToStringB8__sce_v2ENS_16IceCandidateTypeE_nid_postfix(WebRtcGuestString* result, std::int32_t type) {
    constexpr const char* message = "webrtc::IceCandidateTypeToString requires a writable result";
    switch (type) {
    case 0:
        return WriteGuestStringResult(result, "host", message);
    case 1:
        return WriteGuestStringResult(result, "srflx", message);
    case 2:
        return WriteGuestStringResult(result, "prflx", message);
    case 3:
        return WriteGuestStringResult(result, "relay", message);
    default:
        throw std::invalid_argument("webrtc::IceCandidateTypeToString invalid IceCandidateType");
    }
}

WebRtcOptionalString* APS5_VABI _ZN6webrtc26H264ProfileLevelIdToStringB8__sce_v2ERKNS_18H264ProfileLevelIdE_nid_postfix(
    WebRtcOptionalString* result, const WebRtcH264ProfileLevelId* profileLevelId) {
    constexpr const char* message = "webrtc::H264ProfileLevelIdToString requires valid arguments";
    if (!result || !profileLevelId)
        throw std::invalid_argument(message);
    WebRtcH264ProfileLevelId id{};
    {
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&id, profileLevelId, sizeof(id)))
            throw std::invalid_argument(message);
    }

    WebRtcOptionalString output{};
    output.engaged = false;

    std::string formatted;
    bool valid = false;
    if (id.level == H264Level1_b) {
        switch (id.profile) {
        case H264ProfileConstrainedBaseline:
            formatted = "42f00b";
            valid = true;
            break;
        case H264ProfileBaseline:
            formatted = "42100b";
            valid = true;
            break;
        case H264ProfileMain:
            formatted = "4d100b";
            valid = true;
            break;
        default:
            break;
        }
    } else if (IsValidH264Level(id.level)) {
        const char* prefix = nullptr;
        switch (id.profile) {
        case H264ProfileConstrainedBaseline:
            prefix = "42e0";
            break;
        case H264ProfileBaseline:
            prefix = "4200";
            break;
        case H264ProfileMain:
            prefix = "4d00";
            break;
        case H264ProfileConstrainedHigh:
            prefix = "640c";
            break;
        case H264ProfileHigh:
            prefix = "6400";
            break;
        case H264ProfilePredictiveHigh444:
            prefix = "f400";
            break;
        default:
            break;
        }
        if (prefix) {
            char buf[16]{};
            std::snprintf(buf, sizeof(buf), "%s%02x", prefix, static_cast<unsigned>(id.level));
            formatted = buf;
            valid = true;
        }
    }

    if (valid) {
        output.value = BuildGuestString(formatted);
        output.engaged = true;
    }

    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(result, &output, sizeof(output))) {
        if (output.engaged)
            ReleaseGuestString(output.value);
        throw std::invalid_argument(message);
    }
    return result;
}

WebRtcGuestString* APS5_VABI _ZNK6webrtc22VideoBitrateAllocation8ToStringB8__sce_v2Ev_nid_postfix(
    WebRtcGuestString* result, const WebRtcVideoBitrateAllocation* allocation) {
    constexpr const char* message = "webrtc::VideoBitrateAllocation::ToString requires valid arguments";
    if (!result || !allocation)
        throw std::invalid_argument(message);
    WebRtcVideoBitrateAllocation host{};
    {
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&host, allocation, sizeof(host)))
            throw std::invalid_argument(message);
    }
    if (host.sum == 0)
        return WriteGuestStringResult(result, "VideoBitrateAllocation [ [] ]", message);

    std::string out = "VideoBitrateAllocation [";
    std::uint64_t spatialCumulator = 0;
    for (std::size_t si = 0; si < WebRtcVideoBitrateMaxSpatialLayers; ++si) {
        if (spatialCumulator >= host.sum)
            break;
        std::uint64_t layerSum = 0;
        for (std::size_t ti = 0; ti < WebRtcVideoBitrateMaxTemporalStreams; ++ti) {
            if (host.bitrates[si][ti].engaged)
                layerSum += host.bitrates[si][ti].storage.value;
        }
        if (layerSum == host.sum) {
            out += " [";
        } else {
            if (si > 0)
                out += ',';
            out += "\n  [";
        }
        spatialCumulator += layerSum;
        std::uint64_t temporalCumulator = 0;
        for (std::size_t ti = 0; ti < WebRtcVideoBitrateMaxTemporalStreams; ++ti) {
            if (temporalCumulator >= layerSum)
                break;
            if (ti > 0)
                out += ", ";
            const std::uint32_t bitrate = host.bitrates[si][ti].engaged ? host.bitrates[si][ti].storage.value : 0u;
            out += std::to_string(bitrate);
            temporalCumulator += bitrate;
        }
        out += ']';
    }
    if (host.isBwLimited)
        out += " bw_limited";
    out += " ]";
    return WriteGuestStringResult(result, out, message);
}

}
