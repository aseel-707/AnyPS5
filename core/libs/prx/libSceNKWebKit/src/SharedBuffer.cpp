/*
 * Copyright (C) 2006-2019 Apple Inc. All rights reserved.
 * Copyright (C) Research In Motion Limited 2009-2010. All rights reserved.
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
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/*
 * Derived from Source/WebCore/platform/SharedBuffer.h@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
 * Derived from Source/WebCore/platform/SharedBuffer.cpp@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
 * Derived from Source/WebCore/platform/posix/SharedBufferPOSIX.cpp@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
 */

#include "prx/libSceNKWebKit/include/SharedBufferExports.hpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestErrno.hpp"
#include "prx/libc/include/GuestFilesystemPrimitives.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "prx/libSceNKWebKit/include/KeyedDecoderExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace NKWebKit {
bool LookupAllocationSize(const void* ptr, std::size_t& outSize);
}

namespace {

using NKWebKit::WebCoreAbi::KeyedDecoderPtr;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;
using WebCore::SharedBuffer;
using WebCore::SharedBufferByteVector;
using WebCore::SharedBufferCharVector;
using WebCore::SharedBufferDataSegment;
using WebCore::SharedBufferDataSegmentVectorEntry;
using WebCore::SharedBufferDataView;

constexpr std::uint8_t kSegmentVectorIndex = 0;
constexpr std::uint8_t kSegmentMappedFileIndex = 1;
constexpr int kGuestEintr = 4;
constexpr std::size_t kFileReadChunkSize = 65536;
constexpr std::size_t kMaxInitialFileReserve = 16u * 1024u * 1024u;
constexpr std::size_t kMaxWtfStringLength = std::numeric_limits<std::int32_t>::max();

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() noexcept { errno = saved; }
};

template<typename T>
T ReadGuestValue(const T* pointer, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T))) GuestFault_nid_no_patch(function);
    return value;
}

template<typename T>
void WriteGuestValue(T* pointer, const T& value, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T))) GuestFault_nid_no_patch(function);
}

void CopyInGuestBytes(void* destination, const void* source, std::size_t size, const char* function) {
    if (!size) return;
    if (!source) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(destination, source, size)) GuestFault_nid_no_patch(function);
}

void CopyOutGuestBytes(void* destination, const void* source, std::size_t size, const char* function) {
    if (!size) return;
    if (!destination) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(destination, source, size)) GuestFault_nid_no_patch(function);
}

void RequireReadableGuestBytes(const void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    GuestArena::GuestArenaPrepareHostRead_nid_no_patch(pointer, size);
    if (!GuestReadable_nid_no_patch(pointer, size)) GuestFault_nid_no_patch(function);
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    if (!pointer) GuestFault_nid_no_patch(function);
    const ErrnoGuard guard;
    bool ok = false;
    {
        const GuestArena::HostWrite writeGuard(pointer, size);
        ok = writeGuard.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok) GuestFault_nid_no_patch(function);
}

String CopyGuestStringToHost(const String* source, const char* function) {
    StringImpl* const impl = ReadGuestValue(reinterpret_cast<StringImpl* const*>(source), function);
    if (!impl) return String{};
    const StringImpl header = ReadGuestValue(impl, function);
    if (!header.length) return String(NKWebKit::WtfAbi::EmptyStringImpl());
    if (!header.data) GuestFault_nid_no_patch(function);
    const bool is8Bit = (header.hashAndFlags & 4u) != 0;
    const std::size_t byteLength = static_cast<std::size_t>(header.length) * (is8Bit ? 1u : sizeof(char16_t));
    RequireReadableGuestBytes(header.data, byteLength, function);
    if (is8Bit) {
        std::vector<unsigned char> narrow(header.length);
        CopyInGuestBytes(narrow.data(), header.data, byteLength, function);
        return _ZN3WTF10StringImpl6createEPKhj(narrow.data(), header.length);
    }
    std::vector<char16_t> wide(header.length);
    CopyInGuestBytes(wide.data(), header.data, byteLength, function);
    return _ZN3WTF10StringImpl6createEPKDsj(wide.data(), header.length);
}

const char* SegmentData(const SharedBufferDataSegment& segment, const char* function) {
    if (segment.m_index == kSegmentVectorIndex) {
        if (segment.m_storage.vector.size > segment.m_storage.vector.capacity) GuestFault_nid_no_patch(function);
        if (segment.m_storage.vector.size > 0 && !segment.m_storage.vector.buffer) GuestFault_nid_no_patch(function);
        return segment.m_storage.vector.buffer;
    }
    if (segment.m_index == kSegmentMappedFileIndex) {
        if (segment.m_storage.mappedFile.size > 0 && !segment.m_storage.mappedFile.data) GuestFault_nid_no_patch(function);
        return static_cast<const char*>(segment.m_storage.mappedFile.data);
    }
    GuestFault_nid_no_patch(function);
}

std::size_t SegmentSize(const SharedBufferDataSegment& segment, const char* function) {
    if (segment.m_index == kSegmentVectorIndex) {
        if (segment.m_storage.vector.size > segment.m_storage.vector.capacity) GuestFault_nid_no_patch(function);
        if (segment.m_storage.vector.size > 0 && !segment.m_storage.vector.buffer) GuestFault_nid_no_patch(function);
        return segment.m_storage.vector.size;
    }
    if (segment.m_index == kSegmentMappedFileIndex) {
        if (segment.m_storage.mappedFile.size > 0 && !segment.m_storage.mappedFile.data) GuestFault_nid_no_patch(function);
        return segment.m_storage.mappedFile.size;
    }
    GuestFault_nid_no_patch(function);
}

void RefSegment(SharedBufferDataSegment* segment, const char* function) {
    if (!segment) GuestFault_nid_no_patch(function);
    RequireWritableGuestBytes(segment, sizeof(SharedBufferDataSegment), function);
    std::atomic_ref<std::uint32_t>(segment->m_refCount).fetch_add(1u, std::memory_order_relaxed);
}

void DerefSegment(SharedBufferDataSegment* segment, const char* function);

struct OwnedSegmentTable {
    const SharedBuffer* owner;
    std::uint32_t capacity;
    std::uint32_t size;
};

constexpr std::size_t kBufferMutexStripes = 64u;

std::mutex& BufferMutexFor(const SharedBuffer* self) {
    static auto* stripes = new std::array<std::mutex, kBufferMutexStripes>();
    const auto addr = reinterpret_cast<std::uintptr_t>(self);
    const std::size_t index = ((addr >> 4u) ^ (addr >> 12u)) % kBufferMutexStripes;
    return (*stripes)[index];
}

std::mutex& OwnedSegmentTableMutex() {
    static auto* mutex = new std::mutex();
    return *mutex;
}

std::unordered_map<std::uintptr_t, OwnedSegmentTable>& OwnedSegmentTables() {
    static auto* tables = new std::unordered_map<std::uintptr_t, OwnedSegmentTable>();
    return *tables;
}

