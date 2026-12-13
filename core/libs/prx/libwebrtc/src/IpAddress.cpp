/*
 *  Copyright 2004 The WebRTC Project Authors. All rights reserved.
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

#include <algorithm>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

WebRtcIpAddress Checked(const WebRtcIpAddress* address, const char* function) {
    if (!address)
        throw std::invalid_argument(function);
    WebRtcIpAddress copy{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&copy, address, sizeof(copy));
    errno = savedErrno;
    if (!copied)
        throw std::invalid_argument(function);
    return copy;
}

std::uint32_t BigEndianWord(const std::uint8_t* bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24) | (static_cast<std::uint32_t>(bytes[1]) << 16) | (static_cast<std::uint32_t>(bytes[2]) << 8) | bytes[3];
}

std::uint32_t HostOrderIpv4(const WebRtcIpAddress& address) {
    std::uint8_t bytes[4];
    std::memcpy(bytes, &address.address.ip4, sizeof(bytes));
    return BigEndianWord(bytes);
}

void StoreBigEndianWord(std::uint8_t* bytes, std::uint32_t word) {
    bytes[0] = static_cast<std::uint8_t>(word >> 24);
    bytes[1] = static_cast<std::uint8_t>(word >> 16);
    bytes[2] = static_cast<std::uint8_t>(word >> 8);
    bytes[3] = static_cast<std::uint8_t>(word);
}


WebRtcIpAddress Truncated(const WebRtcIpAddress& source, std::int32_t length) {
    WebRtcIpAddress truncated{};
    if (length < 0)
        return truncated;
    if (source.family == WebRtcAfInet) {
        if (length > 31) {
            truncated.family = source.family;
            truncated.address = source.address;
            return truncated;
        }
        truncated.family = WebRtcAfInet;
        if (length == 0)
            return truncated;
        const std::uint32_t mask = 0xFFFFFFFFu << (32 - length);
        std::uint8_t bytes[4];
        StoreBigEndianWord(bytes, HostOrderIpv4(source) & mask);
        std::memcpy(&truncated.address.ip4, bytes, sizeof(bytes));
        return truncated;
    }
    if (source.family == WebRtcAfInet6) {
        if (length > 127) {
            truncated.family = source.family;
            truncated.address = source.address;
            return truncated;
        }
        truncated.family = WebRtcAfInet6;
        if (length == 0)
            return truncated;
        const std::int32_t position = length / 32;
        const std::int32_t innerLength = 32 - (length - position * 32);
        const std::uint32_t innerMask = innerLength == 32 ? 0u : 0xFFFFFFFFu << innerLength;
        std::memcpy(truncated.address.ip6.bytes, source.address.ip6.bytes, sizeof(WebRtcIn6Addr));
        for (std::int32_t word = 0; word < 4; ++word) {
            std::uint8_t* bytes = truncated.address.ip6.bytes + 4 * word;
            if (word == position)
                StoreBigEndianWord(bytes, BigEndianWord(source.address.ip6.bytes + 4 * word) & innerMask);
            else if (word > position)
                StoreBigEndianWord(bytes, 0);
        }
        return truncated;
    }
    return truncated;
}

std::string FormatDecimal(std::int64_t value) {
    char buffer[24];
    const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return ec == std::errc() ? std::string(buffer, ptr) : std::string();
}

std::string FormatHex16(std::uint16_t value) {
    char buffer[8];
    const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value, 16);
    return ec == std::errc() ? std::string(buffer, ptr) : std::string();
}

std::string FormatIpv4(const std::uint8_t* bytes) {
    return FormatDecimal(bytes[0]) + "." + FormatDecimal(bytes[1]) + "." + FormatDecimal(bytes[2]) + "." + FormatDecimal(bytes[3]);
}

std::string FormatIp(const WebRtcIpAddress& ip) {
    if (ip.family == WebRtcAfInet) {
        std::uint8_t bytes[4];
        std::memcpy(bytes, &ip.address.ip4, sizeof(bytes));
        return FormatIpv4(bytes);
    }
    if (ip.family == WebRtcAfInet6) {
        const std::uint8_t* bytes = ip.address.ip6.bytes;
        bool isV4Mapped = true;
        for (int i = 0; i < 10; ++i) {
            if (bytes[i] != 0) {
                isV4Mapped = false;
                break;
            }
        }
        if (isV4Mapped && bytes[10] == 0xFF && bytes[11] == 0xFF)
            return "::ffff:" + FormatIpv4(bytes + 12);
        if (isV4Mapped && bytes[10] == 0 && bytes[11] == 0 && (bytes[12] != 0 || bytes[13] != 0))
            return "::" + FormatIpv4(bytes + 12);
        std::uint16_t groups[8];
        for (int i = 0; i < 8; ++i)
            groups[i] = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[2 * i]) << 8) | bytes[2 * i + 1]);
        int bestStart = -1;
        int bestLen = 1;
        int curStart = -1;
        int curLen = 0;
        for (int i = 0; i < 8; ++i) {
            if (groups[i] == 0) {
                if (curStart == -1)
                    curStart = i;
                ++curLen;
                if (curLen > bestLen) {
                    bestStart = curStart;
                    bestLen = curLen;
                }
            } else {
                curStart = -1;
                curLen = 0;
            }
        }
        std::string out;
        for (int i = 0; i < 8;) {
            if (i == bestStart) {
                out += "::";
                i += bestLen;
                continue;
            }
            if (i > 0 && i != bestStart + bestLen)
                out.push_back(':');
            out += FormatHex16(groups[i]);
            ++i;
        }
        return out;
    }
    return {};
}

std::string ReadView(WebRtcStringView view, const char* function) {
    std::string out;
    if (view.size == 0)
        return out;
    if (!view.data)
        throw std::invalid_argument(function);
    out.resize(view.size);
    std::size_t offset = 0;
    while (offset < view.size) {
        const std::size_t chunk = std::min<std::size_t>(4096, view.size - offset);
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(out.data() + offset, view.data + offset, chunk);
        errno = savedErrno;
        if (!copied)
            throw std::invalid_argument(function);
        offset += chunk;
    }
    return out;
}

void WriteGuestString(WebRtcGuestString* result, std::string_view text, const char* function) {
    if (!result)
        throw std::invalid_argument(function);
    {
        const int savedErrno = errno;
        const bool writable = GuestWritable_nid_no_patch(result, sizeof(*result));
        errno = savedErrno;
        if (!writable)
            throw std::invalid_argument(function);
    }
    WebRtcGuestString host{};
    host.reserved = 0;
    host.size = text.size();
    if (text.size() <= WebRtcGuestStringInlineCapacity) {
        if (!text.empty())
            std::memcpy(host.buffer, text.data(), text.size());
        host.buffer[text.size()] = '\0';
        host.capacity = WebRtcGuestStringInlineCapacity;
    } else {
        const std::size_t capacity = text.size() | WebRtcGuestStringInlineCapacity;
        if (capacity > std::numeric_limits<std::size_t>::max() - 1)
            throw std::bad_alloc();
        auto* storage = static_cast<char*>(GuestStringStorage::Allocate(capacity + 1));
        std::memcpy(storage, text.data(), text.size());
        storage[text.size()] = '\0';
        host.pointer = storage;
        host.capacity = capacity;
    }
    const int savedErrno = errno;
    const bool written = GuestCopyOut_nid_no_patch(result, &host, sizeof(host));
    errno = savedErrno;
    if (!written) {
        if (host.capacity > WebRtcGuestStringInlineCapacity)
            GuestStringStorage::Deallocate(host.pointer, host.capacity + 1);
        throw std::invalid_argument(function);
    }
}

}

extern "C" {

WebRtcGuestString* APS5_VABI _ZNK3rtc9IPAddress8ToStringB8__sce_v2Ev_nid_postfix(WebRtcGuestString* result, const WebRtcIpAddress* address) {
    constexpr const char* function = "IPAddress::ToString requires valid arguments";
    const WebRtcIpAddress ip = Checked(address, function);
    WriteGuestString(result, FormatIp(ip), function);
    return result;
}

WebRtcGuestString* APS5_VABI _ZN3rtc14MakeNetworkKeyENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEERKNS_9IPAddressEi_nid_postfix(WebRtcGuestString* result, WebRtcStringView name, const WebRtcIpAddress* prefix, std::int32_t prefixLength) {
    constexpr const char* function = "MakeNetworkKey requires valid arguments";
    const std::string nameText = ReadView(name, function);
    const WebRtcIpAddress ip = Checked(prefix, function);
    const std::string key = nameText + "%" + FormatIp(ip) + "/" + FormatDecimal(prefixLength);
    WriteGuestString(result, key, function);
    return result;
}

WebRtcInAddr APS5_VABI _ZNK3rtc9IPAddress12ipv4_addressEv_nid_postfix(const WebRtcIpAddress* address) {
    return Checked(address, "IPAddress::ipv4_address requires an address").address.ip4;
}

WebRtcIn6Addr APS5_VABI _ZNK3rtc9IPAddress12ipv6_addressEv_nid_postfix(const WebRtcIpAddress* address) {
    return Checked(address, "IPAddress::ipv6_address requires an address").address.ip6;
}

std::uint32_t APS5_VABI _ZNK3rtc9IPAddress27v4AddressAsHostOrderIntegerEv_nid_postfix(const WebRtcIpAddress* address) {
    const WebRtcIpAddress& checked = Checked(address, "IPAddress::v4AddressAsHostOrderInteger requires an address");
    return checked.family == WebRtcAfInet ? HostOrderIpv4(checked) : 0;
}

bool APS5_VABI _ZNK3rtc9IPAddresseqERKS0__nid_postfix(const WebRtcIpAddress* address, const WebRtcIpAddress* other) {
    const WebRtcIpAddress& left = Checked(address, "IPAddress::operator== requires an address");
    const WebRtcIpAddress& right = Checked(other, "IPAddress::operator== requires another address");
    if (left.family != right.family)
        return false;
    if (left.family == WebRtcAfInet)
        return std::memcmp(&left.address.ip4, &right.address.ip4, sizeof(WebRtcInAddr)) == 0;
    if (left.family == WebRtcAfInet6)
        return std::memcmp(&left.address.ip6, &right.address.ip6, sizeof(WebRtcIn6Addr)) == 0;
    return left.family == WebRtcAfUnspec;
}

int APS5_VABI _ZN3rtc15CountIPMaskBitsERKNS_9IPAddressE_nid_postfix(const WebRtcIpAddress* mask) {
    const WebRtcIpAddress& checked = Checked(mask, "CountIPMaskBits requires a mask");
    std::uint32_t word = 0;
    int bits = 0;
    if (checked.family == WebRtcAfInet) {
        word = HostOrderIpv4(checked);
    } else if (checked.family == WebRtcAfInet6) {
        const std::uint8_t* bytes = checked.address.ip6.bytes;
        while (bits < 128 && BigEndianWord(bytes + bits / 8) == 0xFFFFFFFFu)
            bits += 32;
        if (bits < 128)
            word = BigEndianWord(bytes + bits / 8);
    } else {
        return 0;
    }
    if (word == 0)
        return bits;
    return bits + 32 - std::countr_zero(word);
}

WebRtcIpAddress* APS5_VABI _ZN3rtc10TruncateIPERKNS_9IPAddressEi_nid_postfix(WebRtcIpAddress* result, const WebRtcIpAddress* ip, std::int32_t length) {
    if (!result)
        throw std::invalid_argument("TruncateIP requires a result");
    const WebRtcIpAddress truncated = Truncated(Checked(ip, "TruncateIP requires an address"), length);
    const int savedErrno = errno;
    const bool written = GuestCopyOut_nid_no_patch(result, &truncated, sizeof(truncated));
    errno = savedErrno;
    if (!written)
        throw std::invalid_argument("TruncateIP requires a writable result");
    return result;
}

}
