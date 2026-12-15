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
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace NKWebKit {
bool LookupAllocationSize(const void* ptr, std::size_t& outSize);
}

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
constexpr unsigned kStringImplBufferOwned = 1u;
constexpr unsigned kStringImplBufferSubstring = 2u;
constexpr std::size_t kSubstringHeaderBytes = 24u + sizeof(StringImpl*);
constexpr unsigned kMaxSupportedSerializationVersion = 1u;
constexpr std::size_t kMaxDecodedBytes = 64u * 1024u * 1024u;
constexpr std::uint64_t kMaxDecodedCollectionSize = 65536u;
constexpr std::uint32_t kNullStringLength = std::numeric_limits<std::uint32_t>::max();
constexpr std::uint32_t kMaxStringLength = 0x7FFFFFFFu;

struct ErrnoGuard {
    int saved{errno};
    ~ErrnoGuard() { errno = saved; }
};

struct FastMallocGuard {
    void* ptr{nullptr};

    ~FastMallocGuard() {
        if (ptr) {
            try {
                _ZN3WTF8fastFreeEPv(ptr);
            } catch (...) {
            }
        }
    }

    FastMallocGuard() = default;
    FastMallocGuard(const FastMallocGuard&) = delete;
    FastMallocGuard& operator=(const FastMallocGuard&) = delete;
};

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

bool RangesOverlap(const void* a, std::size_t sizeA, const void* b, std::size_t sizeB) {
    if (!sizeA || !sizeB) return false;
    const auto startA = reinterpret_cast<std::uintptr_t>(a);
    const auto startB = reinterpret_cast<std::uintptr_t>(b);
    if (sizeA > std::numeric_limits<std::uintptr_t>::max() - startA) return true;
    if (sizeB > std::numeric_limits<std::uintptr_t>::max() - startB) return true;
    return startA < startB + sizeB && startB < startA + sizeA;
}

void RequireReadableGuestBytes(const void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    bool ok = false;
    {
        ErrnoGuard guard;
        GuestArena::GuestArenaPrepareHostRead_nid_no_patch(pointer, size);
        ok = GuestReadable_nid_no_patch(pointer, size);
    }
    if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    bool ok = false;
    {
        ErrnoGuard guard;
        const GuestArena::HostWrite hostWrite(pointer, size);
        ok = hostWrite.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
}

template <typename T>
T ReadGuestValue(const void* pointer, const char* function) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    T value{};
    bool ok = false;
    {
        ErrnoGuard guard;
        ok = GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T));
    }
    if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    return value;
}

template <typename T>
bool TryWriteGuestValue(void* pointer, const T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer) return false;
    ErrnoGuard guard;
    return GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T));
}

template <typename T>
void BestEffortRestoreGuestValue(void* pointer, const T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer) return;
    try {
        ErrnoGuard guard;
        static_cast<void>(GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T)));
    } catch (...) {
    }
}

