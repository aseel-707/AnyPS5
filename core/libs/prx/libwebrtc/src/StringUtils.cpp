/* Derived from rtc_base/string_to_number.cc and rtc_base/string_encode.cc@8d78f5de6c27b2c793039989ea381f1428fb0100 */
/*
 *  Copyright 2017 The WebRTC Project Authors. All rights reserved.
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
#include "prx/libwebrtc/include/ModuleStorage.hpp"
#include "prx/libc/GuestStringStorage.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestPtr.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::size_t ChunkBytes = 4096;

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() { errno = savedErrno; }
};

unsigned char AsciiToLower(unsigned char ch) {
    return (ch >= 'A' && ch <= 'Z') ? static_cast<unsigned char>(ch + ('a' - 'A')) : ch;
}

std::string CopyInView(WebRtcStringView view, const char* message) {
    if (view.size == 0)
        return {};
    if (!view.data)
        throw std::invalid_argument(message);
    std::string out;
    std::array<char, ChunkBytes> chunk{};
    ErrnoGuard guard;
    for (std::size_t offset = 0; offset < view.size; offset += chunk.size()) {
        const std::size_t count = std::min(chunk.size(), view.size - offset);
        if (!GuestCopyIn_nid_no_patch(chunk.data(), view.data + offset, count))
            throw std::invalid_argument(message);
        out.append(chunk.data(), count);
    }
    return out;
}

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

void ValidateGuestString(const WebRtcGuestString& string, const char* message) {
    if (string.capacity < WebRtcGuestStringInlineCapacity || string.size > string.capacity)
        throw std::invalid_argument(message);
    if (string.capacity <= WebRtcGuestStringInlineCapacity)
        return;
    if (!string.pointer || string.capacity == std::numeric_limits<std::uint64_t>::max())
        throw std::invalid_argument(message);
    if (string.capacity + 1 >= GuestStringStorage::LargeAllocation) {
        void* raw = nullptr;
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&raw, static_cast<const void* const*>(static_cast<const void*>(string.pointer)) - 1, sizeof(raw)) || !raw)
            throw std::invalid_argument(message);
    }
}

WebRtcGuestString CreateGuestString(std::string_view text) {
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

void RequireWritable(void* address, std::size_t bytes, const char* message) {
    if (!address)
        throw std::invalid_argument(message);
    ErrnoGuard guard;
    const GuestArena::HostWrite hostWrite(address, bytes);
    if (!hostWrite.Open() || !GuestWritable_nid_no_patch(address, bytes))
        throw std::invalid_argument(message);
}

void ValidateVector(const WebRtcGuestStringVector& vec, std::vector<WebRtcGuestString>& existing, const char* message) {
    existing.clear();
    const auto begin = reinterpret_cast<std::uintptr_t>(vec.begin);
    const auto end = reinterpret_cast<std::uintptr_t>(vec.end);
    const auto cap = reinterpret_cast<std::uintptr_t>(vec.capacityEnd);
    if (!begin) {
        if (end || cap)
            throw std::invalid_argument(message);
        return;
    }
    if (end < begin || cap < end || cap == begin)
        throw std::invalid_argument(message);
    if ((end - begin) % sizeof(WebRtcGuestString) != 0 || (cap - begin) % sizeof(WebRtcGuestString) != 0)
        throw std::invalid_argument(message);
    const std::size_t capBytes = cap - begin;
    if (capBytes >= GuestStringStorage::LargeAllocation) {
        void* raw = nullptr;
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&raw, static_cast<const void* const*>(static_cast<const void*>(vec.begin)) - 1, sizeof(raw)) || !raw)
            throw std::invalid_argument(message);
    }
    const std::size_t count = (end - begin) / sizeof(WebRtcGuestString);
    ErrnoGuard guard;
    for (std::size_t i = 0; i < count; ++i) {
        WebRtcGuestString element{};
        if (!GuestCopyIn_nid_no_patch(&element, vec.begin + i, sizeof(WebRtcGuestString)))
            throw std::invalid_argument(message);
        ValidateGuestString(element, message);
        existing.push_back(element);
    }
}

struct TokenListGuard {
    std::vector<WebRtcGuestString> strings;
    bool active = true;

    ~TokenListGuard() {
        if (!active)
            return;
        for (auto& s : strings)
            ReleaseGuestString(s);
    }
};

struct VectorStorageGuard {
    WebRtcGuestString* storage = nullptr;
    std::size_t bytes = 0;
    bool active = false;

    ~VectorStorageGuard() {
        if (active && storage)
            WebRtcModuleStorage::Free(storage, bytes);
    }
};

bool RestoreVectorHeader(WebRtcGuestStringVector* fields, const WebRtcGuestStringVector& original) {
    const auto base = reinterpret_cast<std::uintptr_t>(fields);
    ErrnoGuard guard;
    GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(base + offsetof(WebRtcGuestStringVector, begin)), &original.begin, sizeof(original.begin));
    GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(base + offsetof(WebRtcGuestStringVector, end)), &original.end, sizeof(original.end));
    GuestCopyOut_nid_no_patch(reinterpret_cast<void*>(base + offsetof(WebRtcGuestStringVector, capacityEnd)), &original.capacityEnd, sizeof(original.capacityEnd));
    WebRtcGuestStringVector current{};
    if (!GuestCopyIn_nid_no_patch(&current, fields, sizeof(current)))
        return false;
    return current.begin == original.begin && current.end == original.end && current.capacityEnd == original.capacityEnd;
}

}

extern "C" {

bool APS5_VABI _ZN4absl16EqualsIgnoreCaseENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEES4__nid_postfix(WebRtcStringView piece1, WebRtcStringView piece2) {
    if (piece1.size != piece2.size)
        return false;
    if (piece1.size == 0)
        return true;
    if (!piece1.data || !piece2.data)
        throw std::invalid_argument("absl::EqualsIgnoreCase requires readable string views");
    std::array<char, ChunkBytes> buf1{};
    std::array<char, ChunkBytes> buf2{};
    ErrnoGuard guard;
    for (std::size_t offset = 0; offset < piece1.size; offset += ChunkBytes) {
        const std::size_t count = std::min(ChunkBytes, piece1.size - offset);
        if (!GuestCopyIn_nid_no_patch(buf1.data(), piece1.data + offset, count) ||
            !GuestCopyIn_nid_no_patch(buf2.data(), piece2.data + offset, count))
            throw std::invalid_argument("absl::EqualsIgnoreCase requires readable string views");
        for (std::size_t i = 0; i < count; ++i) {
            if (AsciiToLower(static_cast<unsigned char>(buf1[i])) != AsciiToLower(static_cast<unsigned char>(buf2[i])))
                return false;
        }
    }
    return true;
}

WebRtcOptionalInt64 APS5_VABI _ZN3rtc25string_to_number_internal11ParseSignedENSt8__sce_v217basic_string_viewIcNS1_11char_traitsIcEEEEi_nid_postfix(WebRtcStringView str, int base) {
    WebRtcOptionalInt64 empty{0, false};
    const std::string text = CopyInView(str, "ParseSigned requires a readable string view");
    if (text.empty())
        return empty;
    if (text.find('\0') != std::string::npos)
        return empty;
    const unsigned char first = static_cast<unsigned char>(text[0]);
    if (!std::isdigit(first) && first != '-')
        return empty;
    ErrnoGuard guard;
    errno = 0;
    char* end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, base);
    if (end == text.c_str() + text.size() && errno == 0)
        return WebRtcOptionalInt64{static_cast<std::int64_t>(value), true};
    return empty;
}

WebRtcOptionalFloat APS5_VABI _ZN3rtc25string_to_number_internal18ParseFloatingPointIfEENSt8__sce_v28optionalIT_EENS2_17basic_string_viewIcNS2_11char_traitsIcEEEE_nid_postfix(WebRtcStringView str) {
    WebRtcOptionalFloat empty{};
    empty.storage.nullState = 0;
    empty.engaged = false;
    const std::string text = CopyInView(str, "ParseFloatingPoint requires a readable string view");
    if (text.empty())
        return empty;
    if (text.find('\0') != std::string::npos)
        return empty;
    ErrnoGuard guard;
    errno = 0;
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end == text.c_str() + text.size() && errno == 0) {
        WebRtcOptionalFloat result{};
        result.storage.value = value;
        result.engaged = true;
        return result;
    }
    return empty;
}

std::size_t APS5_VABI _ZN3rtc8tokenizeENSt8__sce_v217basic_string_viewIcNS0_11char_traitsIcEEEEcPNS0_6vectorINS0_12basic_stringIcS3_NS0_9allocatorIcEEEENS7_IS9_EEEE_nid_postfix(
    WebRtcStringView source, char delimiter, WebRtcGuestStringVector* fields) {
    constexpr const char* message = "rtc::tokenize requires valid arguments";
    RequireWritable(fields, sizeof(*fields), message);
    WebRtcGuestStringVector vec{};
    {
        ErrnoGuard guard;
        if (!GuestCopyIn_nid_no_patch(&vec, fields, sizeof(vec)))
            throw std::invalid_argument(message);
    }
    std::vector<WebRtcGuestString> existing;
    ValidateVector(vec, existing, message);
    const std::string text = CopyInView(source, message);

    std::vector<std::string_view> slices;
    std::size_t last = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == delimiter) {
            if (i != last)
                slices.emplace_back(text.data() + last, i - last);
            last = i + 1;
        }
    }
    if (last != text.size())
        slices.emplace_back(text.data() + last, text.size() - last);

    TokenListGuard guard;
    guard.strings.reserve(slices.size());
    for (std::string_view slice : slices)
        guard.strings.push_back(CreateGuestString(slice));

    const std::size_t currentCap = vec.begin ? static_cast<std::size_t>(vec.capacityEnd - vec.begin) : 0;
    WebRtcGuestString* targetStorage = vec.begin;
    WebRtcGuestString* targetCapEnd = vec.capacityEnd;
    VectorStorageGuard storageGuard;
    if (!guard.strings.empty()) {
        if (guard.strings.size() > std::numeric_limits<std::size_t>::max() / sizeof(WebRtcGuestString))
            throw std::bad_alloc();
        const std::size_t newBytes = guard.strings.size() * sizeof(WebRtcGuestString);
        auto* const newStorage = static_cast<WebRtcGuestString*>(WebRtcModuleStorage::Allocate(newBytes));
        storageGuard.storage = newStorage;
        storageGuard.bytes = newBytes;
        storageGuard.active = true;
        ErrnoGuard errnoGuard;
        if (!GuestCopyOut_nid_no_patch(newStorage, guard.strings.data(), newBytes))
            throw std::invalid_argument(message);
        targetStorage = newStorage;
        targetCapEnd = newStorage + guard.strings.size();
    }

    WebRtcGuestStringVector updated{targetStorage, targetStorage + guard.strings.size(), targetCapEnd};
    {
        ErrnoGuard errnoGuard;
        if (!GuestCopyOut_nid_no_patch(fields, &updated, sizeof(updated))) {
            if (!RestoreVectorHeader(fields, vec)) {
                storageGuard.active = false;
                guard.active = false;
            }
            throw std::invalid_argument(message);
        }
    }
    storageGuard.active = false;
    guard.active = false;

    for (auto& oldStr : existing)
        ReleaseGuestString(oldStr);
    if (storageGuard.storage && vec.begin)
        WebRtcModuleStorage::Free(vec.begin, currentCap * sizeof(WebRtcGuestString));

    return guard.strings.size();
}

}
