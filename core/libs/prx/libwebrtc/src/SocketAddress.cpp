/* Derived from rtc_base/socket_address.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/* Derived from rtc_base/ip_address.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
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
#include "prx/libc/include/GuestPtr.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

WebRtcSocketAddress Read(const WebRtcSocketAddress* address, const char* function) {
    WebRtcSocketAddress host{};
    if (!GuestPtr<WebRtcSocketAddress>(address).CopyIn(host))
        throw std::invalid_argument(function);
    return host;
}

WebRtcSocketAddress ReadWritable(WebRtcSocketAddress* address, const char* function) {
    if (!address || !GuestWritable_nid_no_patch(address, sizeof(*address)))
        throw std::invalid_argument(function);
    return Read(address, function);
}

void Write(WebRtcSocketAddress* address, const WebRtcSocketAddress& host, const char* function) {
    if (!GuestPtr<WebRtcSocketAddress>(address).CopyOut(host))
        throw std::invalid_argument(function);
}

void InitHostname(WebRtcGuestString& hostname) {
    hostname.reserved = 0;
    std::memset(hostname.buffer, 0, sizeof(hostname.buffer));
    hostname.size = 0;
    hostname.capacity = 15;
}

bool IsAny(const WebRtcIpAddress& ip) {
    static const std::uint8_t mappedPrefix[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0, 0};
    static const std::uint8_t any[16] = {};
    if (ip.family == WebRtcAfInet)
        return ip.address.ip4.sAddr == 0;
    if (ip.family == WebRtcAfInet6)
        return std::memcmp(ip.address.ip6.bytes, any, sizeof(any)) == 0 || std::memcmp(ip.address.ip6.bytes, mappedPrefix, sizeof(mappedPrefix)) == 0;
    return false;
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

std::string ReadGuestString(const WebRtcGuestString& text, const char* function) {
    if (text.size == 0)
        return {};
    if (text.capacity <= WebRtcGuestStringInlineCapacity) {
        if (text.size > WebRtcGuestStringInlineCapacity)
            throw std::invalid_argument(function);
        return std::string(text.buffer, text.size);
    }
    if (!text.pointer || text.size > text.capacity)
        throw std::invalid_argument(function);
    std::string out(text.size, '\0');
    std::size_t offset = 0;
    while (offset < text.size) {
        const std::size_t chunk = std::min<std::size_t>(4096, text.size - offset);
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(out.data() + offset, text.pointer + offset, chunk);
        errno = savedErrno;
        if (!copied)
            throw std::invalid_argument(function);
        offset += chunk;
    }
    return out;
}

std::string SensitiveIp(const WebRtcIpAddress& ip) {
    if (ip.family == WebRtcAfInet) {
        std::uint8_t bytes[4];
        std::memcpy(bytes, &ip.address.ip4, sizeof(bytes));
        return FormatDecimal(bytes[0]) + "." + FormatDecimal(bytes[1]) + "." + FormatDecimal(bytes[2]) + ".x";
    }
    if (ip.family == WebRtcAfInet6) {
        const std::uint8_t* bytes = ip.address.ip6.bytes;
        const std::uint16_t g0 = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[0]) << 8) | bytes[1]);
        const std::uint16_t g1 = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[2]) << 8) | bytes[3]);
        const std::uint16_t g2 = static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[4]) << 8) | bytes[5]);
        return FormatHex16(g0) + ":" + FormatHex16(g1) + ":" + FormatHex16(g2) + ":x:x:x:x:x";
    }
    return {};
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

WebRtcGuestString* APS5_VABI _ZNK3rtc13SocketAddress17ToSensitiveStringB8__sce_v2Ev_nid_postfix(WebRtcGuestString* result, const WebRtcSocketAddress* address) {
    constexpr const char* function = "SocketAddress::ToSensitiveString requires valid arguments";
    const WebRtcSocketAddress host = Read(address, function);
    std::string hostPart;
    if (!host.literal && host.hostname.size != 0) {
        hostPart = ReadGuestString(host.hostname, function);
    } else if (host.ip.family == WebRtcAfInet6) {
        hostPart = "[" + SensitiveIp(host.ip) + "]";
    } else {
        hostPart = SensitiveIp(host.ip);
    }
    const std::string output = hostPart + ":" + FormatDecimal(host.port);
    WriteGuestString(result, output, function);
    return result;
}

std::uint16_t APS5_VABI _ZNK3rtc13SocketAddress4portEv_nid_postfix(const WebRtcSocketAddress* address) {
    return Read(address, "SocketAddress::port requires an address").port;
}

const WebRtcIpAddress* APS5_VABI _ZNK3rtc13SocketAddress6ipaddrEv_nid_postfix(const WebRtcSocketAddress* address) {
    if (!address)
        throw std::invalid_argument("SocketAddress::ipaddr requires an address");
    return reinterpret_cast<const WebRtcIpAddress*>(reinterpret_cast<std::uintptr_t>(address) + offsetof(WebRtcSocketAddress, ip));
}

bool APS5_VABI _ZNK3rtc13SocketAddress7IsAnyIPEv_nid_postfix(const WebRtcSocketAddress* address) {
    return IsAny(Read(address, "SocketAddress::IsAnyIP requires an address").ip);
}

bool APS5_VABI _ZNK3rtc13SocketAddress10IsCompleteEv_nid_postfix(const WebRtcSocketAddress* address) {
    const WebRtcSocketAddress checked = Read(address, "SocketAddress::IsComplete requires an address");
    return !IsAny(checked.ip) && checked.port != 0;
}

bool APS5_VABI _ZNK3rtc13SocketAddress5IsNilEv_nid_postfix(const WebRtcSocketAddress* address) {
    const WebRtcSocketAddress checked = Read(address, "SocketAddress::IsNil requires an address");
    return checked.hostname.size == 0 && checked.ip.family == WebRtcAfUnspec && checked.port == 0;
}

void APS5_VABI _ZN3rtc13SocketAddressC1Ev_nid_postfix(WebRtcSocketAddress* address) {
    constexpr const char* function = "SocketAddress::SocketAddress requires an address";
    WebRtcSocketAddress target = ReadWritable(address, function);
    InitHostname(target.hostname);
    target.ip = WebRtcIpAddress{};
    target.port = 0;
    target.scopeId = 0;
    target.literal = false;
    Write(address, target, function);
}

void APS5_VABI _ZN3rtc13SocketAddressC1ERKNS_9IPAddressEi_nid_postfix(WebRtcSocketAddress* address, const WebRtcIpAddress* ip, std::int32_t port) {
    constexpr const char* function = "SocketAddress::SocketAddress requires an address";
    if (!address)
        throw std::invalid_argument(function);
    WebRtcIpAddress source{};
    if (!GuestPtr<WebRtcIpAddress>(ip).CopyIn(source))
        throw std::invalid_argument("SocketAddress::SocketAddress requires an IP address");
    WebRtcSocketAddress target = ReadWritable(address, function);
    InitHostname(target.hostname);
    target.ip = WebRtcIpAddress{};
    target.ip.family = source.family;
    target.ip.address = source.address;
    target.port = static_cast<std::uint16_t>(port);
    target.scopeId = 0;
    target.literal = false;
    Write(address, target, function);
}

}
