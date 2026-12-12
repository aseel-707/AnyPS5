// Derived from WebKit/WebKit/Source/WebCore/platform/PasteboardCustomData.cpp@c55364d53f97
/*
 * Copyright (C) 2019 Apple Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. AND ITS CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL APPLE INC. OR ITS CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/PasteboardCustomDataExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using NKWebKit::WebCoreAbi::PasteboardCustomData;
using NKWebKit::WebCoreAbi::PasteboardCustomDataEntry;
using NKWebKit::WebCoreAbi::PasteboardCustomDataPlatformData;
using NKWebKit::WebCoreAbi::SharedBuffer;
using NKWebKit::WtfAbi::Decoder;
using NKWebKit::WtfAbi::SHA1;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using NKWebKit::WtfAbi::StringView;
using NKWebKit::WtfAbi::Vector;

constexpr unsigned kStringImplBufferOwnershipMask = 3u;
constexpr unsigned kStringImplBufferSubstring = 2u;
constexpr std::size_t kSubstringHeaderBytes = 24u + sizeof(StringImpl*);
constexpr unsigned kMaxSupportedSerializationVersion = 1u;
constexpr std::size_t kMaxDecodedBytes = 64u * 1024u * 1024u;
constexpr std::uint32_t kNullStringLength = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint32_t kMaxStringLength = 0x7FFFFFFFu;

struct RawPlatformData {
    union {
        StringImpl* string;
        SharedBuffer* buffer;
    };
    signed char index;
    unsigned char padding[7];
};

struct RawEntry {
    StringImpl* type;
    StringImpl* customData;
    RawPlatformData platformData;
};

struct RawVectorHeader {
    void* buffer;
    unsigned capacity;
    unsigned size;
};

struct RawPasteboardCustomData {
    StringImpl* origin;
    RawVectorHeader data;
};

static_assert(std::is_trivially_copyable_v<RawPlatformData>);
static_assert(sizeof(RawPlatformData) == sizeof(PasteboardCustomDataPlatformData));
static_assert(offsetof(RawPlatformData, string) == offsetof(PasteboardCustomDataPlatformData, string));
static_assert(offsetof(RawPlatformData, index) == offsetof(PasteboardCustomDataPlatformData, index));

static_assert(std::is_trivially_copyable_v<RawEntry>);
static_assert(sizeof(RawEntry) == sizeof(PasteboardCustomDataEntry));
static_assert(offsetof(RawEntry, type) == offsetof(PasteboardCustomDataEntry, type));
static_assert(offsetof(RawEntry, customData) == offsetof(PasteboardCustomDataEntry, customData));
static_assert(offsetof(RawEntry, platformData) == offsetof(PasteboardCustomDataEntry, platformData));

static_assert(std::is_trivially_copyable_v<RawVectorHeader>);
static_assert(sizeof(RawVectorHeader) == sizeof(Vector<PasteboardCustomDataEntry>));

static_assert(std::is_trivially_copyable_v<RawPasteboardCustomData>);
static_assert(sizeof(RawPasteboardCustomData) == sizeof(PasteboardCustomData));
static_assert(offsetof(RawPasteboardCustomData, origin) == offsetof(PasteboardCustomData, origin));
static_assert(offsetof(RawPasteboardCustomData, data) == offsetof(PasteboardCustomData, data));

RawEntry MakeEmptyRawEntry() {
    RawEntry entry{};
    entry.platformData.string = nullptr;
    entry.platformData.index = PasteboardCustomDataPlatformData::kIndexString;
    return entry;
}

RawEntry MakeMovedFromRawEntry() {
    RawEntry entry{};
    entry.platformData.string = nullptr;
    entry.platformData.index = PasteboardCustomDataPlatformData::kIndexValueless;
    return entry;
}

void RequireReadableGuestBytes(const void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    GuestArena::GuestArenaPrepareHostRead_nid_no_patch(pointer, size);
    if (!GuestReadable_nid_no_patch(pointer, size)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    const GuestArena::HostWrite guard(pointer, size);
    if (!guard.Open() || !GuestWritable_nid_no_patch(pointer, size)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
}

template <typename T>
T ReadGuestValue(const void* pointer, const char* function) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    return value;
}

template <typename T>
void WriteGuestValue(void* pointer, const T& value, const char* function) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    if (!GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
}

void ValidatePlatformIndex(signed char index, const char* function) {
    if (index != PasteboardCustomDataPlatformData::kIndexValueless &&
        index != PasteboardCustomDataPlatformData::kIndexString &&
        index != PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
}

struct PlannedStringState {
    StringImpl* impl;
    unsigned refCount;
    unsigned hashAndFlags;
};

struct PlannedBufferState {
    SharedBuffer* buffer;
    unsigned refCount;
};

struct PlannedRefLedger {
    std::vector<PlannedStringState> strings;
    std::vector<PlannedBufferState> buffers;
};

PlannedStringState& EnsurePlannedString(StringImpl* impl, PlannedRefLedger& ledger, const char* function) {
    for (auto& state : ledger.strings) {
        if (state.impl == impl) return state;
    }
    const StringImpl header = ReadGuestValue<StringImpl>(impl, function);
    RequireWritableGuestBytes(impl, sizeof(StringImpl), function);
    ledger.strings.push_back({impl, header.refCount, header.hashAndFlags});
    return ledger.strings.back();
}

PlannedBufferState& EnsurePlannedBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    for (auto& state : ledger.buffers) {
        if (state.buffer == buffer) return state;
    }
    const SharedBuffer header = ReadGuestValue<SharedBuffer>(buffer, function);
    RequireWritableGuestBytes(buffer, sizeof(SharedBuffer), function);
    if (header.refCount == 0u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    ledger.buffers.push_back({buffer, header.refCount});
    return ledger.buffers.back();
}

void SimulateRetainString(StringImpl* impl, PlannedRefLedger& ledger, const char* function) {
    if (!impl) return;
    auto& state = EnsurePlannedString(impl, ledger, function);
    state.refCount += 2u;
}

void SimulateRetainBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    if (!buffer) return;
    auto& state = EnsurePlannedBuffer(buffer, ledger, function);
    if (state.refCount == std::numeric_limits<unsigned>::max()) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    ++state.refCount;
}

void SimulateReleaseString(StringImpl* impl, PlannedRefLedger& ledger, const char* function, unsigned depth = 0u) {
    if (!impl) return;
    if (depth >= 64u) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    auto& state = EnsurePlannedString(impl, ledger, function);
    if (state.refCount != 2u) {
        state.refCount -= 2u;
        return;
    }
    state.refCount = 0u;
    if ((state.hashAndFlags & 48u) != 0u || (state.hashAndFlags & kStringImplBufferOwnershipMask) == 3u) {
        NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if ((state.hashAndFlags & kStringImplBufferOwnershipMask) == kStringImplBufferSubstring) {
        RequireReadableGuestBytes(impl, kSubstringHeaderBytes, function);
        StringImpl* owner = ReadGuestValue<StringImpl*>(reinterpret_cast<const unsigned char*>(impl) + 24, function);
        if (owner) SimulateReleaseString(owner, ledger, function, depth + 1u);
    }
}

void SimulateReleaseBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    if (!buffer) return;
    auto& state = EnsurePlannedBuffer(buffer, ledger, function);
    if (state.refCount <= 1u) {
        NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    --state.refCount;
}

void SimulateRetainEntry(const RawEntry& entry, PlannedRefLedger& ledger, const char* function) {
    ValidatePlatformIndex(entry.platformData.index, function);
    SimulateRetainString(entry.type, ledger, function);
    SimulateRetainString(entry.customData, ledger, function);
    if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        SimulateRetainString(entry.platformData.string, ledger, function);
    } else if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        SimulateRetainBuffer(entry.platformData.buffer, ledger, function);
    }
}

void SimulateReleaseEntry(const RawEntry& entry, PlannedRefLedger& ledger, const char* function) {
    ValidatePlatformIndex(entry.platformData.index, function);
    if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        SimulateReleaseString(entry.platformData.string, ledger, function);
    } else if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        SimulateReleaseBuffer(entry.platformData.buffer, ledger, function);
    }
    SimulateReleaseString(entry.customData, ledger, function);
    SimulateReleaseString(entry.type, ledger, function);
}

struct RetainedString {
    StringImpl* impl;
    unsigned originalRefCount;
};

struct RetainedBuffer {
    SharedBuffer* buffer;
    unsigned originalRefCount;
};

struct CopyGuard {
    std::vector<RetainedString> retainedStrings;
    std::vector<RetainedBuffer> retainedBuffers;
    void* vectorBuffer{nullptr};
    bool armed{true};

    ~CopyGuard() {
        if (!armed) return;
        for (auto it = retainedBuffers.rbegin(); it != retainedBuffers.rend(); ++it) {
            static_cast<void>(GuestCopyOut_nid_no_patch(
                reinterpret_cast<unsigned char*>(it->buffer) + offsetof(SharedBuffer, refCount),
                &it->originalRefCount,
                sizeof(it->originalRefCount)));
        }
        for (auto it = retainedStrings.rbegin(); it != retainedStrings.rend(); ++it) {
            static_cast<void>(GuestCopyOut_nid_no_patch(
                reinterpret_cast<unsigned char*>(it->impl) + offsetof(StringImpl, refCount),
                &it->originalRefCount,
                sizeof(it->originalRefCount)));
        }
        if (vectorBuffer) _ZN3WTF8fastFreeEPv(vectorBuffer);
    }

    CopyGuard() = default;
    CopyGuard(const CopyGuard&) = delete;
    CopyGuard& operator=(const CopyGuard&) = delete;
};

void RetainGuestString(StringImpl* impl, CopyGuard& guard, const char* function) {
    if (!impl) return;
    unsigned original = ReadGuestValue<unsigned>(
        reinterpret_cast<const unsigned char*>(impl) + offsetof(StringImpl, refCount), function);
    unsigned updated = original + 2u;
    guard.retainedStrings.push_back({impl, original});
    WriteGuestValue(reinterpret_cast<unsigned char*>(impl) + offsetof(StringImpl, refCount), updated, function);
}

void RetainGuestBuffer(SharedBuffer* buffer, CopyGuard& guard, const char* function) {
    if (!buffer) return;
    unsigned original = ReadGuestValue<unsigned>(
        reinterpret_cast<const unsigned char*>(buffer) + offsetof(SharedBuffer, refCount), function);
    if (original == 0u || original == std::numeric_limits<unsigned>::max()) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    unsigned updated = original + 1u;
    guard.retainedBuffers.push_back({buffer, original});
    WriteGuestValue(reinterpret_cast<unsigned char*>(buffer) + offsetof(SharedBuffer, refCount), updated, function);
}

void ReleaseGuestBuffer(SharedBuffer* buffer, const char* function) {
    if (!buffer) return;
    unsigned current = ReadGuestValue<unsigned>(
        reinterpret_cast<const unsigned char*>(buffer) + offsetof(SharedBuffer, refCount), function);
    if (current == 0u) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    if (current == 1u) NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
    unsigned updated = current - 1u;
    WriteGuestValue(reinterpret_cast<unsigned char*>(buffer) + offsetof(SharedBuffer, refCount), updated, function);
}

RawEntry BuildClonedEntry(const RawEntry& source, CopyGuard& guard, const char* function) {
    ValidatePlatformIndex(source.platformData.index, function);
    RawEntry result = MakeEmptyRawEntry();
    result.type = source.type;
    result.customData = source.customData;
    RetainGuestString(source.type, guard, function);
    RetainGuestString(source.customData, guard, function);
    if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        result.platformData.string = source.platformData.string;
        result.platformData.index = PasteboardCustomDataPlatformData::kIndexString;
        RetainGuestString(source.platformData.string, guard, function);
    } else if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        result.platformData.buffer = source.platformData.buffer;
        result.platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;
        RetainGuestBuffer(source.platformData.buffer, guard, function);
    }
    return result;
}

void ReleaseRawEntry(const RawEntry& entry, const char* function) {
    if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        NKWebKit::WtfAbi::Release(entry.platformData.string);
    } else if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        ReleaseGuestBuffer(entry.platformData.buffer, function);
    }
    NKWebKit::WtfAbi::Release(entry.customData);
    NKWebKit::WtfAbi::Release(entry.type);
}

void ValidateReleasableVectorHeader(const RawVectorHeader& header, const char* function) {
    if (!header.buffer) {
        if (header.size != 0u || header.capacity != 0u) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
        return;
    }
    if (header.size > header.capacity) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if (header.capacity > std::numeric_limits<std::size_t>::max() / sizeof(RawEntry)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const std::size_t checkBytes = header.capacity ? static_cast<std::size_t>(header.capacity) * sizeof(RawEntry) : 1u;
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(header.buffer);
    if (checkBytes > std::numeric_limits<std::uintptr_t>::max() - baseAddress) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    RequireReadableGuestBytes(header.buffer, checkBytes, function);
    RequireWritableGuestBytes(header.buffer, checkBytes, function);
}

std::vector<RawEntry> ReadGuestEntries(const RawVectorHeader& header, const char* function) {
    std::vector<RawEntry> entries;
    if (!header.size) return entries;
    if (!header.buffer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    if (header.size > header.capacity) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    if (header.size > std::numeric_limits<std::size_t>::max() / sizeof(RawEntry)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const std::size_t totalBytes = static_cast<std::size_t>(header.size) * sizeof(RawEntry);
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(header.buffer);
    if (totalBytes > std::numeric_limits<std::uintptr_t>::max() - baseAddress) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    RequireReadableGuestBytes(header.buffer, totalBytes, function);
    entries.resize(header.size);
    if (!GuestCopyIn_nid_no_patch(entries.data(), header.buffer, totalBytes)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    return entries;
}

void ConstructEntryDefault(PasteboardCustomDataEntry* self, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry empty = MakeEmptyRawEntry();
    WriteGuestValue(self, empty, function);
}

void ConstructEntryCopy(PasteboardCustomDataEntry* self, const PasteboardCustomDataEntry* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    PlannedRefLedger ledger;
    SimulateRetainEntry(source, ledger, function);
    CopyGuard guard;
    const RawEntry cloned = BuildClonedEntry(source, guard, function);
    WriteGuestValue(self, cloned, function);
    guard.armed = false;
}

void ConstructEntryMove(PasteboardCustomDataEntry* self, PasteboardCustomDataEntry* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(other, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    ValidatePlatformIndex(source.platformData.index, function);
    if (self == other) return;
    const RawEntry movedFrom = MakeMovedFromRawEntry();
    WriteGuestValue(self, source, function);
    WriteGuestValue(other, movedFrom, function);
}

PasteboardCustomDataEntry& AssignEntryCopy(
    PasteboardCustomDataEntry* self,
    const PasteboardCustomDataEntry* other,
    const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry target = ReadGuestValue<RawEntry>(self, function);
    ValidatePlatformIndex(target.platformData.index, function);
    if (self == other) return *self;

    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    PlannedRefLedger ledger;
    SimulateRetainEntry(source, ledger, function);
    SimulateReleaseEntry(target, ledger, function);

    CopyGuard guard;
    const RawEntry cloned = BuildClonedEntry(source, guard, function);
    WriteGuestValue(self, cloned, function);
    guard.armed = false;
    ReleaseRawEntry(target, function);
    return *self;
}

PasteboardCustomDataEntry& AssignEntryMove(
    PasteboardCustomDataEntry* self,
    PasteboardCustomDataEntry* other,
    const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(other, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry target = ReadGuestValue<RawEntry>(self, function);
    ValidatePlatformIndex(target.platformData.index, function);
    if (self == other) return *self;

    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    ValidatePlatformIndex(source.platformData.index, function);
    PlannedRefLedger ledger;
    SimulateReleaseEntry(target, ledger, function);

    const RawEntry movedFrom = MakeMovedFromRawEntry();
    WriteGuestValue(self, source, function);
    WriteGuestValue(other, movedFrom, function);
    ReleaseRawEntry(target, function);
    return *self;
}

void ConstructCustomDataDefault(PasteboardCustomData* self, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData empty{};
    WriteGuestValue(self, empty, function);
}

void ConstructCustomDataFromParts(
    PasteboardCustomData* self,
    String* origin,
    Vector<PasteboardCustomDataEntry>* data,
    const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(origin, sizeof(String), function);
    RequireWritableGuestBytes(data, sizeof(RawVectorHeader), function);
    StringImpl* originImpl = ReadGuestValue<StringImpl*>(origin, function);
    const RawVectorHeader dataHeader = ReadGuestValue<RawVectorHeader>(data, function);
    const RawPasteboardCustomData built{originImpl, dataHeader};
    const StringImpl* nullOrigin = nullptr;
    const RawVectorHeader emptyVector{};
    WriteGuestValue(self, built, function);
    WriteGuestValue(origin, nullOrigin, function);
    WriteGuestValue(data, emptyVector, function);
}

void ConstructCustomDataMove(PasteboardCustomData* self, PasteboardCustomData* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(other, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    if (self == other) return;
    const RawPasteboardCustomData empty{};
    WriteGuestValue(self, source, function);
    WriteGuestValue(other, empty, function);
}

void ConstructCustomDataCopy(PasteboardCustomData* self, const PasteboardCustomData* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    const auto sourceEntries = ReadGuestEntries(source.data, function);

    PlannedRefLedger ledger;
    SimulateRetainString(source.origin, ledger, function);
    for (const auto& entry : sourceEntries) {
        SimulateRetainEntry(entry, ledger, function);
    }

    CopyGuard guard;
    RawPasteboardCustomData built{};
    built.origin = source.origin;
    RetainGuestString(source.origin, guard, function);
    if (!sourceEntries.empty()) {
        std::vector<RawEntry> clonedEntries;
        clonedEntries.reserve(sourceEntries.size());
        for (const auto& entry : sourceEntries) {
            clonedEntries.push_back(BuildClonedEntry(entry, guard, function));
        }
        guard.vectorBuffer = _ZN3WTF10fastMallocEm(clonedEntries.size() * sizeof(RawEntry));
        std::memcpy(guard.vectorBuffer, clonedEntries.data(), clonedEntries.size() * sizeof(RawEntry));
        built.data.buffer = guard.vectorBuffer;
        built.data.capacity = static_cast<unsigned>(clonedEntries.size());
        built.data.size = static_cast<unsigned>(clonedEntries.size());
    }
    WriteGuestValue(self, built, function);
    guard.armed = false;
}

void DestroyCustomData(PasteboardCustomData* self, const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData raw = ReadGuestValue<RawPasteboardCustomData>(self, function);
    ValidateReleasableVectorHeader(raw.data, function);
    const auto entries = ReadGuestEntries(raw.data, function);

    PlannedRefLedger ledger;
    for (const auto& entry : entries) {
        SimulateReleaseEntry(entry, ledger, function);
    }
    SimulateReleaseString(raw.origin, ledger, function);

    const RawPasteboardCustomData empty{};
    WriteGuestValue(self, empty, function);
    for (const auto& entry : entries) {
        ReleaseRawEntry(entry, function);
    }
    if (raw.data.buffer) _ZN3WTF8fastFreeEPv(raw.data.buffer);
    NKWebKit::WtfAbi::Release(raw.origin);
}

PasteboardCustomData& AssignCustomDataCopy(
    PasteboardCustomData* self,
    const PasteboardCustomData* other,
    const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData target = ReadGuestValue<RawPasteboardCustomData>(self, function);
    if (self == other) return *self;

    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    const auto sourceEntries = ReadGuestEntries(source.data, function);
    ValidateReleasableVectorHeader(target.data, function);
    const auto oldEntries = ReadGuestEntries(target.data, function);

    PlannedRefLedger ledger;
    SimulateRetainString(source.origin, ledger, function);
    for (const auto& entry : sourceEntries) {
        SimulateRetainEntry(entry, ledger, function);
    }
    for (const auto& entry : oldEntries) {
        SimulateReleaseEntry(entry, ledger, function);
    }
    SimulateReleaseString(target.origin, ledger, function);

    CopyGuard guard;
    RawPasteboardCustomData built{};
    built.origin = source.origin;
    RetainGuestString(source.origin, guard, function);
    if (!sourceEntries.empty()) {
        std::vector<RawEntry> clonedEntries;
        clonedEntries.reserve(sourceEntries.size());
        for (const auto& entry : sourceEntries) {
            clonedEntries.push_back(BuildClonedEntry(entry, guard, function));
        }
        guard.vectorBuffer = _ZN3WTF10fastMallocEm(clonedEntries.size() * sizeof(RawEntry));
        std::memcpy(guard.vectorBuffer, clonedEntries.data(), clonedEntries.size() * sizeof(RawEntry));
        built.data.buffer = guard.vectorBuffer;
        built.data.capacity = static_cast<unsigned>(clonedEntries.size());
        built.data.size = static_cast<unsigned>(clonedEntries.size());
    }
    WriteGuestValue(self, built, function);
    guard.armed = false;

    for (const auto& entry : oldEntries) {
        ReleaseRawEntry(entry, function);
    }
    if (target.data.buffer) _ZN3WTF8fastFreeEPv(target.data.buffer);
    NKWebKit::WtfAbi::Release(target.origin);
    return *self;
}

std::uint32_t Sha1Rotate(int n, std::uint32_t x) {
    return (x << n) | (x >> (32 - n));
}

std::uint32_t Sha1F(int t, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
    if (t < 20) return (b & c) | ((~b) & d);
    if (t < 40) return b ^ c ^ d;
    if (t < 60) return (b & c) | (b & d) | (c & d);
    return b ^ c ^ d;
}

std::uint32_t Sha1K(int t) {
    if (t < 20) return 0x5a827999u;
    if (t < 40) return 0x6ed9eba1u;
    if (t < 60) return 0x8f1bbcdcu;
    return 0xca62c1d6u;
}

void Sha1Process(SHA1& sha1) {
    std::uint32_t w[80];
    for (int t = 0; t < 16; ++t) {
        w[t] = (static_cast<std::uint32_t>(sha1.buffer[t * 4]) << 24) |
               (static_cast<std::uint32_t>(sha1.buffer[t * 4 + 1]) << 16) |
               (static_cast<std::uint32_t>(sha1.buffer[t * 4 + 2]) << 8) |
               static_cast<std::uint32_t>(sha1.buffer[t * 4 + 3]);
    }
    for (int t = 16; t < 80; ++t) {
        w[t] = Sha1Rotate(1, w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16]);
    }
    std::uint32_t a = sha1.hash[0];
    std::uint32_t b = sha1.hash[1];
    std::uint32_t c = sha1.hash[2];
    std::uint32_t d = sha1.hash[3];
    std::uint32_t e = sha1.hash[4];
    for (int t = 0; t < 80; ++t) {
        std::uint32_t temp = Sha1Rotate(5, a) + Sha1F(t, b, c, d) + e + w[t] + Sha1K(t);
        e = d;
        d = c;
        c = Sha1Rotate(30, b);
        b = a;
        a = temp;
    }
    sha1.hash[0] += a;
    sha1.hash[1] += b;
    sha1.hash[2] += c;
    sha1.hash[3] += d;
    sha1.hash[4] += e;
    sha1.cursor = 0;
}

void Sha1Add(SHA1& sha1, const std::uint8_t* data, std::size_t length) {
    for (std::size_t i = 0; i < length; ++i) {
        sha1.buffer[sha1.cursor++] = data[i];
        ++sha1.totalBytes;
        if (sha1.cursor == 64) Sha1Process(sha1);
    }
}

std::size_t DecoderRemaining(const Decoder& dec) {
    if (!dec.bufferData || !dec.bufferPosition) return 0;
    const auto data = reinterpret_cast<std::uintptr_t>(dec.bufferData);
    const auto position = reinterpret_cast<std::uintptr_t>(dec.bufferPosition);
    std::uintptr_t end = 0;
    if (__builtin_add_overflow(data, dec.bufferSize, &end) || position < data || position > end) return 0;
    return static_cast<std::size_t>(end - position);
}

bool DecodeBytes(Decoder& dec, unsigned salt, void* out, std::size_t size, const char* function) {
    if (size > DecoderRemaining(dec)) return false;
    if (size) {
        if (!GuestCopyIn_nid_no_patch(out, dec.bufferPosition, size)) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
        dec.bufferPosition += size;
    }
    Sha1Add(dec.sha1, reinterpret_cast<const std::uint8_t*>(&salt), sizeof(salt));
    if (size) Sha1Add(dec.sha1, static_cast<const std::uint8_t*>(out), size);
    return true;
}

template <typename T>
std::optional<T> DecodeNumber(Decoder& dec, unsigned salt, const char* function) {
    T value{};
    if (!DecodeBytes(dec, salt, &value, sizeof(T), function)) return std::nullopt;
    return value;
}

std::optional<String> DecodeString(Decoder& dec, std::size_t& decodedBytes, const char* function) {
    const auto length = DecodeNumber<std::uint32_t>(dec, 11u, function);
    if (!length) return std::nullopt;
    if (*length == kNullStringLength) return String();
    const auto is8Bit = DecodeNumber<std::uint8_t>(dec, 3u, function);
    if (!is8Bit) return std::nullopt;
    const bool eightBit = (*is8Bit != 0u);
    const std::size_t unitSize = eightBit ? 1u : sizeof(char16_t);
    if (*length > kMaxStringLength || *length > std::numeric_limits<std::size_t>::max() / unitSize) {
        return std::nullopt;
    }
    const std::size_t byteLength = static_cast<std::size_t>(*length) * unitSize;
    if (byteLength > DecoderRemaining(dec) || byteLength > kMaxDecodedBytes - decodedBytes) {
        return std::nullopt;
    }
    if (byteLength) {
        RequireReadableGuestBytes(dec.bufferPosition, byteLength, function);
    }
    void* characters = nullptr;
    String result(NKWebKit::WtfAbi::CreateUninitialized(*length, eightBit, characters));
    if (!DecodeBytes(dec, 101u, characters, byteLength, function)) {
        return std::nullopt;
    }
    decodedBytes += byteLength;
    return result;
}

bool StringsEqual(const String& a, const String& b) {
    if (a.impl == b.impl) return true;
    if (!a.impl || !b.impl) return false;
    const StringView viewA = NKWebKit::WtfAbi::ViewOf(a.impl);
    const StringView viewB = NKWebKit::WtfAbi::ViewOf(b.impl);
    if (viewA.length != viewB.length) return false;
    for (unsigned i = 0; i < viewA.length; ++i) {
        if (NKWebKit::WtfAbi::CodeUnitAt(viewA, i) != NKWebKit::WtfAbi::CodeUnitAt(viewB, i)) {
            return false;
        }
    }
    return true;
}

void AppendEntry(Vector<PasteboardCustomDataEntry>& vec, PasteboardCustomDataEntry&& entry) {
    if (vec.size == vec.capacity) {
        const unsigned newCap = vec.capacity ? vec.capacity * 2u : 4u;
        auto* newBuf = static_cast<PasteboardCustomDataEntry*>(_ZN3WTF10fastMallocEm(newCap * sizeof(PasteboardCustomDataEntry)));
        for (unsigned i = 0; i < vec.size; ++i) {
            new (&newBuf[i]) PasteboardCustomDataEntry(std::move(vec.buffer[i]));
            vec.buffer[i].~PasteboardCustomDataEntry();
        }
        if (vec.buffer) _ZN3WTF8fastFreeEPv(vec.buffer);
        vec.buffer = newBuf;
        vec.capacity = newCap;
    }
    new (&vec.buffer[vec.size++]) PasteboardCustomDataEntry(std::move(entry));
}

void WriteStringInCustomData(PasteboardCustomData& target, const String& type, const String& value) {
    unsigned foundIndex = target.data.size;
    for (unsigned i = 0; i < target.data.size; ++i) {
        if (StringsEqual(target.data[i].type, type)) {
            foundIndex = i;
            break;
        }
    }
    PasteboardCustomDataEntry entry;
    if (foundIndex < target.data.size) {
        entry = std::move(target.data[foundIndex]);
        for (unsigned i = foundIndex + 1u; i < target.data.size; ++i) {
            target.data[i - 1u] = std::move(target.data[i]);
        }
        target.data[target.data.size - 1u].~PasteboardCustomDataEntry();
        --target.data.size;
    } else {
        entry.type = type;
    }
    entry.customData = value;
    AppendEntry(target.data, std::move(entry));
}

PasteboardCustomData DecodeFromPersistence(Decoder* guestDecoder, const char* function) {
    RequireWritableGuestBytes(guestDecoder, sizeof(Decoder), function);
    Decoder dec = ReadGuestValue<Decoder>(guestDecoder, function);
    auto commitDecoder = [&]() {
        WriteGuestValue(guestDecoder, dec, function);
    };

    const auto version = DecodeNumber<std::uint32_t>(dec, 11u, function);
    if (!version || *version > kMaxSupportedSerializationVersion) {
        commitDecoder();
        return {};
    }

    std::size_t decodedBytes = 0;
    auto origin = DecodeString(dec, decodedBytes, function);
    if (!origin) {
        commitDecoder();
        return {};
    }

    const auto mapSize = DecodeNumber<std::uint64_t>(dec, 13u, function);
    if (!mapSize || *mapSize > DecoderRemaining(dec) / 8u) {
        commitDecoder();
        return {};
    }

    std::vector<std::pair<String, String>> customMap;
    customMap.reserve(static_cast<std::size_t>(*mapSize));
    for (std::uint64_t i = 0; i < *mapSize; ++i) {
        auto key = DecodeString(dec, decodedBytes, function);
        if (!key || !key->impl) {
            commitDecoder();
            return {};
        }
        auto value = DecodeString(dec, decodedBytes, function);
        if (!value) {
            commitDecoder();
            return {};
        }
        for (const auto& existing : customMap) {
            if (StringsEqual(existing.first, *key)) {
                commitDecoder();
                return {};
            }
        }
        customMap.emplace_back(std::move(*key), std::move(*value));
    }

    const auto orderedSize = DecodeNumber<std::uint64_t>(dec, 13u, function);
    if (!orderedSize || *orderedSize > DecoderRemaining(dec) / 4u) {
        commitDecoder();
        return {};
    }

    std::vector<String> orderedTypes;
    orderedTypes.reserve(static_cast<std::size_t>(*orderedSize));
    for (std::uint64_t i = 0; i < *orderedSize; ++i) {
        auto type = DecodeString(dec, decodedBytes, function);
        if (!type) {
            commitDecoder();
            return {};
        }
        orderedTypes.push_back(std::move(*type));
    }

    commitDecoder();

    PasteboardCustomData result;
    result.origin = std::move(*origin);
    for (const auto& type : orderedTypes) {
        String customValue;
        for (const auto& kv : customMap) {
            if (StringsEqual(kv.first, type)) {
                customValue = kv.second;
                break;
            }
        }
        WriteStringInCustomData(result, type, customValue);
    }
    return result;
}

}  // namespace

extern "C" {

PasteboardCustomData APS5_VABI _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(
    Decoder* decoder) {
    return DecodeFromPersistence(decoder, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(
    PasteboardCustomDataEntry* self,
    PasteboardCustomDataEntry* other) {
    ConstructEntryMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(
    PasteboardCustomDataEntry* self,
    const PasteboardCustomDataEntry* other) {
    ConstructEntryCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1Ev(
    PasteboardCustomDataEntry* self) {
    ConstructEntryDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2EOS1_(
    PasteboardCustomDataEntry* self,
    PasteboardCustomDataEntry* other) {
    ConstructEntryMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_(
    PasteboardCustomDataEntry* self,
    const PasteboardCustomDataEntry* other) {
    ConstructEntryCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2Ev(
    PasteboardCustomDataEntry* self) {
    ConstructEntryDefault(self, __func__);
}

PasteboardCustomDataEntry& APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(
    PasteboardCustomDataEntry* self,
    PasteboardCustomDataEntry* other) {
    return AssignEntryMove(self, other, __func__);
}

PasteboardCustomDataEntry& APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(
    PasteboardCustomDataEntry* self,
    const PasteboardCustomDataEntry* other) {
    return AssignEntryCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
    PasteboardCustomData* self,
    String* origin,
    Vector<PasteboardCustomDataEntry>* data) {
    ConstructCustomDataFromParts(self, origin, data, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1EOS0_(
    PasteboardCustomData* self,
    PasteboardCustomData* other) {
    ConstructCustomDataMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1ERKS0_(
    PasteboardCustomData* self,
    const PasteboardCustomData* other) {
    ConstructCustomDataCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1Ev(
    PasteboardCustomData* self) {
    ConstructCustomDataDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
    PasteboardCustomData* self,
    String* origin,
    Vector<PasteboardCustomDataEntry>* data) {
    ConstructCustomDataFromParts(self, origin, data, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2EOS0_(
    PasteboardCustomData* self,
    PasteboardCustomData* other) {
    ConstructCustomDataMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2ERKS0_(
    PasteboardCustomData* self,
    const PasteboardCustomData* other) {
    ConstructCustomDataCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2Ev(
    PasteboardCustomData* self) {
    ConstructCustomDataDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataD1Ev(
    PasteboardCustomData* self) {
    DestroyCustomData(self, __func__);
}

void APS5_VABI _ZN7WebCore20PasteboardCustomDataD2Ev(
    PasteboardCustomData* self) {
    DestroyCustomData(self, __func__);
}

PasteboardCustomData& APS5_VABI _ZN7WebCore20PasteboardCustomDataaSERKS0_(
    PasteboardCustomData* self,
    const PasteboardCustomData* other) {
    return AssignCustomDataCopy(self, other, __func__);
}

}
