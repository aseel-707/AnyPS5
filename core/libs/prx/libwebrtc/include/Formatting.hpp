#pragma once

#include "prx/libwebrtc/include/AudioEncoder.hpp"
#include "prx/libwebrtc/include/GuestString.hpp"
#include "prx/libwebrtc/include/RtpTransceiverInit.hpp"

#include <cstddef>
#include <cstdint>

constexpr std::size_t WebRtcVideoBitrateMaxSpatialLayers = 5;
constexpr std::size_t WebRtcVideoBitrateMaxTemporalStreams = 4;

struct WebRtcH264ProfileLevelId {
    std::int32_t profile;
    std::int32_t level;
};

struct WebRtcVideoBitrateAllocation {
    std::uint32_t sum;
    WebRtcOptionalUint32 bitrates[WebRtcVideoBitrateMaxSpatialLayers][WebRtcVideoBitrateMaxTemporalStreams];
    bool isBwLimited;
};

struct WebRtcPointerVector {
    void** begin;
    void** end;
    void** capacityEnd;
};

static_assert(sizeof(WebRtcH264ProfileLevelId) == 8);
static_assert(sizeof(WebRtcVideoBitrateAllocation) == 168);
static_assert(offsetof(WebRtcVideoBitrateAllocation, bitrates) == 4);
static_assert(offsetof(WebRtcVideoBitrateAllocation, isBwLimited) == 164);
static_assert(sizeof(WebRtcPointerVector) == 24);