std::unordered_set<std::uintptr_t>& OwnedSegmentPayloads() {
    static auto* payloads = new std::unordered_set<std::uintptr_t>();
    return *payloads;
}

void RegisterOwnedSegmentPayload(const void* payload) {
    if (!payload) return;
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    OwnedSegmentPayloads().insert(reinterpret_cast<std::uintptr_t>(payload));
}

void UnregisterOwnedSegmentPayload(const void* payload) {
    if (!payload) return;
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    OwnedSegmentPayloads().erase(reinterpret_cast<std::uintptr_t>(payload));
}

bool IsOwnedSharedBufferInternalAllocation(const void* ptr) {
    if (!ptr) return false;
    const auto key = reinterpret_cast<std::uintptr_t>(ptr);
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    return OwnedSegmentPayloads().find(key) != OwnedSegmentPayloads().end() ||
        OwnedSegmentTables().find(key) != OwnedSegmentTables().end();
}

void DerefSegment(SharedBufferDataSegment* segment, const char* function) {
    if (!segment) return;
    RequireWritableGuestBytes(segment, sizeof(SharedBufferDataSegment), function);
    const std::uint32_t previous = std::atomic_ref<std::uint32_t>(segment->m_refCount).fetch_sub(1u, std::memory_order_acq_rel);
    if (previous != 1u) return;
    const SharedBufferDataSegment copy = ReadGuestValue(segment, function);
    if (copy.m_index == kSegmentVectorIndex) {
        if (copy.m_storage.vector.buffer) {
            UnregisterOwnedSegmentPayload(copy.m_storage.vector.buffer);
            _ZN3WTF8fastFreeEPv(copy.m_storage.vector.buffer);
        }
    } else if (copy.m_index == kSegmentMappedFileIndex) {
        WTF::MappedFileData mapped = copy.m_storage.mappedFile;
        _ZN3WTF14FileSystemImpl14MappedFileDataD1Ev(&mapped);
    }
    _ZN3WTF8fastFreeEPv(segment);
}

template<typename T>
struct FastMallocGuard {
    T* ptr = nullptr;
    explicit FastMallocGuard(T* pointer = nullptr) noexcept : ptr(pointer) {}
    FastMallocGuard(const FastMallocGuard&) = delete;
    FastMallocGuard& operator=(const FastMallocGuard&) = delete;
    ~FastMallocGuard() noexcept {
        if (ptr) _ZN3WTF8fastFreeEPv(ptr);
    }
    T* get() const noexcept { return ptr; }
    T* release() noexcept {
        T* out = ptr;
        ptr = nullptr;
        return out;
    }
};

struct SegmentRefGuard {
    SharedBufferDataSegment* segment = nullptr;
    const char* function = nullptr;
    SegmentRefGuard(SharedBufferDataSegment* seg, const char* fn) noexcept : segment(seg), function(fn) {}
    SegmentRefGuard(const SegmentRefGuard&) = delete;
    SegmentRefGuard& operator=(const SegmentRefGuard&) = delete;
    ~SegmentRefGuard() noexcept {
        if (segment) {
            try {
                DerefSegment(segment, function);
            } catch (...) {
            }
        }
    }
    SharedBufferDataSegment* get() const noexcept { return segment; }
    SharedBufferDataSegment* release() noexcept {
        SharedBufferDataSegment* out = segment;
        segment = nullptr;
        return out;
    }
};

struct MappedFileGuard {
    WTF::MappedFileData mapped{};
    bool active = false;
    explicit MappedFileGuard(WTF::MappedFileData data) noexcept : mapped(data), active(data.data != nullptr) {}
    MappedFileGuard(const MappedFileGuard&) = delete;
    MappedFileGuard& operator=(const MappedFileGuard&) = delete;
    ~MappedFileGuard() noexcept {
        if (active && mapped.data) {
            try {
                _ZN3WTF14FileSystemImpl14MappedFileDataD1Ev(&mapped);
            } catch (...) {
            }
        }
    }
    WTF::MappedFileData release() noexcept {
        active = false;
        return mapped;
    }
};

SharedBufferDataSegment* CreateVectorSegment(SharedBufferCharVector vector) {
    auto* segment = static_cast<SharedBufferDataSegment*>(_ZN3WTF10fastMallocEm(sizeof(SharedBufferDataSegment)));
    std::memset(segment, 0, sizeof(SharedBufferDataSegment));
    segment->m_refCount = 1u;
    segment->m_storage.vector = vector;
    segment->m_index = kSegmentVectorIndex;
    RegisterOwnedSegmentPayload(vector.buffer);
    return segment;
}

SharedBufferDataSegment* CreateMappedFileSegment(WTF::MappedFileData mappedFile) {
    auto* segment = static_cast<SharedBufferDataSegment*>(_ZN3WTF10fastMallocEm(sizeof(SharedBufferDataSegment)));
    std::memset(segment, 0, sizeof(SharedBufferDataSegment));
    segment->m_refCount = 1u;
    segment->m_storage.mappedFile = mappedFile;
    segment->m_index = kSegmentMappedFileIndex;
    return segment;
}

SharedBufferDataSegmentVectorEntry* InlineBufferPtr(SharedBuffer* self) {
    return reinterpret_cast<SharedBufferDataSegmentVectorEntry*>(
        reinterpret_cast<char*>(self) + offsetof(SharedBuffer, m_segments) + offsetof(WebCore::SharedBufferDataSegmentVector, inlineBuffer));
}

const SharedBufferDataSegmentVectorEntry* InlineBufferPtr(const SharedBuffer* self) {
    return reinterpret_cast<const SharedBufferDataSegmentVectorEntry*>(
        reinterpret_cast<const char*>(self) + offsetof(SharedBuffer, m_segments) + offsetof(WebCore::SharedBufferDataSegmentVector, inlineBuffer));
}

bool IsUsingInlineBuffer(const SharedBuffer* self, const SharedBuffer& local) {
    return local.m_segments.buffer == InlineBufferPtr(self);
}

void RegisterOwnedSegmentTable(const SharedBuffer* owner, SharedBufferDataSegmentVectorEntry* table, std::uint32_t capacity, std::uint32_t size) {
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    OwnedSegmentTables()[reinterpret_cast<std::uintptr_t>(table)] = OwnedSegmentTable{owner, capacity, size};
}

bool UnregisterOwnedSegmentTable(const SharedBuffer* owner, SharedBufferDataSegmentVectorEntry* table) {
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    auto& tables = OwnedSegmentTables();
    const auto it = tables.find(reinterpret_cast<std::uintptr_t>(table));
    if (it == tables.end() || it->second.owner != owner) return false;
    tables.erase(it);
    return true;
}