template <typename T>
void WriteGuestValue(void* pointer, const T& value, const char* function) {
    if (!TryWriteGuestValue(pointer, value)) {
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

void ValidateLiveSharedBuffer(SharedBuffer* buffer, const char* function) {
    if (!buffer) return;
    const SharedBuffer header = ReadGuestValue<SharedBuffer>(buffer, function);
    RequireWritableGuestBytes(buffer, sizeof(SharedBuffer), function);
    if (header.refCount == 0u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
}

struct PlannedStringState {
    unsigned refCount;
    unsigned hashAndFlags;
    const void* data;
    unsigned retainDelta{0u};
    bool destroyed{false};
};

struct PlannedBufferState {
    unsigned refCount;
    unsigned retainDelta{0u};
    unsigned releaseDelta{0u};
};

struct PlannedRefLedger {
    std::unordered_map<StringImpl*, PlannedStringState> strings;
    std::unordered_map<SharedBuffer*, PlannedBufferState> buffers;
    std::vector<StringImpl*> stringOrder;
    std::vector<SharedBuffer*> bufferOrder;
    std::unordered_set<const void*> freedAllocations;
};

PlannedStringState& EnsurePlannedString(StringImpl* impl, PlannedRefLedger& ledger, const char* function) {
    const auto it = ledger.strings.find(impl);
    if (it != ledger.strings.end()) return it->second;
    const StringImpl header = ReadGuestValue<StringImpl>(impl, function);
    RequireWritableGuestBytes(impl, sizeof(StringImpl), function);
    if (header.refCount < 2u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    ledger.stringOrder.push_back(impl);
    auto [inserted, _] = ledger.strings.emplace(
        impl, PlannedStringState{header.refCount, header.hashAndFlags, header.data, 0u, false});
    return inserted->second;
}

PlannedBufferState& EnsurePlannedBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    const auto it = ledger.buffers.find(buffer);
    if (it != ledger.buffers.end()) return it->second;
    const SharedBuffer header = ReadGuestValue<SharedBuffer>(buffer, function);
    RequireWritableGuestBytes(buffer, sizeof(SharedBuffer), function);
    if (header.refCount == 0u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    ledger.bufferOrder.push_back(buffer);
    auto [inserted, _] = ledger.buffers.emplace(buffer, PlannedBufferState{header.refCount, 0u, 0u});
    return inserted->second;
}

void SimulateRetainString(StringImpl* impl, PlannedRefLedger& ledger, const char* function) {
    if (!impl) return;
    auto& state = EnsurePlannedString(impl, ledger, function);
    if (state.destroyed || state.refCount > std::numeric_limits<unsigned>::max() - 2u ||
        state.retainDelta > std::numeric_limits<unsigned>::max() - 2u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    state.refCount += 2u;
    state.retainDelta += 2u;
}

void SimulateRetainBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    if (!buffer) return;
    auto& state = EnsurePlannedBuffer(buffer, ledger, function);
    if (state.refCount == std::numeric_limits<unsigned>::max() ||
        state.retainDelta == std::numeric_limits<unsigned>::max()) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    ++state.refCount;
    ++state.retainDelta;
}

void SimulateReleaseString(StringImpl* impl, PlannedRefLedger& ledger, const char* function, unsigned depth = 0u) {
    if (!impl) return;
    if (depth >= 64u) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    auto& state = EnsurePlannedString(impl, ledger, function);
    if (state.destroyed || state.refCount < 2u) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if (state.refCount != 2u) {
        state.refCount -= 2u;
        return;
    }
    state.refCount = 0u;
    state.destroyed = true;
    const unsigned ownership = state.hashAndFlags & kStringImplBufferOwnershipMask;
    if ((state.hashAndFlags & 48u) != 0u || ownership == 3u) {
        NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const std::size_t requiredImplBytes =
        (ownership == kStringImplBufferSubstring) ? kSubstringHeaderBytes : sizeof(StringImpl);
    std::size_t implAllocSize = 0;
    if (!NKWebKit::LookupAllocationSize(impl, implAllocSize) || implAllocSize < requiredImplBytes) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if (!ledger.freedAllocations.insert(impl).second) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if (ownership == kStringImplBufferOwned) {
        if (state.data) {
            std::size_t dataAllocSize = 0;
            if (!NKWebKit::LookupAllocationSize(state.data, dataAllocSize)) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
            if (!ledger.freedAllocations.insert(state.data).second) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
        }
    } else if (ownership == kStringImplBufferSubstring) {
        RequireReadableGuestBytes(impl, kSubstringHeaderBytes, function);
        StringImpl* owner = ReadGuestValue<StringImpl*>(reinterpret_cast<const unsigned char*>(impl) + 24, function);
        if (owner) SimulateReleaseString(owner, ledger, function, depth + 1u);
    }
}

void SimulateReleaseBuffer(SharedBuffer* buffer, PlannedRefLedger& ledger, const char* function) {
    if (!buffer) return;
    auto& state = EnsurePlannedBuffer(buffer, ledger, function);
    if (state.refCount == 0u || state.releaseDelta == std::numeric_limits<unsigned>::max()) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    if (state.refCount == 1u) {
        NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    --state.refCount;
    ++state.releaseDelta;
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

struct AppliedStringRetain {
    StringImpl* impl;
    unsigned originalRefCount;
};

struct AppliedBufferRetain {
    SharedBuffer* buffer;
    unsigned originalRefCount;
};

void RestoreAppliedRetains(
    const std::vector<AppliedStringRetain>& appliedStrings,
    const std::vector<AppliedBufferRetain>& appliedBuffers) {
    for (auto it = appliedBuffers.rbegin(); it != appliedBuffers.rend(); ++it) {
        BestEffortRestoreGuestValue(
            reinterpret_cast<unsigned char*>(it->buffer) + offsetof(SharedBuffer, refCount),
            it->originalRefCount);
    }
    for (auto it = appliedStrings.rbegin(); it != appliedStrings.rend(); ++it) {
        BestEffortRestoreGuestValue(
            reinterpret_cast<unsigned char*>(it->impl) + offsetof(StringImpl, refCount),
            it->originalRefCount);
    }
}

void ApplyPlannedBufferUpdates(
    const PlannedRefLedger& ledger,
    std::vector<AppliedBufferRetain>& appliedBuffers,
    const char* function) {
    for (SharedBuffer* buffer : ledger.bufferOrder) {
        const auto& state = ledger.buffers.at(buffer);
        if (!state.retainDelta && !state.releaseDelta) continue;
        auto* refPtr = reinterpret_cast<unsigned char*>(buffer) + offsetof(SharedBuffer, refCount);
        const unsigned original = ReadGuestValue<unsigned>(refPtr, function);
        if (original == 0u || original > std::numeric_limits<unsigned>::max() - state.retainDelta) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
        const unsigned afterRetain = original + state.retainDelta;
        if (state.releaseDelta > 0u) {
            if (afterRetain < state.releaseDelta) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
            if (afterRetain == state.releaseDelta) {
                NotImplementedAt_nid_no_patch(function, __FILE__, __LINE__);
            }
        }
        const unsigned updated = afterRetain - state.releaseDelta;
        if (updated != original) {
            if (!TryWriteGuestValue(refPtr, updated)) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
            appliedBuffers.push_back({buffer, original});
        }
    }
}

template <typename T>
void CommitRetainsAndPublish(
    const PlannedRefLedger& ledger,
    void* destination,
    const T& builtValue,
    const char* function) {
    std::vector<AppliedStringRetain> appliedStrings;
    std::vector<AppliedBufferRetain> appliedBuffers;
    appliedStrings.reserve(ledger.stringOrder.size());
    appliedBuffers.reserve(ledger.bufferOrder.size());
    try {
        for (StringImpl* impl : ledger.stringOrder) {
            const auto& state = ledger.strings.at(impl);
            if (!state.retainDelta) continue;
            auto* refPtr = reinterpret_cast<unsigned char*>(impl) + offsetof(StringImpl, refCount);
            const unsigned original = ReadGuestValue<unsigned>(refPtr, function);
            if (original < 2u || original > std::numeric_limits<unsigned>::max() - state.retainDelta) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
            const unsigned updated = original + state.retainDelta;
            if (!TryWriteGuestValue(refPtr, updated)) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
            appliedStrings.push_back({impl, original});
        }
        ApplyPlannedBufferUpdates(ledger, appliedBuffers, function);
        if (!TryWriteGuestValue(destination, builtValue)) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
    } catch (...) {
        RestoreAppliedRetains(appliedStrings, appliedBuffers);
        throw;
    }
}

RawEntry BuildClonedRawEntry(const RawEntry& source) {
    RawEntry result = MakeEmptyRawEntry();
    result.type = source.type;
    result.customData = source.customData;
    if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        result.platformData.string = source.platformData.string;
        result.platformData.index = PasteboardCustomDataPlatformData::kIndexString;
    } else if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        result.platformData.buffer = source.platformData.buffer;
        result.platformData.index = PasteboardCustomDataPlatformData::kIndexSharedBuffer;
    }
    return result;
}

void ReleaseRawEntryStrings(const RawEntry& entry) {
    if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexString) {
        NKWebKit::WtfAbi::Release(entry.platformData.string);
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
    const auto capacity = static_cast<std::size_t>(header.capacity);
    if (capacity > std::numeric_limits<std::size_t>::max() / sizeof(RawEntry)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const std::size_t requiredBytes = capacity * sizeof(RawEntry);
    const std::size_t checkBytes = requiredBytes ? requiredBytes : 1u;
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(header.buffer);
    if (checkBytes > std::numeric_limits<std::uintptr_t>::max() - baseAddress) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    std::size_t allocatedSize = 0;
    if (!NKWebKit::LookupAllocationSize(header.buffer, allocatedSize) || allocatedSize < requiredBytes) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    RequireReadableGuestBytes(header.buffer, checkBytes, function);
    RequireWritableGuestBytes(header.buffer, checkBytes, function);
}

std::vector<RawEntry> ReadGuestEntries(const RawVectorHeader& header, const char* function) {
    std::vector<RawEntry> entries;
    ValidateReleasableVectorHeader(header, function);
    if (!header.size) return entries;
    const std::size_t totalBytes = static_cast<std::size_t>(header.size) * sizeof(RawEntry);
    entries.resize(header.size);
    bool ok = false;
    {
        ErrnoGuard guard;
        ok = GuestCopyIn_nid_no_patch(entries.data(), header.buffer, totalBytes);
    }
    if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    return entries;
}

void ValidateMovableVectorEntries(const RawVectorHeader& header, const char* function) {
    const auto entries = ReadGuestEntries(header, function);
    for (const auto& entry : entries) {
        ValidatePlatformIndex(entry.platformData.index, function);
        if (entry.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
            ValidateLiveSharedBuffer(entry.platformData.buffer, function);
        }
    }
}

template <typename T>
void TransferSingleSource(
    void* destination,
    void* sourceAddress,
    const T& transferredValue,
    const T& clearedSourceValue,
    const char* function) {
    if (!TryWriteGuestValue(sourceAddress, clearedSourceValue)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    try {
        if (!TryWriteGuestValue(destination, transferredValue)) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
    } catch (...) {
        BestEffortRestoreGuestValue(sourceAddress, transferredValue);
        throw;
    }
}

void ConstructEntryDefault(PasteboardCustomDataEntry* self, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry empty = MakeEmptyRawEntry();
    WriteGuestValue(self, empty, function);
}

void ConstructEntryCopy(PasteboardCustomDataEntry* self, const PasteboardCustomDataEntry* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    if (self != other && RangesOverlap(self, sizeof(RawEntry), other, sizeof(RawEntry))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    PlannedRefLedger ledger;
    SimulateRetainEntry(source, ledger, function);
    const RawEntry cloned = BuildClonedRawEntry(source);
    CommitRetainsAndPublish(ledger, self, cloned, function);
}

void ConstructEntryMove(PasteboardCustomDataEntry* self, PasteboardCustomDataEntry* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(other, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    ValidatePlatformIndex(source.platformData.index, function);
    if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        ValidateLiveSharedBuffer(source.platformData.buffer, function);
    }
    if (self == other) return;
    if (RangesOverlap(self, sizeof(RawEntry), other, sizeof(RawEntry))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const RawEntry movedFrom = MakeMovedFromRawEntry();
    TransferSingleSource(self, other, source, movedFrom, function);
}

PasteboardCustomDataEntry& AssignEntryCopy(
    PasteboardCustomDataEntry* self,
    const PasteboardCustomDataEntry* other,
    const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomDataEntry), function);
    const RawEntry target = ReadGuestValue<RawEntry>(self, function);
    ValidatePlatformIndex(target.platformData.index, function);
    if (self == other) {
        if (target.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
            ValidateLiveSharedBuffer(target.platformData.buffer, function);
        }
        return *self;
    }
    if (RangesOverlap(self, sizeof(RawEntry), other, sizeof(RawEntry))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }

    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    PlannedRefLedger ledger;
    SimulateRetainEntry(source, ledger, function);
    SimulateReleaseEntry(target, ledger, function);

    const RawEntry cloned = BuildClonedRawEntry(source);
    CommitRetainsAndPublish(ledger, self, cloned, function);
    ReleaseRawEntryStrings(target);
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
    if (self == other) {
        if (target.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
            ValidateLiveSharedBuffer(target.platformData.buffer, function);
        }
        return *self;
    }
    if (RangesOverlap(self, sizeof(RawEntry), other, sizeof(RawEntry))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }

    const RawEntry source = ReadGuestValue<RawEntry>(other, function);
    ValidatePlatformIndex(source.platformData.index, function);
    if (source.platformData.index == PasteboardCustomDataPlatformData::kIndexSharedBuffer) {
        ValidateLiveSharedBuffer(source.platformData.buffer, function);
    }
    PlannedRefLedger ledger;
    SimulateReleaseEntry(target, ledger, function);

    const RawEntry movedFrom = MakeMovedFromRawEntry();
    std::vector<AppliedBufferRetain> appliedBuffers;
    appliedBuffers.reserve(ledger.bufferOrder.size());
    try {
        ApplyPlannedBufferUpdates(ledger, appliedBuffers, function);
        TransferSingleSource(self, other, source, movedFrom, function);
    } catch (...) {
        RestoreAppliedRetains({}, appliedBuffers);
        throw;
    }
    ReleaseRawEntryStrings(target);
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
    if (RangesOverlap(self, sizeof(RawPasteboardCustomData), origin, sizeof(StringImpl*)) ||
        RangesOverlap(self, sizeof(RawPasteboardCustomData), data, sizeof(RawVectorHeader)) ||
        RangesOverlap(origin, sizeof(StringImpl*), data, sizeof(RawVectorHeader))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    StringImpl* originImpl = ReadGuestValue<StringImpl*>(origin, function);
    const RawVectorHeader dataHeader = ReadGuestValue<RawVectorHeader>(data, function);
    ValidateMovableVectorEntries(dataHeader, function);
    const RawPasteboardCustomData built{originImpl, dataHeader};
    StringImpl* const nullOrigin = nullptr;
    const RawVectorHeader emptyVector{};
    if (!TryWriteGuestValue(origin, nullOrigin)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    try {
        if (!TryWriteGuestValue(data, emptyVector)) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
        try {
            if (!TryWriteGuestValue(self, built)) {
                GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
            }
        } catch (...) {
            BestEffortRestoreGuestValue(data, dataHeader);
            throw;
        }
    } catch (...) {
        BestEffortRestoreGuestValue(origin, originImpl);
        throw;
    }
}

void ConstructCustomDataMove(PasteboardCustomData* self, PasteboardCustomData* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(other, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    ValidateMovableVectorEntries(source.data, function);
    if (self == other) return;
    if (RangesOverlap(self, sizeof(RawPasteboardCustomData), other, sizeof(RawPasteboardCustomData))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const RawPasteboardCustomData empty{};
    TransferSingleSource(self, other, source, empty, function);
}

void ConstructCustomDataCopy(PasteboardCustomData* self, const PasteboardCustomData* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    if (self != other &&
        RangesOverlap(self, sizeof(RawPasteboardCustomData), other, sizeof(RawPasteboardCustomData))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const auto sourceEntries = ReadGuestEntries(source.data, function);

    PlannedRefLedger ledger;
    SimulateRetainString(source.origin, ledger, function);
    for (const auto& entry : sourceEntries) {
        SimulateRetainEntry(entry, ledger, function);
    }

    FastMallocGuard vectorBuf;
    RawPasteboardCustomData built{};
    built.origin = source.origin;
    if (!sourceEntries.empty()) {
        std::vector<RawEntry> clonedEntries;
        clonedEntries.reserve(sourceEntries.size());
        for (const auto& entry : sourceEntries) {
            clonedEntries.push_back(BuildClonedRawEntry(entry));
        }
        vectorBuf.ptr = _ZN3WTF10fastMallocEm(clonedEntries.size() * sizeof(RawEntry));
        std::memcpy(vectorBuf.ptr, clonedEntries.data(), clonedEntries.size() * sizeof(RawEntry));
        built.data.buffer = vectorBuf.ptr;
        built.data.capacity = static_cast<unsigned>(clonedEntries.size());
        built.data.size = static_cast<unsigned>(clonedEntries.size());
    }
    CommitRetainsAndPublish(ledger, self, built, function);
    vectorBuf.ptr = nullptr;
}

void DestroyCustomData(PasteboardCustomData* self, const char* function) {
    RequireReadableGuestBytes(self, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(self, sizeof(PasteboardCustomData), function);
    const RawPasteboardCustomData raw = ReadGuestValue<RawPasteboardCustomData>(self, function);
    const auto entries = ReadGuestEntries(raw.data, function);

    PlannedRefLedger ledger;
    for (const auto& entry : entries) {
        SimulateReleaseEntry(entry, ledger, function);
    }
    SimulateReleaseString(raw.origin, ledger, function);
    if (raw.data.buffer && !ledger.freedAllocations.insert(raw.data.buffer).second) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }

    const RawPasteboardCustomData empty{};
    CommitRetainsAndPublish(ledger, self, empty, function);
    for (const auto& entry : entries) {
        ReleaseRawEntryStrings(entry);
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
    ValidateReleasableVectorHeader(target.data, function);
    if (self == other) return *self;
    if (RangesOverlap(self, sizeof(RawPasteboardCustomData), other, sizeof(RawPasteboardCustomData))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }

    const RawPasteboardCustomData source = ReadGuestValue<RawPasteboardCustomData>(other, function);
    const auto sourceEntries = ReadGuestEntries(source.data, function);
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
    if (target.data.buffer && !ledger.freedAllocations.insert(target.data.buffer).second) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }

    FastMallocGuard vectorBuf;
    RawPasteboardCustomData built{};
    built.origin = source.origin;
    if (!sourceEntries.empty()) {
        std::vector<RawEntry> clonedEntries;
        clonedEntries.reserve(sourceEntries.size());
        for (const auto& entry : sourceEntries) {
            clonedEntries.push_back(BuildClonedRawEntry(entry));
        }
        vectorBuf.ptr = _ZN3WTF10fastMallocEm(clonedEntries.size() * sizeof(RawEntry));
        std::memcpy(vectorBuf.ptr, clonedEntries.data(), clonedEntries.size() * sizeof(RawEntry));
        built.data.buffer = vectorBuf.ptr;
        built.data.capacity = static_cast<unsigned>(clonedEntries.size());
        built.data.size = static_cast<unsigned>(clonedEntries.size());
    }
    CommitRetainsAndPublish(ledger, self, built, function);
    vectorBuf.ptr = nullptr;

    for (const auto& entry : oldEntries) {
        ReleaseRawEntryStrings(entry);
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
        bool ok = false;
        {
            ErrnoGuard guard;
            ok = GuestCopyIn_nid_no_patch(out, dec.bufferPosition, size);
        }
        if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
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

struct StringImplContentHash {
    std::size_t operator()(const StringImpl* impl) const noexcept {
        if (!impl) return 0u;
        const StringView view = NKWebKit::WtfAbi::ViewOf(impl);
        std::size_t hash = 14695981039346656037ull;
        for (unsigned i = 0; i < view.length; ++i) {
            hash ^= static_cast<std::size_t>(NKWebKit::WtfAbi::CodeUnitAt(view, i));
            hash *= 1099511628211ull;
        }
        return hash | 1u;
    }
};

struct StringImplContentEqual {
    bool operator()(const StringImpl* a, const StringImpl* b) const noexcept {
        if (a == b) return true;
        if (!a || !b) return false;
        const StringView viewA = NKWebKit::WtfAbi::ViewOf(a);
        const StringView viewB = NKWebKit::WtfAbi::ViewOf(b);
        if (viewA.length != viewB.length) return false;
        for (unsigned i = 0; i < viewA.length; ++i) {
            if (NKWebKit::WtfAbi::CodeUnitAt(viewA, i) != NKWebKit::WtfAbi::CodeUnitAt(viewB, i)) {
                return false;
            }
        }
        return true;
    }
};

PasteboardCustomData* PublishDecodedResult(
    PasteboardCustomData* guestResult,
    Decoder* guestDecoder,
    const Decoder& originalDec,
    const Decoder& updatedDec,
    PasteboardCustomData& built,
    const char* function) {
    RawPasteboardCustomData rawResult{};
    rawResult.origin = built.origin.impl;
    rawResult.data.buffer = built.data.buffer;
    rawResult.data.capacity = built.data.capacity;
    rawResult.data.size = built.data.size;

    if (!TryWriteGuestValue(guestDecoder, updatedDec)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    try {
        if (!TryWriteGuestValue(guestResult, rawResult)) {
            GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
        }
    } catch (...) {
        BestEffortRestoreGuestValue(guestDecoder, originalDec);
        throw;
    }
    built.origin.impl = nullptr;
    built.data.buffer = nullptr;
    built.data.capacity = 0u;
    built.data.size = 0u;
    return guestResult;
}

PasteboardCustomData* DecodeFromPersistence(
    PasteboardCustomData* guestResult,
    Decoder* guestDecoder,
    const char* function) {
    RequireWritableGuestBytes(guestResult, sizeof(PasteboardCustomData), function);
    RequireWritableGuestBytes(guestDecoder, sizeof(Decoder), function);
    if (RangesOverlap(guestResult, sizeof(PasteboardCustomData), guestDecoder, sizeof(Decoder))) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    const Decoder originalDec = ReadGuestValue<Decoder>(guestDecoder, function);
    if (originalDec.sha1.cursor >= sizeof(originalDec.sha1.buffer)) {
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    }
    Decoder dec = originalDec;

    auto publishEmpty = [&]() -> PasteboardCustomData* {
        PasteboardCustomData empty;
        return PublishDecodedResult(guestResult, guestDecoder, originalDec, dec, empty, function);
    };

    const auto version = DecodeNumber<std::uint32_t>(dec, 11u, function);
    if (!version || *version > kMaxSupportedSerializationVersion) {
        return publishEmpty();
    }

    std::size_t decodedBytes = 0;
    auto origin = DecodeString(dec, decodedBytes, function);
    if (!origin) {
        return publishEmpty();
    }

    const auto mapSize = DecodeNumber<std::uint64_t>(dec, 13u, function);
    if (!mapSize || *mapSize > kMaxDecodedCollectionSize || *mapSize > DecoderRemaining(dec) / 8u) {
        return publishEmpty();
    }

    std::vector<std::pair<String, String>> customMapStorage;
    std::unordered_map<const StringImpl*, std::size_t, StringImplContentHash, StringImplContentEqual> customMapIndex;
    for (std::uint64_t i = 0; i < *mapSize; ++i) {
        auto key = DecodeString(dec, decodedBytes, function);
        if (!key || !key->impl) {
            return publishEmpty();
        }
        auto value = DecodeString(dec, decodedBytes, function);
        if (!value) {
            return publishEmpty();
        }
        const StringImpl* keyImpl = key->impl;
        if (customMapIndex.find(keyImpl) != customMapIndex.end()) {
            return publishEmpty();
        }
        const std::size_t entryIndex = customMapStorage.size();
        customMapStorage.emplace_back(std::move(*key), std::move(*value));
        customMapIndex.emplace(keyImpl, entryIndex);
    }

    const auto orderedSize = DecodeNumber<std::uint64_t>(dec, 13u, function);
    if (!orderedSize || *orderedSize > kMaxDecodedCollectionSize || *orderedSize > DecoderRemaining(dec) / 4u) {
        return publishEmpty();
    }

    std::vector<String> orderedTypes;
    std::unordered_map<const StringImpl*, std::size_t, StringImplContentHash, StringImplContentEqual> lastOccurrence;
    for (std::uint64_t i = 0; i < *orderedSize; ++i) {
        auto type = DecodeString(dec, decodedBytes, function);
        if (!type) {
            return publishEmpty();
        }
        const StringImpl* typeImpl = type->impl;
        const std::size_t index = orderedTypes.size();
        orderedTypes.push_back(std::move(*type));
        lastOccurrence[typeImpl] = index;
    }

    PasteboardCustomData result;
    result.origin = std::move(*origin);
    const std::size_t uniqueCount = lastOccurrence.size();
    if (uniqueCount > 0u) {
        if (uniqueCount > std::numeric_limits<unsigned>::max() ||
            uniqueCount > std::numeric_limits<std::size_t>::max() / sizeof(PasteboardCustomDataEntry)) {
            return publishEmpty();
        }
        auto* buffer = static_cast<PasteboardCustomDataEntry*>(
            _ZN3WTF10fastMallocEm(uniqueCount * sizeof(PasteboardCustomDataEntry)));
        result.data.buffer = buffer;
        result.data.capacity = static_cast<unsigned>(uniqueCount);
        result.data.size = 0u;
        for (std::size_t i = 0; i < orderedTypes.size(); ++i) {
            const auto lastIt = lastOccurrence.find(orderedTypes[i].impl);
            if (lastIt == lastOccurrence.end() || lastIt->second != i) continue;
            PasteboardCustomDataEntry entry;
            entry.type = std::move(orderedTypes[i]);
            const auto mapIt = customMapIndex.find(entry.type.impl);
            if (mapIt != customMapIndex.end()) {
                entry.customData = customMapStorage[mapIt->second].second;
            }
            new (&result.data.buffer[result.data.size++]) PasteboardCustomDataEntry(std::move(entry));
        }
    }

    return PublishDecodedResult(guestResult, guestDecoder, originalDec, dec, result, function);
}

}  // namespace

extern "C" {

PasteboardCustomData* APS5_VABI _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(
    PasteboardCustomData* result,
    Decoder* decoder) {
    return DecodeFromPersistence(result, decoder, __func__);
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
