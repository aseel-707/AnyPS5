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

#include "prx/libwebrtc/include/FieldTrial.hpp"
#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

const char* trialsInitString = nullptr;

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() { errno = savedErrno; }
};

void CopyInChecked(void* dst, const void* src, std::size_t bytes, const char* message) {
    if (!src)
        throw std::invalid_argument(message);
    ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(dst, src, bytes))
        throw std::invalid_argument(message);
}

std::string ReadView(WebRtcStringView view, const char* message) {
    std::string out;
    if (view.size == 0)
        return out;
    if (!view.data)
        throw std::invalid_argument(message);
    char buffer[4096];
    std::size_t offset = 0;
    while (offset < view.size) {
        const std::size_t chunk = std::min<std::size_t>(sizeof(buffer), view.size - offset);
        CopyInChecked(buffer, view.data + offset, chunk, message);
        out.append(buffer, chunk);
        offset += chunk;
    }
    return out;
}

std::string ReadCString(const char* src, const char* message) {
    std::string out;
    if (!src)
        return out;
    for (std::size_t i = 0;; ++i) {
        char ch = '\0';
        CopyInChecked(&ch, src + i, 1, message);
        if (ch == '\0')
            break;
        out.push_back(ch);
    }
    return out;
}

void WriteGuestString(WebRtcGuestString* result, std::string_view text, const char* message) {
    if (!result)
        throw std::invalid_argument(message);
    {
        ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(result, sizeof(*result)))
            throw std::invalid_argument(message);
    }
    struct GuestStringGuard {
        WebRtcGuestString& value;
        bool active = false;

        ~GuestStringGuard() {
            if (active && value.capacity > WebRtcGuestStringInlineCapacity)
                GuestStringStorage::Deallocate(value.pointer, value.capacity + 1);
        }
    };
    WebRtcGuestString host{};
    GuestStringGuard stringGuard{host, false};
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
        stringGuard.active = true;
    }
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(result, &host, sizeof(host)))
        throw std::invalid_argument(message);
    stringGuard.active = false;
}

}

namespace webrtc {
namespace field_trial {

const char* GetFieldTrialString() {
    return trialsInitString;
}

}
}

extern "C" {

void APS5_VABI _ZN6webrtc11field_trial25InitFieldTrialsFromStringEPKc_nid_postfix(const char* trialsString) {
    trialsInitString = trialsString;
}

WebRtcGuestString* APS5_VABI _ZN6webrtc11field_trial12FindFullNameENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEE_nid_postfix(WebRtcGuestString* result, WebRtcStringView name) {
    constexpr const char* message = "field_trial::FindFullName requires valid arguments";
    const std::string target = ReadView(name, message);
    const std::string trials = ReadCString(trialsInitString, message);
    std::string_view found;
    std::size_t nextItem = 0;
    while (nextItem < trials.size()) {
        const std::size_t nameEnd = trials.find('/', nextItem);
        if (nameEnd == std::string::npos || nextItem == nameEnd)
            break;
        const std::size_t groupEnd = trials.find('/', nameEnd + 1);
        if (groupEnd == std::string::npos || nameEnd + 1 == groupEnd)
            break;
        const std::string_view trialName(trials.data() + nextItem, nameEnd - nextItem);
        const std::string_view groupName(trials.data() + nameEnd + 1, groupEnd - nameEnd - 1);
        nextItem = groupEnd + 1;
        if (trialName == target) {
            found = groupName;
            break;
        }
    }
    WriteGuestString(result, found, message);
    return result;
}

}