bool LookupOwnedSegmentTable(const SharedBuffer* owner, const SharedBufferDataSegmentVectorEntry* table, OwnedSegmentTable& outInfo) {
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    const auto& tables = OwnedSegmentTables();
    const auto it = tables.find(reinterpret_cast<std::uintptr_t>(table));
    if (it == tables.end() || it->second.owner != owner) return false;
    outInfo = it->second;
    return true;
}

void UpdateOwnedSegmentTableSize(const SharedBuffer* owner, const SharedBufferDataSegmentVectorEntry* table, std::uint32_t newSize) {
    std::lock_guard<std::mutex> lock(OwnedSegmentTableMutex());
    auto& tables = OwnedSegmentTables();
    const auto it = tables.find(reinterpret_cast<std::uintptr_t>(table));
    if (it != tables.end() && it->second.owner == owner) {
        it->second.size = newSize;
    }
}

struct OwnedTableGuard {
    const SharedBuffer* owner = nullptr;
    SharedBufferDataSegmentVectorEntry* table = nullptr;
    OwnedTableGuard(const SharedBuffer* buf, SharedBufferDataSegmentVectorEntry* ptr) noexcept : owner(buf), table(ptr) {}
    OwnedTableGuard(const OwnedTableGuard&) = delete;
    OwnedTableGuard& operator=(const OwnedTableGuard&) = delete;
    ~OwnedTableGuard() noexcept {
        if (table) {
            try {
                UnregisterOwnedSegmentTable(owner, table);
            } catch (...) {
            }
        }
    }
    void release() noexcept { table = nullptr; }
};

void ValidateBufferState(const SharedBuffer* self, const SharedBuffer& local, const char* function) {
    if (local.m_segments.size > local.m_segments.capacity) GuestFault_nid_no_patch(function);
    if (IsUsingInlineBuffer(self, local)) {
        if (local.m_segments.capacity != 1u) GuestFault_nid_no_patch(function);
    } else if (local.m_segments.buffer) {
        OwnedSegmentTable owned{};
        if (!LookupOwnedSegmentTable(self, local.m_segments.buffer, owned) ||
            local.m_segments.capacity != owned.capacity ||
            local.m_segments.size != owned.size) {
            GuestFault_nid_no_patch(function);
        }
    } else if (local.m_segments.capacity != 0u || local.m_segments.size != 0u) {
        GuestFault_nid_no_patch(function);
    }
    if (local.m_segments.size > 0) {
        const std::size_t bytes = static_cast<std::size_t>(local.m_segments.size) * sizeof(SharedBufferDataSegmentVectorEntry);
        RequireReadableGuestBytes(local.m_segments.buffer, bytes, function);
    }
}

std::vector<SharedBufferDataSegmentVectorEntry> ReadSegmentEntries(const SharedBuffer* self, const SharedBuffer& local, const char* function) {
    ValidateBufferState(self, local, function);
    std::vector<SharedBufferDataSegmentVectorEntry> entries(local.m_segments.size);
    if (!entries.empty()) {
        CopyInGuestBytes(entries.data(), local.m_segments.buffer, entries.size() * sizeof(SharedBufferDataSegmentVectorEntry), function);
    }
    return entries;
}

void InitEmptySharedBuffer(SharedBuffer* self, const char* function) {
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    SharedBuffer local{};
    std::memset(&local, 0, sizeof(SharedBuffer));
    local.m_refCount = 1u;
    local.m_size = 0;
    local.m_segments.buffer = InlineBufferPtr(self);
    local.m_segments.capacity = 1u;
    local.m_segments.size = 0;
    WriteGuestValue(self, local, function);
}

void AppendSegmentEntry(SharedBuffer* self, SegmentRefGuard& segmentGuard, std::size_t segmentSize, const char* function) {
    std::unique_lock<std::mutex> lock(BufferMutexFor(self));
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    SharedBuffer local = ReadGuestValue(self, function);
    ValidateBufferState(self, local, function);
    if (local.m_size > std::numeric_limits<std::size_t>::max() - segmentSize) GuestFault_nid_no_patch(function);
    if (local.m_segments.size == std::numeric_limits<std::uint32_t>::max()) GuestFault_nid_no_patch(function);

    const SharedBufferDataSegmentVectorEntry entry{local.m_size, segmentGuard.get()};
    if (local.m_segments.size == local.m_segments.capacity) {
        const std::uint32_t currentCap = local.m_segments.capacity;
        const std::uint32_t nextCap = currentCap == 0 ? 1u
            : (currentCap > std::numeric_limits<std::uint32_t>::max() / 2u ? std::numeric_limits<std::uint32_t>::max() : currentCap * 2u);
        const std::size_t allocBytes = static_cast<std::size_t>(nextCap) * sizeof(SharedBufferDataSegmentVectorEntry);
        FastMallocGuard<SharedBufferDataSegmentVectorEntry> newBuffer(
            static_cast<SharedBufferDataSegmentVectorEntry*>(_ZN3WTF10fastMallocEm(allocBytes)));
        if (local.m_segments.size > 0) {
            CopyInGuestBytes(newBuffer.get(), local.m_segments.buffer,
                static_cast<std::size_t>(local.m_segments.size) * sizeof(SharedBufferDataSegmentVectorEntry), function);
        }
        newBuffer.get()[local.m_segments.size] = entry;
        SharedBufferDataSegmentVectorEntry* const oldBuffer = local.m_segments.buffer;
        const bool oldInline = IsUsingInlineBuffer(self, local);
        local.m_segments.buffer = newBuffer.get();
        local.m_segments.capacity = nextCap;
        local.m_segments.size += 1u;
        local.m_size += segmentSize;
        RegisterOwnedSegmentTable(self, newBuffer.get(), nextCap, local.m_segments.size);
        OwnedTableGuard tableGuard(self, newBuffer.get());
        WriteGuestValue(self, local, function);
        tableGuard.release();
        newBuffer.release();
        segmentGuard.release();
        const bool freeOldBuffer = oldBuffer && !oldInline && UnregisterOwnedSegmentTable(self, oldBuffer);
        lock.unlock();
        if (freeOldBuffer) _ZN3WTF8fastFreeEPv(oldBuffer);
        return;
    }

    if (IsUsingInlineBuffer(self, local)) {
        local.m_segments.inlineBuffer[local.m_segments.size] = entry;
        local.m_segments.size += 1u;
        local.m_size += segmentSize;
        WriteGuestValue(self, local, function);
        segmentGuard.release();
        return;
    }

    OwnedSegmentTable owned{};
    if (!LookupOwnedSegmentTable(self, local.m_segments.buffer, owned) ||
        local.m_segments.capacity != owned.capacity ||
        local.m_segments.size != owned.size ||
        local.m_segments.size >= owned.capacity) {
        GuestFault_nid_no_patch(function);
    }
    RequireWritableGuestBytes(local.m_segments.buffer + local.m_segments.size,
        sizeof(SharedBufferDataSegmentVectorEntry), function);
    WriteGuestValue(local.m_segments.buffer + local.m_segments.size, entry, function);
    local.m_segments.size += 1u;
    local.m_size += segmentSize;
    WriteGuestValue(self, local, function);
    UpdateOwnedSegmentTableSize(self, local.m_segments.buffer, local.m_segments.size);
    segmentGuard.release();
}

