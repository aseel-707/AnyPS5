/* Derived from api/rtp_parameters.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/*
 *  Copyright (c) 2017 The WebRTC project authors. All Rights Reserved.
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
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>

namespace {

constexpr std::uint64_t GuestStringInlineCapacity = 15;
constexpr std::uint64_t GuestStringLargeAllocation = 0x1000;

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() { errno = savedErrno; }
};

void ReleaseGuestString(WebRtcGuestString& string) {
    if (string.capacity <= GuestStringInlineCapacity)
        return;
    void* storage = string.pointer;
    if (string.capacity + 1 >= GuestStringLargeAllocation)
        storage = static_cast<void**>(storage)[-1];
    _ZdlPv_nid_postfix(storage);
}

std::string ReadView(WebRtcStringView view, const char* message) {
    std::string out;
    if (view.size == 0)
        return out;
    if (!view.data)
        throw std::invalid_argument(message);
    out.resize(view.size);
    std::size_t offset = 0;
    while (offset < view.size) {
        const std::size_t chunk = std::min<std::size_t>(4096, view.size - offset);
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(out.data() + offset, view.data + offset, chunk))
            throw std::invalid_argument(message);
        offset += chunk;
    }
    return out;
}

}

extern "C" {

void APS5_VABI _ZN6webrtc12RtpExtensionC1ENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(WebRtcRtpExtension* extension, WebRtcStringView uri, std::int32_t id) {
    constexpr const char* message = "RtpExtension constructor requires valid arguments";
    if (!extension)
        throw std::invalid_argument(message);
    {
        ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(extension, sizeof(*extension)))
            throw std::invalid_argument(message);
    }
    const std::string uriText = ReadView(uri, message);
    WebRtcRtpExtension host{};
    host.uri.reserved = 0;
    host.uri.size = uriText.size();
    if (uriText.size() <= WebRtcGuestStringInlineCapacity) {
        if (!uriText.empty())
            std::memcpy(host.uri.buffer, uriText.data(), uriText.size());
        host.uri.buffer[uriText.size()] = '\0';
        host.uri.capacity = WebRtcGuestStringInlineCapacity;
    } else {
        const std::size_t capacity = uriText.size() | WebRtcGuestStringInlineCapacity;
        if (capacity > std::numeric_limits<std::size_t>::max() - 1)
            throw std::bad_alloc();
        auto* storage = static_cast<char*>(GuestStringStorage::Allocate(capacity + 1));
        std::memcpy(storage, uriText.data(), uriText.size());
        storage[uriText.size()] = '\0';
        host.uri.pointer = storage;
        host.uri.capacity = capacity;
    }
    host.id = id;
    host.encrypt = false;
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(extension, &host, sizeof(host))) {
        if (host.uri.capacity > WebRtcGuestStringInlineCapacity)
            GuestStringStorage::Deallocate(host.uri.pointer, host.uri.capacity + 1);
        throw std::invalid_argument(message);
    }
}

void APS5_VABI _ZN6webrtc12RtpExtensionD1Ev_nid_postfix(WebRtcRtpExtension* extension) {
    if (!extension)
        throw std::invalid_argument("RtpExtension destructor requires an extension");
    ReleaseGuestString(extension->uri);
}

}