void AppendRawBytes(SharedBuffer* self, const void* data, std::size_t length, const char* function) {
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    if (!length) return;
    if (length > std::numeric_limits<std::uint32_t>::max()) GuestFault_nid_no_patch(function);
    RequireReadableGuestBytes(data, length, function);
    FastMallocGuard<char> copy(static_cast<char*>(_ZN3WTF10fastMallocEm(length)));
    CopyInGuestBytes(copy.get(), data, length, function);
    const SharedBufferCharVector vec{copy.get(), static_cast<std::uint32_t>(length), static_cast<std::uint32_t>(length)};
    SegmentRefGuard segment(CreateVectorSegment(vec), function);
    copy.release();
    AppendSegmentEntry(self, segment, length, function);
}

void AppendMovedCharVector(SharedBuffer* self, SharedBufferCharVector* vectorPtr, const char* function) {
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    RequireWritableGuestBytes(vectorPtr, sizeof(SharedBufferCharVector), function);
    const SharedBufferCharVector vec = ReadGuestValue(vectorPtr, function);
    if (vec.size > vec.capacity) GuestFault_nid_no_patch(function);
    if (!vec.buffer) {
        if (vec.size != 0u || vec.capacity != 0u) GuestFault_nid_no_patch(function);
        const SharedBufferCharVector cleared{nullptr, 0u, 0u};
        WriteGuestValue(vectorPtr, cleared, function);
        return;
    }
    std::size_t allocatedSize = 0u;
    if (vec.capacity == 0u ||
        !NKWebKit::LookupAllocationSize(vec.buffer, allocatedSize) ||
        allocatedSize < vec.capacity ||
        IsOwnedSharedBufferInternalAllocation(vec.buffer)) {
        GuestFault_nid_no_patch(function);
    }
    if (vec.size > 0u) {
        RequireReadableGuestBytes(vec.buffer, vec.size, function);
    }
    const SharedBufferCharVector cleared{nullptr, 0u, 0u};
    WriteGuestValue(vectorPtr, cleared, function);
    FastMallocGuard<char> ownedBuffer(vec.buffer);
    if (vec.size == 0u) return;
    SegmentRefGuard segment(CreateVectorSegment(vec), function);
    ownedBuffer.release();
    AppendSegmentEntry(self, segment, vec.size, function);
}

void ReleaseDetachedEntries(const std::vector<SharedBufferDataSegmentVectorEntry>& entries,
    SharedBufferDataSegmentVectorEntry* oldBuffer, bool freeOldBuffer, const char* function) {
    std::exception_ptr firstError;
    for (const auto& entry : entries) {
        try {
            DerefSegment(entry.segment, function);
        } catch (...) {
            if (!firstError) firstError = std::current_exception();
        }
    }
    if (freeOldBuffer) _ZN3WTF8fastFreeEPv(oldBuffer);
    if (firstError) std::rethrow_exception(firstError);
}

void ClearSharedBuffer(SharedBuffer* self, const char* function) {
    std::unique_lock<std::mutex> lock(BufferMutexFor(self));
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    SharedBuffer local = ReadGuestValue(self, function);
    const auto entries = ReadSegmentEntries(self, local, function);
    for (const auto& entry : entries) {
        if (entry.segment) {
            RequireWritableGuestBytes(entry.segment, sizeof(SharedBufferDataSegment), function);
        }
    }
    SharedBufferDataSegmentVectorEntry* const oldBuffer = local.m_segments.buffer;
    const bool oldInline = IsUsingInlineBuffer(self, local);
    local.m_size = 0;
    local.m_segments.buffer = InlineBufferPtr(self);
    local.m_segments.capacity = 1u;
    local.m_segments.size = 0;
    std::memset(&local.m_segments.inlineBuffer[0], 0, sizeof(SharedBufferDataSegmentVectorEntry));
    WriteGuestValue(self, local, function);
    const bool freeOldBuffer = oldBuffer && !oldInline && UnregisterOwnedSegmentTable(self, oldBuffer);
    lock.unlock();
    ReleaseDetachedEntries(entries, oldBuffer, freeOldBuffer, function);
}

void DestroyAndFreeSharedBuffer(SharedBuffer* buffer, const char* function) {
    if (!buffer) return;
    ClearSharedBuffer(buffer, function);
    _ZN3WTF8fastFreeEPv(buffer);
}

SharedBuffer** PublishSharedBufferResult(SharedBuffer** result, SharedBuffer* buffer, const char* function) {
    if (!result) {
        DestroyAndFreeSharedBuffer(buffer, function);
        GuestFault_nid_no_patch(function);
    }
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(result, &buffer, sizeof(buffer))) {
        DestroyAndFreeSharedBuffer(buffer, function);
        GuestFault_nid_no_patch(function);
    }
    return result;
}

void AppendSharedBuffer(SharedBuffer* self, const SharedBuffer* other, const char* function) {
    RequireWritableGuestBytes(self, sizeof(SharedBuffer), function);
    const SharedBuffer otherLocal = ReadGuestValue(other, function);
    const auto entries = ReadSegmentEntries(other, otherLocal, function);
    for (const auto& entry : entries) {
        if (!entry.segment) GuestFault_nid_no_patch(function);
        const SharedBufferDataSegment segLocal = ReadGuestValue(entry.segment, function);
        const std::size_t segSize = SegmentSize(segLocal, function);
        RefSegment(entry.segment, function);
        SegmentRefGuard segment(entry.segment, function);
        AppendSegmentEntry(self, segment, segSize, function);
    }
}

struct FlattenedSegmentInfo {
    const char* data = nullptr;
    std::size_t size = 0u;
    SharedBufferDataSegment* segment = nullptr;
};

FlattenedSegmentInfo FlattenAndAcquireSingleSegment(const SharedBuffer* self, const char* function, bool acquireRef) {
    std::unique_lock<std::mutex> lock(BufferMutexFor(self));
    const SharedBuffer local = ReadGuestValue(self, function);
    const auto entries = ReadSegmentEntries(self, local, function);
    if (entries.empty()) {
        if (local.m_size != 0u) GuestFault_nid_no_patch(function);
        return FlattenedSegmentInfo{};
    }
    if (entries.size() == 1u) {
        if (!entries[0].segment) GuestFault_nid_no_patch(function);
        const SharedBufferDataSegment segLocal = ReadGuestValue(entries[0].segment, function);
        const std::size_t segSize = SegmentSize(segLocal, function);
        const char* segData = SegmentData(segLocal, function);
        if (segSize != local.m_size) GuestFault_nid_no_patch(function);
        if (segSize > 0u) RequireReadableGuestBytes(segData, segSize, function);
        if (acquireRef) RefSegment(entries[0].segment, function);
        return FlattenedSegmentInfo{segData, segSize, entries[0].segment};
    }
    if (local.m_size > std::numeric_limits<std::uint32_t>::max()) GuestFault_nid_no_patch(function);

    auto* mutableSelf = const_cast<SharedBuffer*>(self);
    RequireWritableGuestBytes(mutableSelf, sizeof(SharedBuffer), function);

    FastMallocGuard<char> combinedBuffer(
        local.m_size > 0u ? static_cast<char*>(_ZN3WTF10fastMallocEm(local.m_size)) : nullptr);
    std::size_t offset = 0u;
    for (const auto& entry : entries) {
        if (!entry.segment) GuestFault_nid_no_patch(function);
        RequireWritableGuestBytes(entry.segment, sizeof(SharedBufferDataSegment), function);
        const SharedBufferDataSegment segLocal = ReadGuestValue(entry.segment, function);
        const std::size_t segSize = SegmentSize(segLocal, function);
        const char* segData = SegmentData(segLocal, function);
        if (segSize > local.m_size - offset) GuestFault_nid_no_patch(function);
        if (segSize > 0u) {
            if (!segData) GuestFault_nid_no_patch(function);
            CopyInGuestBytes(combinedBuffer.get() + offset, segData, segSize, function);
            offset += segSize;
        }
    }
    if (offset != local.m_size) GuestFault_nid_no_patch(function);

    const char* const combinedData = combinedBuffer.get();
    const SharedBufferCharVector vec{combinedBuffer.get(), static_cast<std::uint32_t>(local.m_size), static_cast<std::uint32_t>(local.m_size)};
    SegmentRefGuard combinedSegment(CreateVectorSegment(vec), function);
    combinedBuffer.release();

    SegmentRefGuard callerSegmentGuard(nullptr, function);
    if (acquireRef) {
        RefSegment(combinedSegment.get(), function);
        callerSegmentGuard.segment = combinedSegment.get();
    }

    SharedBufferDataSegmentVectorEntry* const oldBuffer = local.m_segments.buffer;
    const bool oldInline = IsUsingInlineBuffer(self, local);
    WebCore::SharedBufferDataSegmentVector updatedSegments{};
    updatedSegments.buffer = InlineBufferPtr(mutableSelf);
    updatedSegments.capacity = 1u;
    updatedSegments.size = 1u;
    updatedSegments.inlineBuffer[0] = SharedBufferDataSegmentVectorEntry{0u, combinedSegment.get()};
    CopyOutGuestBytes(
        reinterpret_cast<char*>(mutableSelf) + offsetof(SharedBuffer, m_segments),
        &updatedSegments,
        sizeof(WebCore::SharedBufferDataSegmentVector),
        function);
    SharedBufferDataSegment* const publishedSegment = combinedSegment.release();
    const bool freeOldBuffer = oldBuffer && !oldInline && UnregisterOwnedSegmentTable(self, oldBuffer);
    lock.unlock();

    ReleaseDetachedEntries(entries, oldBuffer, freeOldBuffer, function);
    callerSegmentGuard.release();
    return FlattenedSegmentInfo{combinedData, local.m_size, publishedSegment};
}

void CombineIntoOneSegmentImpl(const SharedBuffer* self, const char* function) {
    static_cast<void>(FlattenAndAcquireSingleSegment(self, function, false));
}

struct FileHandleGuard {
    int handle = -1;
    ~FileHandleGuard() {
        if (handle >= 0) close_nid_postfix(handle);
    }
};

SharedBuffer** CreateFromReadingFileHostPath(SharedBuffer** result, const String& hostPath, const char* function) {
    if (!hostPath.impl || hostPath.impl->length == 0) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, function);
        return result;
    }
    const auto representation = _ZNK3WTF6String4utf8ENS_14ConversionModeE(&hostPath, 0);
    if (!representation.buffer) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, function);
        return result;
    }
    FileHandleGuard file{open_nid_postfix(
        reinterpret_cast<const char*>(representation.buffer + 1),
        SCE_KERNEL_O_RDONLY | SCE_KERNEL_O_NONBLOCK,
        0666)};
    if (file.handle < 0) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, function);
        return result;
    }
    FileStat status{};
    if (_fstat_nid_postfix(file.handle, &status) != 0 ||
        GuestFilesystem::TypeOfMode(status.st_mode) != GuestFilesystem::TypeRegular ||
        status.st_size < 0 ||
        static_cast<std::uint64_t>(status.st_size) > std::numeric_limits<std::uint32_t>::max()) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, function);
        return result;
    }

    const auto expectedSize = static_cast<std::size_t>(status.st_size);
    std::vector<char> contents;
    if (expectedSize > 0) {
        contents.reserve(std::min<std::size_t>(expectedSize, kMaxInitialFileReserve));
    }
    std::vector<char> chunk(kFileReadChunkSize);
    for (;;) {
        const auto bytesRead = read_nid_postfix(file.handle, chunk.data(), static_cast<std::uint64_t>(chunk.size()));
        if (bytesRead < 0) {
            if (*__error_nid_postfix() == kGuestEintr) continue;
            SharedBuffer* empty = nullptr;
            WriteGuestValue(result, empty, function);
            return result;
        }
        if (bytesRead == 0) break;
        const auto count = static_cast<std::size_t>(bytesRead);
        if (contents.size() > std::numeric_limits<std::uint32_t>::max() - count) {
            SharedBuffer* empty = nullptr;
            WriteGuestValue(result, empty, function);
            return result;
        }
        contents.insert(contents.end(), chunk.data(), chunk.data() + count);
    }
    if (contents.size() < expectedSize) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, function);
        return result;
    }

    auto* buffer = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    InitEmptySharedBuffer(buffer, function);
    if (!contents.empty()) {
        try {
            FastMallocGuard<char> raw(static_cast<char*>(_ZN3WTF10fastMallocEm(contents.size())));
            std::memcpy(raw.get(), contents.data(), contents.size());
            const SharedBufferCharVector vec{raw.get(), static_cast<std::uint32_t>(contents.size()), static_cast<std::uint32_t>(contents.size())};
            SegmentRefGuard segment(CreateVectorSegment(vec), function);
            raw.release();
            AppendSegmentEntry(buffer, segment, contents.size(), function);
        } catch (...) {
            DestroyAndFreeSharedBuffer(buffer, function);
            throw;
        }
    }
    return PublishSharedBufferResult(result, buffer, function);
}

}  // namespace

extern "C" {

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEv(SharedBuffer** result) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    auto* buffer = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    InitEmptySharedBuffer(buffer, __func__);
    return PublishSharedBufferResult(result, buffer, __func__);
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEPKcm(SharedBuffer** result, const char* data, std::size_t size) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    auto* buffer = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    InitEmptySharedBuffer(buffer, __func__);
    try {
        AppendRawBytes(buffer, data, size, __func__);
    } catch (...) {
        DestroyAndFreeSharedBuffer(buffer, __func__);
        throw;
    }
    return PublishSharedBufferResult(result, buffer, __func__);
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEPKhm(SharedBuffer** result, const unsigned char* data, std::size_t size) {
    return _ZN7WebCore12SharedBuffer6createEPKcm(result, reinterpret_cast<const char*>(data), size);
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(SharedBuffer** result, SharedBufferCharVector* data) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    auto* buffer = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    InitEmptySharedBuffer(buffer, __func__);
    try {
        AppendMovedCharVector(buffer, data, __func__);
    } catch (...) {
        DestroyAndFreeSharedBuffer(buffer, __func__);
        throw;
    }
    return PublishSharedBufferResult(result, buffer, __func__);
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIhLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(SharedBuffer** result, SharedBufferByteVector* data) {
    return _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
        result, reinterpret_cast<SharedBufferCharVector*>(data));
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(SharedBuffer** result, const String* filePath) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    const String hostPath = CopyGuestStringToHost(filePath, __func__);
    return CreateFromReadingFileHostPath(result, hostPath, __func__);
}

SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(SharedBuffer** result, const String* filePath) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    const String hostPath = CopyGuestStringToHost(filePath, __func__);
    if (!hostPath.impl || hostPath.impl->length == 0) {
        SharedBuffer* empty = nullptr;
        WriteGuestValue(result, empty, __func__);
        return result;
    }
    WTF::MappedFileData mapped{};
    bool success = false;
    _ZN3WTF14FileSystemImpl14MappedFileDataC1ERKNS_6StringENS0_14MappedFileModeERb(&mapped, hostPath, 0, success);
    if (!success) {
        return CreateFromReadingFileHostPath(result, hostPath, __func__);
    }
    auto* buffer = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    try {
        _ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE(buffer, &mapped);
    } catch (...) {
        if (mapped.data) _ZN3WTF14FileSystemImpl14MappedFileDataD1Ev(&mapped);
        DestroyAndFreeSharedBuffer(buffer, __func__);
        throw;
    }
    return PublishSharedBufferResult(result, buffer, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC1Ev(SharedBuffer* self) {
    InitEmptySharedBuffer(self, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC2Ev(SharedBuffer* self) {
    InitEmptySharedBuffer(self, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC1EPKcm(SharedBuffer* self, const char* data, std::size_t size) {
    InitEmptySharedBuffer(self, __func__);
    AppendRawBytes(self, data, size, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC2EPKcm(SharedBuffer* self, const char* data, std::size_t size) {
    InitEmptySharedBuffer(self, __func__);
    AppendRawBytes(self, data, size, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC1EPKhm(SharedBuffer* self, const unsigned char* data, std::size_t size) {
    _ZN7WebCore12SharedBufferC1EPKcm(self, reinterpret_cast<const char*>(data), size);
}

void APS5_VABI _ZN7WebCore12SharedBufferC2EPKhm(SharedBuffer* self, const unsigned char* data, std::size_t size) {
    _ZN7WebCore12SharedBufferC2EPKcm(self, reinterpret_cast<const char*>(data), size);
}

void APS5_VABI _ZN7WebCore12SharedBufferC1EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(SharedBuffer* self, SharedBufferCharVector* data) {
    InitEmptySharedBuffer(self, __func__);
    AppendMovedCharVector(self, data, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC2EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(SharedBuffer* self, SharedBufferCharVector* data) {
    InitEmptySharedBuffer(self, __func__);
    AppendMovedCharVector(self, data, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE(SharedBuffer* self, WTF::MappedFileData* mappedFileData) {
    InitEmptySharedBuffer(self, __func__);
    RequireWritableGuestBytes(mappedFileData, sizeof(WTF::MappedFileData), __func__);
    const WTF::MappedFileData mapped = ReadGuestValue(mappedFileData, __func__);
    const WTF::MappedFileData cleared{nullptr, 0u};
    WriteGuestValue(mappedFileData, cleared, __func__);
    MappedFileGuard mappedGuard(mapped);
    if (mapped.size == 0) return;
    if (!mapped.data) GuestFault_nid_no_patch(__func__);
    SegmentRefGuard segment(CreateMappedFileSegment(mapped), __func__);
    mappedGuard.release();
    AppendSegmentEntry(self, segment, mapped.size, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferC2EON3WTF14FileSystemImpl14MappedFileDataE(SharedBuffer* self, WTF::MappedFileData* mappedFileData) {
    _ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE(self, mappedFileData);
}

void APS5_VABI _ZN7WebCore12SharedBufferD1Ev(SharedBuffer* self) {
    ClearSharedBuffer(self, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBufferD2Ev(SharedBuffer* self) {
    ClearSharedBuffer(self, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBuffer5clearEv(SharedBuffer* self) {
    ClearSharedBuffer(self, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBuffer6appendERKS0_(SharedBuffer* self, const SharedBuffer* data) {
    AppendSharedBuffer(self, data, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBuffer6appendEPKcm(SharedBuffer* self, const char* data, std::size_t length) {
    AppendRawBytes(self, data, length, __func__);
}

void APS5_VABI _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(SharedBuffer* self, SharedBufferCharVector* data) {
    AppendMovedCharVector(self, data, __func__);
}

const char* APS5_VABI _ZNK7WebCore12SharedBuffer4dataEv(const SharedBuffer* self) {
    const FlattenedSegmentInfo flattened = FlattenAndAcquireSingleSegment(self, __func__, false);
    if (flattened.size == 0u) return nullptr;
    if (!flattened.data) GuestFault_nid_no_patch(__func__);
    return flattened.data;
}

const std::uint8_t* APS5_VABI _ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(const SharedBuffer* self) {
    return reinterpret_cast<const std::uint8_t*>(_ZNK7WebCore12SharedBuffer4dataEv(self));
}

std::size_t APS5_VABI _ZNK7WebCore12SharedBuffer4sizeEv(const SharedBuffer* self) {
    const SharedBuffer local = ReadGuestValue(self, __func__);
    return local.m_size;
}

bool APS5_VABI _ZNK7WebCore12SharedBuffer7isEmptyEv(const SharedBuffer* self) {
    return _ZNK7WebCore12SharedBuffer4sizeEv(self) == 0;
}

void APS5_VABI _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(const SharedBuffer* self) {
    CombineIntoOneSegmentImpl(self, __func__);
}

SharedBuffer** APS5_VABI _ZNK7WebCore12SharedBuffer4copyEv(SharedBuffer** result, const SharedBuffer* self) {
    RequireWritableGuestBytes(result, sizeof(SharedBuffer*), __func__);
    auto* copy = static_cast<SharedBuffer*>(_ZN3WTF10fastMallocEm(sizeof(SharedBuffer)));
    InitEmptySharedBuffer(copy, __func__);
    try {
        AppendSharedBuffer(copy, self, __func__);
    } catch (...) {
        DestroyAndFreeSharedBuffer(copy, __func__);
        throw;
    }
    return PublishSharedBufferResult(result, copy, __func__);
}

SharedBufferDataView* APS5_VABI _ZNK7WebCore12SharedBuffer11getSomeDataEm(SharedBufferDataView* result, const SharedBuffer* self, std::size_t position) {
    RequireWritableGuestBytes(result, sizeof(SharedBufferDataView), __func__);
    const SharedBuffer local = ReadGuestValue(self, __func__);
    if (position >= local.m_size) GuestFault_nid_no_patch(__func__);
    ValidateBufferState(self, local, __func__);
    if (local.m_segments.size == 0) GuestFault_nid_no_patch(__func__);

    std::size_t low = 0;
    std::size_t high = local.m_segments.size;
    while (low < high) {
        const std::size_t mid = low + (high - low) / 2u;
        const SharedBufferDataSegmentVectorEntry probe = ReadGuestValue(local.m_segments.buffer + mid, __func__);
        if (position < probe.beginPosition) {
            high = mid;
        } else {
            low = mid + 1u;
        }
    }
    if (low == 0) GuestFault_nid_no_patch(__func__);
    const SharedBufferDataSegmentVectorEntry found = ReadGuestValue(local.m_segments.buffer + (low - 1u), __func__);
    if (!found.segment || position < found.beginPosition) GuestFault_nid_no_patch(__func__);
    const SharedBufferDataSegment segLocal = ReadGuestValue(found.segment, __func__);
    const std::size_t segSize = SegmentSize(segLocal, __func__);
    const std::size_t offsetWithinSegment = position - found.beginPosition;
    if (offsetWithinSegment >= segSize) GuestFault_nid_no_patch(__func__);

    RefSegment(found.segment, __func__);
    SegmentRefGuard segmentGuard(found.segment, __func__);
    const SharedBufferDataView view{offsetWithinSegment, found.segment};
    WriteGuestValue(result, view, __func__);
    segmentGuard.release();
    return result;
}

const SharedBufferDataSegmentVectorEntry* APS5_VABI _ZNK7WebCore12SharedBuffer5beginEv(const SharedBuffer* self) {
    const SharedBuffer local = ReadGuestValue(self, __func__);
    ValidateBufferState(self, local, __func__);
    return local.m_segments.buffer;
}

const SharedBufferDataSegmentVectorEntry* APS5_VABI _ZNK7WebCore12SharedBuffer3endEv(const SharedBuffer* self) {
    const SharedBuffer local = ReadGuestValue(self, __func__);
    ValidateBufferState(self, local, __func__);
    return local.m_segments.buffer + local.m_segments.size;
}

bool APS5_VABI _ZNK7WebCore12SharedBuffereqERKS0_(const SharedBuffer* self, const SharedBuffer* other) {
    const SharedBuffer left = ReadGuestValue(self, __func__);
    const SharedBuffer right = ReadGuestValue(other, __func__);
    if (self == other) return true;
    if (left.m_size != right.m_size) return false;
    if (left.m_size == 0) return true;

    const auto leftEntries = ReadSegmentEntries(self, left, __func__);
    const auto rightEntries = ReadSegmentEntries(other, right, __func__);

    std::size_t leftIndex = 0;
    std::size_t rightIndex = 0;
    std::size_t leftOffset = 0;
    std::size_t rightOffset = 0;
    std::size_t remaining = left.m_size;

    std::vector<char> leftBuf;
    std::vector<char> rightBuf;

    while (remaining > 0) {
        if (leftIndex >= leftEntries.size() || rightIndex >= rightEntries.size()) return false;
        const SharedBufferDataSegment leftSeg = ReadGuestValue(leftEntries[leftIndex].segment, __func__);
        const SharedBufferDataSegment rightSeg = ReadGuestValue(rightEntries[rightIndex].segment, __func__);
        const std::size_t leftSegSize = SegmentSize(leftSeg, __func__);
        const std::size_t rightSegSize = SegmentSize(rightSeg, __func__);
        if (leftOffset >= leftSegSize) {
            ++leftIndex;
            leftOffset = 0;
            continue;
        }
        if (rightOffset >= rightSegSize) {
            ++rightIndex;
            rightOffset = 0;
            continue;
        }
        const std::size_t step = std::min({remaining, leftSegSize - leftOffset, rightSegSize - rightOffset});
        const char* leftData = SegmentData(leftSeg, __func__);
        const char* rightData = SegmentData(rightSeg, __func__);
        leftBuf.resize(step);
        rightBuf.resize(step);
        CopyInGuestBytes(leftBuf.data(), leftData + leftOffset, step, __func__);
        CopyInGuestBytes(rightBuf.data(), rightData + rightOffset, step, __func__);
        if (std::memcmp(leftBuf.data(), rightBuf.data(), step) != 0) return false;
        leftOffset += step;
        rightOffset += step;
        remaining -= step;
    }
    return true;
}

bool APS5_VABI _ZNK7WebCore12SharedBufferneERKS0_(const SharedBuffer* self, const SharedBuffer* other) {
    return !_ZNK7WebCore12SharedBuffereqERKS0_(self, other);
}

String APS5_VABI _ZNK7WebCore12SharedBuffer11toHexStringEv(const SharedBuffer* self) {
    static constexpr unsigned char kHexDigits[] = "0123456789ABCDEF";
    const SharedBuffer local = ReadGuestValue(self, __func__);
    if (local.m_size == 0) return String(NKWebKit::WtfAbi::EmptyStringImpl());
    if (local.m_size > kMaxWtfStringLength / 2u) GuestFault_nid_no_patch(__func__);
    const auto entries = ReadSegmentEntries(self, local, __func__);
    const unsigned hexLength = static_cast<unsigned>(local.m_size * 2u);
    unsigned char* output = nullptr;
    String result = _ZN3WTF10StringImpl19createUninitializedEjRPh(hexLength, output);
    std::size_t written = 0;
    std::vector<unsigned char> chunk;
    for (const auto& entry : entries) {
        if (!entry.segment) GuestFault_nid_no_patch(__func__);
        const SharedBufferDataSegment segLocal = ReadGuestValue(entry.segment, __func__);
        const std::size_t segSize = SegmentSize(segLocal, __func__);
        if (segSize == 0) continue;
        if (segSize > local.m_size - written) GuestFault_nid_no_patch(__func__);
        const char* segData = SegmentData(segLocal, __func__);
        chunk.resize(segSize);
        CopyInGuestBytes(chunk.data(), segData, segSize, __func__);
        for (std::size_t i = 0; i < segSize; ++i) {
            const unsigned char byte = chunk[i];
            output[(written + i) * 2u] = kHexDigits[byte >> 4u];
            output[(written + i) * 2u + 1u] = kHexDigits[byte & 0x0Fu];
        }
        written += segSize;
    }
    if (written != local.m_size) GuestFault_nid_no_patch(__func__);
    return result;
}

KeyedDecoderPtr APS5_VABI _ZNK7WebCore12SharedBuffer7decoderEv(const SharedBuffer* self) {
    const FlattenedSegmentInfo flattened = FlattenAndAcquireSingleSegment(self, __func__, true);
    SegmentRefGuard segmentGuard(flattened.segment, __func__);
    if (flattened.size == 0u) return _ZN7WebCore12KeyedDecoder7decoderEPKhm(nullptr, 0);
    if (!flattened.data) GuestFault_nid_no_patch(__func__);
    RequireReadableGuestBytes(flattened.data, flattened.size, __func__);
    std::vector<std::uint8_t> bytes(flattened.size);
    CopyInGuestBytes(bytes.data(), flattened.data, flattened.size, __func__);
    return _ZN7WebCore12KeyedDecoder7decoderEPKhm(bytes.data(), bytes.size());
}

void APS5_VABI _ZNK7WebCore12SharedBuffer23hintMemoryNotNeededSoonEv(const SharedBuffer* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

const char* APS5_VABI _ZNK7WebCore12SharedBuffer11DataSegment4dataEv(const SharedBufferDataSegment* self) {
    const SharedBufferDataSegment local = ReadGuestValue(self, __func__);
    return SegmentData(local, __func__);
}

std::size_t APS5_VABI _ZNK7WebCore12SharedBuffer11DataSegment4sizeEv(const SharedBufferDataSegment* self) {
    const SharedBufferDataSegment local = ReadGuestValue(self, __func__);
    return SegmentSize(local, __func__);
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewC1EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(SharedBufferDataView* self, SharedBufferDataSegment** segmentRef, std::size_t positionWithinSegment) {
    RequireWritableGuestBytes(self, sizeof(SharedBufferDataView), __func__);
    RequireWritableGuestBytes(segmentRef, sizeof(SharedBufferDataSegment*), __func__);
    SharedBufferDataSegment* const segment = ReadGuestValue(segmentRef, __func__);
    if (!segment) GuestFault_nid_no_patch(__func__);
    const SharedBufferDataSegment segLocal = ReadGuestValue(segment, __func__);
    const std::size_t segSize = SegmentSize(segLocal, __func__);
    if (positionWithinSegment > segSize) GuestFault_nid_no_patch(__func__);
    SharedBufferDataSegment* const cleared = nullptr;
    WriteGuestValue(segmentRef, cleared, __func__);
    const SharedBufferDataView view{positionWithinSegment, segment};
    WriteGuestValue(self, view, __func__);
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewC2EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(SharedBufferDataView* self, SharedBufferDataSegment** segmentRef, std::size_t positionWithinSegment) {
    _ZN7WebCore20SharedBufferDataViewC1EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(self, segmentRef, positionWithinSegment);
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewC1ERKS0_(SharedBufferDataView* self, const SharedBufferDataView* other) {
    RequireWritableGuestBytes(self, sizeof(SharedBufferDataView), __func__);
    const SharedBufferDataView otherLocal = ReadGuestValue(other, __func__);
    if (!otherLocal.m_segment) GuestFault_nid_no_patch(__func__);
    RefSegment(otherLocal.m_segment, __func__);
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(self, &otherLocal, sizeof(otherLocal))) {
        DerefSegment(otherLocal.m_segment, __func__);
        GuestFault_nid_no_patch(__func__);
    }
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewC2ERKS0_(SharedBufferDataView* self, const SharedBufferDataView* other) {
    _ZN7WebCore20SharedBufferDataViewC1ERKS0_(self, other);
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewD1Ev(SharedBufferDataView* self) {
    RequireWritableGuestBytes(self, sizeof(SharedBufferDataView), __func__);
    const SharedBufferDataView local = ReadGuestValue(self, __func__);
    if (local.m_segment) {
        RequireWritableGuestBytes(local.m_segment, sizeof(SharedBufferDataSegment), __func__);
    }
    const SharedBufferDataView cleared{0, nullptr};
    WriteGuestValue(self, cleared, __func__);
    DerefSegment(local.m_segment, __func__);
}

void APS5_VABI _ZN7WebCore20SharedBufferDataViewD2Ev(SharedBufferDataView* self) {
    _ZN7WebCore20SharedBufferDataViewD1Ev(self);
}

SharedBufferDataView* APS5_VABI _ZN7WebCore20SharedBufferDataViewaSERKS0_(SharedBufferDataView* self, const SharedBufferDataView* other) {
    const SharedBufferDataView selfLocal = ReadGuestValue(self, __func__);
    const SharedBufferDataView otherLocal = ReadGuestValue(other, __func__);
    if (self == other) return self;
    RequireWritableGuestBytes(self, sizeof(SharedBufferDataView), __func__);
    if (selfLocal.m_segment) {
        RequireWritableGuestBytes(selfLocal.m_segment, sizeof(SharedBufferDataSegment), __func__);
    }
    if (!otherLocal.m_segment) GuestFault_nid_no_patch(__func__);
    RefSegment(otherLocal.m_segment, __func__);
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(self, &otherLocal, sizeof(otherLocal))) {
        DerefSegment(otherLocal.m_segment, __func__);
        GuestFault_nid_no_patch(__func__);
    }
    DerefSegment(selfLocal.m_segment, __func__);
    return self;
}

const char* APS5_VABI _ZNK7WebCore20SharedBufferDataView4dataEv(const SharedBufferDataView* self) {
    const SharedBufferDataView local = ReadGuestValue(self, __func__);
    if (!local.m_segment) GuestFault_nid_no_patch(__func__);
    const SharedBufferDataSegment segLocal = ReadGuestValue(local.m_segment, __func__);
    const std::size_t segSize = SegmentSize(segLocal, __func__);
    if (local.m_positionWithinSegment > segSize) GuestFault_nid_no_patch(__func__);
    const char* base = SegmentData(segLocal, __func__);
    if (!base && local.m_positionWithinSegment == 0) return nullptr;
    if (!base) GuestFault_nid_no_patch(__func__);
    return base + local.m_positionWithinSegment;
}

std::size_t APS5_VABI _ZNK7WebCore20SharedBufferDataView4sizeEv(const SharedBufferDataView* self) {
    const SharedBufferDataView local = ReadGuestValue(self, __func__);
    if (!local.m_segment) GuestFault_nid_no_patch(__func__);
    const SharedBufferDataSegment segLocal = ReadGuestValue(local.m_segment, __func__);
    const std::size_t segSize = SegmentSize(segLocal, __func__);
    if (local.m_positionWithinSegment > segSize) GuestFault_nid_no_patch(__func__);
    return segSize - local.m_positionWithinSegment;
}

}
