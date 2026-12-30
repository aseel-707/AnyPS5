/*
 * Copyright (C) 2000 Lars Knoll (knoll@kde.org)
 *           (C) 2000 Antti Koivisto (koivisto@kde.org)
 *           (C) 2000 Dirk Mueller (mueller@kde.org)
 * Copyright (C) 2003, 2005-2008, 2017 Apple Inc. All rights reserved.
 * Copyright (C) 2006 Graham Dennis (graham.dennis@gmail.com)
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public License
 * along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 *
 * https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/WebCore/platform/graphics/transforms/MatrixTransformOperation.h
 */
/*
 * Copyright (C) 1999 Antti Koivisto (koivisto@kde.org)
 * Copyright (C) 2004, 2005, 2006, 2007, 2008 Apple Inc. All rights reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public License
 * along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 *
 * https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/WebCore/platform/graphics/transforms/MatrixTransformOperation.cpp
 */
/*
 * Copyright (C) 2009 Apple Inc. All rights reserved.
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
 *
 * https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/WebCore/platform/graphics/transforms/Matrix3DTransformOperation.h
 * https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/WebCore/platform/graphics/transforms/Matrix3DTransformOperation.cpp
 */
/*
 * Copyright (C) 2005, 2006, 2013 Apple Inc.  All rights reserved.
 * Copyright (C) 2009 Torch Mobile, Inc.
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
 *
 * https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/WebCore/platform/graphics/transforms/TransformationMatrix.cpp
 */

#include "prx/libSceNKWebKit/include/MatrixTransformOperationExports.hpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/WebCoreDumpExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace NKWebKit {
bool LookupAllocationSize(const void* ptr, std::size_t& outSize);
}

namespace {

using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::TextStream;
using WebCore::Matrix3DTransformOperation;
using WebCore::MatrixTransformOperation;
using WebCore::TransformationMatrix;
using WebCore::TransformOperation;

static_assert(std::is_trivially_copyable_v<TransformOperation>);
static_assert(std::is_trivially_copyable_v<MatrixTransformOperation>);
static_assert(std::is_trivially_copyable_v<Matrix3DTransformOperation>);
static_assert(std::is_trivially_copyable_v<TransformationMatrix>);

constexpr double kPi = 3.14159265358979323846;
constexpr double kSmallNumber = 1.0e-8;

struct ErrnoGuard {
    int saved{errno};
    ~ErrnoGuard() { errno = saved; }
};

template<typename T>
T ReadGuestValue(const T* pointer, const char* function) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (!pointer)
        GuestFault_nid_no_patch(function);
    T value{};
    ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T)))
        GuestFault_nid_no_patch(function);
    return value;
}

void RequireReadableGuestBytes(const void* pointer, std::size_t size, const char* function) {
    if (!size)
        return;
    if (!pointer)
        GuestFault_nid_no_patch(function);
    ErrnoGuard guard;
    if (!GuestReadable_nid_no_patch(pointer, size))
        GuestFault_nid_no_patch(function);
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!pointer)
        GuestFault_nid_no_patch(function);
    if (!size)
        return;
    bool ok = false;
    {
        ErrnoGuard guard;
        const GuestArena::HostWrite hostWrite(pointer, size);
        ok = hostWrite.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok)
        GuestFault_nid_no_patch(function);
}

template<typename T>
void WriteGuestValue(T* pointer, const T& value, const char* function) {
    static_assert(std::is_trivially_copyable_v<T>);
    RequireWritableGuestBytes(pointer, sizeof(T), function);
    ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T)))
        GuestFault_nid_no_patch(function);
}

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
};

enum class LiveOperationKind : std::uint8_t {
    Matrix,
    Matrix3D,
};

struct LiveOperationEntry {
    LiveOperationKind kind;
    bool heapAllocated;
};

std::mutex& LiveOperationsMutex() {
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<std::uintptr_t, LiveOperationEntry>& LiveOperations() {
    static std::unordered_map<std::uintptr_t, LiveOperationEntry> operations;
    return operations;
}

void RegisterLiveOperation(const void* self, LiveOperationKind kind, bool heapAllocated) {
    std::lock_guard<std::mutex> lock(LiveOperationsMutex());
    LiveOperations()[reinterpret_cast<std::uintptr_t>(self)] = {kind, heapAllocated};
}

bool UnregisterLiveOperation(const void* self, LiveOperationKind kind, bool heapAllocated) {
    std::lock_guard<std::mutex> lock(LiveOperationsMutex());
    auto& operations = LiveOperations();
    const auto it = operations.find(reinterpret_cast<std::uintptr_t>(self));
    if (it != operations.end() && it->second.kind == kind && it->second.heapAllocated == heapAllocated) {
        operations.erase(it);
        return true;
    }
    return false;
}

template<typename TOut, typename TObj>
TOut** PublishOwnedGuestResult(TOut** result, TObj* object, LiveOperationKind kind, const char* function) {
    FastMallocGuard alloc{object};
    try {
        TOut* out = reinterpret_cast<TOut*>(object);
        WriteGuestValue(result, out, function);
    } catch (...) {
        UnregisterLiveOperation(object, kind, true);
        throw;
    }
    alloc.ptr = nullptr;
    return result;
}

bool APS5_VABI MatrixIsRepresentableIn2D(const MatrixTransformOperation* self);

template<typename T>
struct OperationVtable {
    void (APS5_VABI* completeDestructor)(T*);
    void (APS5_VABI* deletingDestructor)(T*);
    TransformOperation** (APS5_VABI* clone)(TransformOperation**, const T*);
    bool (APS5_VABI* equals)(const T*, const TransformOperation&);
    bool (APS5_VABI* isIdentity)(const T*);
    bool (APS5_VABI* apply)(const T*, TransformationMatrix&, const WebCore::FloatSize&);
    TransformOperation** (APS5_VABI* blend)(TransformOperation**, T*, const TransformOperation*, double, bool);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const T*);
    bool (APS5_VABI* isRepresentableIn2D)(const T*);
    void (APS5_VABI* dump)(const T*, TextStream&);
};

template<typename T>
struct OperationVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    OperationVtable<T> dispatch;
};

const OperationVtableStorage<MatrixTransformOperation> MatrixVtableInstance = {
    0,
    nullptr,
    {
        &_ZN7WebCore24MatrixTransformOperationD1Ev,
        &_ZN7WebCore24MatrixTransformOperationD0Ev,
        &_ZNK7WebCore24MatrixTransformOperation5cloneEv,
        &_ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore24MatrixTransformOperation10isIdentityEv,
        &_ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb,
        &_ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv,
        &MatrixIsRepresentableIn2D,
        &_ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

const OperationVtableStorage<Matrix3DTransformOperation> Matrix3DVtableInstance = {
    0,
    nullptr,
    {
        &_ZN7WebCore26Matrix3DTransformOperationD1Ev,
        &_ZN7WebCore26Matrix3DTransformOperationD0Ev,
        &_ZNK7WebCore26Matrix3DTransformOperation5cloneEv,
        &_ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv,
        &_ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb,
        &_ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv,
        &_ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv,
        &_ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

template<typename T>
struct OperationTraits;

template<>
struct OperationTraits<MatrixTransformOperation> {
    static constexpr LiveOperationKind kKind = LiveOperationKind::Matrix;
    static constexpr std::uint32_t kExpectedType = static_cast<std::uint32_t>(TransformOperation::Type::Matrix);
    static const void* ExpectedVptr() { return &MatrixVtableInstance.dispatch; }
};

template<>
struct OperationTraits<Matrix3DTransformOperation> {
    static constexpr LiveOperationKind kKind = LiveOperationKind::Matrix3D;
    static constexpr std::uint32_t kExpectedType = static_cast<std::uint32_t>(TransformOperation::Type::Matrix3D);
    static const void* ExpectedVptr() { return &Matrix3DVtableInstance.dispatch; }
};

enum class OperationValidationMode : std::uint8_t {
    ReadOnly,
    Mutable,
    Free,
};

template<typename T>
struct ValidatedOperation {
    T snapshot;
    bool heapAllocated;
};

template<typename T>
std::uint32_t ExtractOperationType(const T& operation) {
    static_assert(std::is_trivially_copyable_v<T>);
    static_assert(offsetof(TransformOperation, m_type) + sizeof(std::uint32_t) <= sizeof(T));
    std::uint32_t typeValue = 0;
    std::memcpy(&typeValue, reinterpret_cast<const unsigned char*>(&operation) + offsetof(TransformOperation, m_type), sizeof(typeValue));
    return typeValue;
}

std::uint32_t ReadOperationType(const TransformOperation* operation, const char* function) {
    return ExtractOperationType(ReadGuestValue(operation, function));
}

template<typename T>
ValidatedOperation<T> ValidateOperationLocked(
    const T* operation,
    OperationValidationMode mode,
    const char* function,
    std::unique_lock<std::mutex>&) {
    if (!operation)
        GuestFault_nid_no_patch(function);
    const auto local = ReadGuestValue(operation, function);
    if (mode != OperationValidationMode::ReadOnly)
        RequireWritableGuestBytes(const_cast<T*>(operation), sizeof(T), function);
    if (local.m_vptr != OperationTraits<T>::ExpectedVptr()
        || ExtractOperationType(local) != OperationTraits<T>::kExpectedType)
        GuestFault_nid_no_patch(function);
    if (mode == OperationValidationMode::Free) {
        if (local.m_refCount > 1)
            GuestFault_nid_no_patch(function);
    } else if (local.m_refCount == 0 || local.m_refCount == UINT32_MAX) {
        GuestFault_nid_no_patch(function);
    }
    const auto& operations = LiveOperations();
    const auto it = operations.find(reinterpret_cast<std::uintptr_t>(operation));
    if (it == operations.end() || it->second.kind != OperationTraits<T>::kKind)
        GuestFault_nid_no_patch(function);
    if (mode == OperationValidationMode::Free) {
        if (!it->second.heapAllocated)
            GuestFault_nid_no_patch(function);
        std::size_t allocatedSize = 0;
        if (!NKWebKit::LookupAllocationSize(operation, allocatedSize) || allocatedSize < sizeof(T))
            GuestFault_nid_no_patch(function);
    }
    return {local, it->second.heapAllocated};
}

template<typename T>
ValidatedOperation<T> ValidateOperation(
    const T* operation,
    OperationValidationMode mode,
    const char* function) {
    std::unique_lock<std::mutex> lock(LiveOperationsMutex());
    return ValidateOperationLocked(operation, mode, function, lock);
}

template<typename T>
TransformOperation** PublishRetainedGuestResult(
    TransformOperation** result,
    T* self,
    const char* function) {
    if (!result)
        GuestFault_nid_no_patch(function);
    std::unique_lock<std::mutex> lock(LiveOperationsMutex());
    const auto validated = ValidateOperationLocked(self, OperationValidationMode::Mutable, function, lock);
    auto* const selfBase = reinterpret_cast<TransformOperation*>(self);
    auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(self) + offsetof(TransformOperation, m_refCount));
    ErrnoGuard guard;
    const GuestArena::HostWrite resultWrite(result, sizeof(*result));
    const GuestArena::HostWrite refWrite(refCountPtr, sizeof(validated.snapshot.m_refCount));
    if (!resultWrite.Open() || !GuestWritable_nid_no_patch(result, sizeof(*result))
        || !refWrite.Open() || !GuestWritable_nid_no_patch(refCountPtr, sizeof(validated.snapshot.m_refCount)))
        GuestFault_nid_no_patch(function);
    const std::uint32_t next = validated.snapshot.m_refCount + 1;
    if (!GuestCopyOut_nid_no_patch(refCountPtr, &next, sizeof(next)))
        GuestFault_nid_no_patch(function);
    if (!GuestCopyOut_nid_no_patch(result, &selfBase, sizeof(selfBase)))
        GuestFault_nid_no_patch(function);
    return result;
}

template<typename T>
void DestroyInPlaceOperation(T* self, const char* function) {
    std::unique_lock<std::mutex> lock(LiveOperationsMutex());
    const auto validated = ValidateOperationLocked(self, OperationValidationMode::Mutable, function, lock);
    if (validated.heapAllocated || validated.snapshot.m_refCount > 1)
        return;
    void* const nullVptr = nullptr;
    WriteGuestValue(reinterpret_cast<void**>(self), nullVptr, function);
    LiveOperations().erase(reinterpret_cast<std::uintptr_t>(self));
}

template<typename T>
void DestroyDeletingOperation(T* self, const char* function) {
    std::unique_lock<std::mutex> lock(LiveOperationsMutex());
    static_cast<void>(ValidateOperationLocked(self, OperationValidationMode::Free, function, lock));
    void* const nullVptr = nullptr;
    WriteGuestValue(reinterpret_cast<void**>(self), nullVptr, function);
    LiveOperations().erase(reinterpret_cast<std::uintptr_t>(self));
    _ZN3WTF8fastFreeEPv(self);
}

struct RawStringBuilder {
    NKWebKit::WtfAbi::StringImpl* stringImpl;
    NKWebKit::WtfAbi::StringImpl* buffer;
    void* characters;
    bool overflowed;
    bool shouldCrashOnOverflow;
    std::uint8_t pad0[2];
    std::int32_t length;
    bool is8Bit;
    std::uint8_t pad1[7];
};

struct RawCurrentStringBuilder {
    NKWebKit::WtfAbi::StringImpl* stringImpl;
    NKWebKit::WtfAbi::StringImpl* buffer;
    std::uint32_t length;
    bool shouldCrashOnOverflow;
    std::uint8_t pad[3];
};

static_assert(sizeof(RawStringBuilder) == sizeof(NKWebKit::WtfAbi::LegacyStringBuilder));
static_assert(std::is_trivially_copyable_v<RawStringBuilder>);
static_assert(sizeof(RawCurrentStringBuilder) == sizeof(NKWebKit::WtfAbi::StringBuilder));
static_assert(std::is_trivially_copyable_v<RawCurrentStringBuilder>);

struct RawTextStreamTail {
    int indent;
    std::uint8_t formattingFlags;
    bool multiLineMode;
    std::uint8_t pad[2];
    unsigned containerSizeLimit;
};

static_assert(offsetof(RawTextStreamTail, containerSizeLimit) == offsetof(TextStream, containerSizeLimit) - offsetof(TextStream, indent));
static_assert(offsetof(TextStream, indent) + sizeof(RawTextStreamTail) <= sizeof(TextStream));
static_assert(std::is_trivially_copyable_v<RawTextStreamTail>);

template<typename TAppendFn>
void AppendCheckedToGuestStream(TextStream* destination, std::size_t addLen, const char* caller, TAppendFn&& appendFn) {
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite streamWrite(destination, sizeof(TextStream));
    if (!streamWrite.Open() || !GuestWritable_nid_no_patch(destination, sizeof(TextStream)))
        GuestFault_nid_no_patch(caller);
    constexpr std::uint64_t kMaxCapacity = 0x7FFFFFFFu;
    if (!NKWebKit::WtfAbi::IsLegacy(destination->text)) {
        const auto cur = ReadGuestValue(reinterpret_cast<const RawCurrentStringBuilder*>(&destination->text), caller);
        if (addLen == 0 || cur.length > kMaxCapacity)
            return;
        const std::uint64_t currentLen = static_cast<std::uint64_t>(cur.length);
        const std::uint64_t requiredLen = currentLen + addLen;
        std::optional<GuestArena::HostWrite> stringImplWrite;
        std::optional<GuestArena::HostWrite> parentImplWrite;
        std::optional<GuestArena::HostWrite> bufferImplWrite;
        if (requiredLen <= kMaxCapacity) {
            const auto* const activeImpl = cur.buffer ? cur.buffer : cur.stringImpl;
            std::size_t elemSize = 1u;
            if (activeImpl) {
                const auto activeData = ReadGuestValue(activeImpl, caller);
                elemSize = (activeData.hashAndFlags & 4u) != 0 ? 1u : sizeof(char16_t);
            }
            if (cur.stringImpl) {
                const auto strImpl = ReadGuestValue(cur.stringImpl, caller);
                stringImplWrite.emplace(cur.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl));
                if (!stringImplWrite->Open() || !GuestWritable_nid_no_patch(cur.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl)))
                    GuestFault_nid_no_patch(caller);
                if (strImpl.refCount == 2 && (strImpl.hashAndFlags & 3u) == 2u) {
                    auto* const parentSlot = reinterpret_cast<NKWebKit::WtfAbi::StringImpl* const*>(
                        reinterpret_cast<const unsigned char*>(cur.stringImpl) + sizeof(NKWebKit::WtfAbi::StringImpl));
                    auto* const parent = ReadGuestValue(parentSlot, caller);
                    if (parent) {
                        static_cast<void>(ReadGuestValue(parent, caller));
                        parentImplWrite.emplace(parent, sizeof(NKWebKit::WtfAbi::StringImpl));
                        if (!parentImplWrite->Open() || !GuestWritable_nid_no_patch(parent, sizeof(NKWebKit::WtfAbi::StringImpl)))
                            GuestFault_nid_no_patch(caller);
                    }
                }
                if (!cur.buffer && currentLen > 0) {
                    if (strImpl.length < currentLen)
                        GuestFault_nid_no_patch(caller);
                    RequireReadableGuestBytes(strImpl.data, static_cast<std::size_t>(currentLen) * elemSize, caller);
                }
            } else if (!cur.buffer && currentLen > 0) {
                GuestFault_nid_no_patch(caller);
            }
            if (cur.buffer) {
                const auto bufImpl = ReadGuestValue(cur.buffer, caller);
                if (requiredLen <= bufImpl.length) {
                    if (!bufImpl.data)
                        GuestFault_nid_no_patch(caller);
                    auto* const destChars = static_cast<unsigned char*>(const_cast<void*>(bufImpl.data)) + static_cast<std::size_t>(currentLen) * elemSize;
                    const std::size_t writeBytes = addLen * elemSize;
                    const GuestArena::HostWrite charsWrite(destChars, writeBytes);
                    if (!charsWrite.Open() || !GuestWritable_nid_no_patch(destChars, writeBytes))
                        GuestFault_nid_no_patch(caller);
                } else {
                    const std::uint64_t copyLen = std::max<std::uint64_t>(currentLen, bufImpl.length);
                    if (copyLen > 0)
                        RequireReadableGuestBytes(bufImpl.data, static_cast<std::size_t>(copyLen) * elemSize, caller);
                    bufferImplWrite.emplace(cur.buffer, sizeof(NKWebKit::WtfAbi::StringImpl));
                    if (!bufferImplWrite->Open() || !GuestWritable_nid_no_patch(cur.buffer, sizeof(NKWebKit::WtfAbi::StringImpl)))
                        GuestFault_nid_no_patch(caller);
                }
            }
        }
        appendFn();
        return;
    }
    const auto raw = ReadGuestValue(reinterpret_cast<const RawStringBuilder*>(&destination->text), caller);
    if (addLen == 0 || raw.overflowed)
        return;
    if (raw.length < 0)
        GuestFault_nid_no_patch(caller);
    const std::uint64_t currentLen = static_cast<std::uint64_t>(static_cast<unsigned>(raw.length));
    const std::uint64_t requiredLen = currentLen + addLen;
    std::optional<GuestArena::HostWrite> stringImplWrite;
    std::optional<GuestArena::HostWrite> parentImplWrite;
    std::optional<GuestArena::HostWrite> bufferImplWrite;
    std::optional<GuestArena::HostWrite> charsWrite;
    if (requiredLen <= kMaxCapacity) {
        const std::size_t elemSize = raw.is8Bit ? 1u : sizeof(char16_t);
        if (raw.stringImpl) {
            const auto strImpl = ReadGuestValue(raw.stringImpl, caller);
            stringImplWrite.emplace(raw.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl));
            if (!stringImplWrite->Open() || !GuestWritable_nid_no_patch(raw.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl)))
                GuestFault_nid_no_patch(caller);
            if (strImpl.refCount == 2 && (strImpl.hashAndFlags & 3u) == 2u) {
                auto* const parentSlot = reinterpret_cast<NKWebKit::WtfAbi::StringImpl* const*>(
                    reinterpret_cast<const unsigned char*>(raw.stringImpl) + sizeof(NKWebKit::WtfAbi::StringImpl));
                auto* const parent = ReadGuestValue(parentSlot, caller);
                if (parent) {
                    static_cast<void>(ReadGuestValue(parent, caller));
                    parentImplWrite.emplace(parent, sizeof(NKWebKit::WtfAbi::StringImpl));
                    if (!parentImplWrite->Open() || !GuestWritable_nid_no_patch(parent, sizeof(NKWebKit::WtfAbi::StringImpl)))
                        GuestFault_nid_no_patch(caller);
                }
            }
            if (!raw.buffer && currentLen > 0) {
                if (strImpl.length < currentLen)
                    GuestFault_nid_no_patch(caller);
                RequireReadableGuestBytes(strImpl.data, static_cast<std::size_t>(currentLen) * elemSize, caller);
            }
        } else if (!raw.buffer && currentLen > 0) {
            GuestFault_nid_no_patch(caller);
        }
        if (raw.buffer) {
            const auto bufImpl = ReadGuestValue(raw.buffer, caller);
            if (requiredLen <= bufImpl.length) {
                if (!raw.characters)
                    GuestFault_nid_no_patch(caller);
                auto* const destChars = static_cast<unsigned char*>(raw.characters) + static_cast<std::size_t>(currentLen) * elemSize;
                const std::size_t writeBytes = addLen * elemSize;
                charsWrite.emplace(destChars, writeBytes);
                if (!charsWrite->Open() || !GuestWritable_nid_no_patch(destChars, writeBytes))
                    GuestFault_nid_no_patch(caller);
            } else {
                const std::uint64_t copyLen = std::max<std::uint64_t>(currentLen, bufImpl.length);
                if (copyLen > 0)
                    RequireReadableGuestBytes(bufImpl.data, static_cast<std::size_t>(copyLen) * elemSize, caller);
                bufferImplWrite.emplace(raw.buffer, sizeof(NKWebKit::WtfAbi::StringImpl));
                if (!bufferImplWrite->Open() || !GuestWritable_nid_no_patch(raw.buffer, sizeof(NKWebKit::WtfAbi::StringImpl)))
                    GuestFault_nid_no_patch(caller);
            }
        }
    }
    appendFn();
}

void AppendStagedStringToGuestStream(TextStream* destination, const String& formatted, const char* caller) {
    const std::size_t addLen = formatted.impl ? formatted.impl->length : 0u;
    AppendCheckedToGuestStream(destination, addLen, caller, [&] {
        _ZN3WTF10TextStreamlsERKNS_6StringE(destination, formatted);
    });
}

TransformationMatrix Make2DMatrix(double a, double b, double c, double d, double e, double f) {
    TransformationMatrix m;
    m.m_matrix[0][0] = a;
    m.m_matrix[0][1] = b;
    m.m_matrix[0][2] = 0.0;
    m.m_matrix[0][3] = 0.0;
    m.m_matrix[1][0] = c;
    m.m_matrix[1][1] = d;
    m.m_matrix[1][2] = 0.0;
    m.m_matrix[1][3] = 0.0;
    m.m_matrix[2][0] = 0.0;
    m.m_matrix[2][1] = 0.0;
    m.m_matrix[2][2] = 1.0;
    m.m_matrix[2][3] = 0.0;
    m.m_matrix[3][0] = e;
    m.m_matrix[3][1] = f;
    m.m_matrix[3][2] = 0.0;
    m.m_matrix[3][3] = 1.0;
    return m;
}

bool IsMatrixIdentity(const TransformationMatrix& m) {
    return m.m_matrix[0][0] == 1.0 && m.m_matrix[0][1] == 0.0 && m.m_matrix[0][2] == 0.0 && m.m_matrix[0][3] == 0.0
        && m.m_matrix[1][0] == 0.0 && m.m_matrix[1][1] == 1.0 && m.m_matrix[1][2] == 0.0 && m.m_matrix[1][3] == 0.0
        && m.m_matrix[2][0] == 0.0 && m.m_matrix[2][1] == 0.0 && m.m_matrix[2][2] == 1.0 && m.m_matrix[2][3] == 0.0
        && m.m_matrix[3][0] == 0.0 && m.m_matrix[3][1] == 0.0 && m.m_matrix[3][2] == 0.0 && m.m_matrix[3][3] == 1.0;
}

bool IsMatrixAffine(const TransformationMatrix& m) {
    return m.m_matrix[0][2] == 0.0 && m.m_matrix[0][3] == 0.0
        && m.m_matrix[1][2] == 0.0 && m.m_matrix[1][3] == 0.0
        && m.m_matrix[2][0] == 0.0 && m.m_matrix[2][1] == 0.0
        && m.m_matrix[2][2] == 1.0 && m.m_matrix[2][3] == 0.0
        && m.m_matrix[3][2] == 0.0 && m.m_matrix[3][3] == 1.0;
}

bool MatricesEqual(const TransformationMatrix& a, const TransformationMatrix& b) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (a.m_matrix[r][c] != b.m_matrix[r][c])
                return false;
        }
    }
    return true;
}

TransformationMatrix MultiplyMatrices(const TransformationMatrix& left, const TransformationMatrix& right) {
    TransformationMatrix out;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            out.m_matrix[i][j] = right.m_matrix[i][0] * left.m_matrix[0][j]
                               + right.m_matrix[i][1] * left.m_matrix[1][j]
                               + right.m_matrix[i][2] * left.m_matrix[2][j]
                               + right.m_matrix[i][3] * left.m_matrix[3][j];
        }
    }
    return out;
}

double Det2x2(double a, double b, double c, double d) {
    return a * d - b * c;
}

double Det3x3(double a1, double a2, double a3,
              double b1, double b2, double b3,
              double c1, double c2, double c3) {
    return a1 * Det2x2(b2, b3, c2, c3)
         - b1 * Det2x2(a2, a3, c2, c3)
         + c1 * Det2x2(a2, a3, b2, b3);
}

double Det4x4(const TransformationMatrix& m) {
    const double a1 = m.m_matrix[0][0], b1 = m.m_matrix[0][1], c1 = m.m_matrix[0][2], d1 = m.m_matrix[0][3];
    const double a2 = m.m_matrix[1][0], b2 = m.m_matrix[1][1], c2 = m.m_matrix[1][2], d2 = m.m_matrix[1][3];
    const double a3 = m.m_matrix[2][0], b3 = m.m_matrix[2][1], c3 = m.m_matrix[2][2], d3 = m.m_matrix[2][3];
    const double a4 = m.m_matrix[3][0], b4 = m.m_matrix[3][1], c4 = m.m_matrix[3][2], d4 = m.m_matrix[3][3];
    return a1 * Det3x3(b2, b3, b4, c2, c3, c4, d2, d3, d4)
         - b1 * Det3x3(a2, a3, a4, c2, c3, c4, d2, d3, d4)
         + c1 * Det3x3(a2, a3, a4, b2, b3, b4, d2, d3, d4)
         - d1 * Det3x3(a2, a3, a4, b2, b3, b4, c2, c3, c4);
}

bool Invert4x4(const TransformationMatrix& m, TransformationMatrix& out) {
    const double det = Det4x4(m);
    if (!std::isfinite(det) || det == 0.0)
        return false;

    const double a1 = m.m_matrix[0][0], b1 = m.m_matrix[0][1], c1 = m.m_matrix[0][2], d1 = m.m_matrix[0][3];
    const double a2 = m.m_matrix[1][0], b2 = m.m_matrix[1][1], c2 = m.m_matrix[1][2], d2 = m.m_matrix[1][3];
    const double a3 = m.m_matrix[2][0], b3 = m.m_matrix[2][1], c3 = m.m_matrix[2][2], d3 = m.m_matrix[2][3];
    const double a4 = m.m_matrix[3][0], b4 = m.m_matrix[3][1], c4 = m.m_matrix[3][2], d4 = m.m_matrix[3][3];

    out.m_matrix[0][0] =  Det3x3(b2, b3, b4, c2, c3, c4, d2, d3, d4) / det;
    out.m_matrix[1][0] = -Det3x3(a2, a3, a4, c2, c3, c4, d2, d3, d4) / det;
    out.m_matrix[2][0] =  Det3x3(a2, a3, a4, b2, b3, b4, d2, d3, d4) / det;
    out.m_matrix[3][0] = -Det3x3(a2, a3, a4, b2, b3, b4, c2, c3, c4) / det;

    out.m_matrix[0][1] = -Det3x3(b1, b3, b4, c1, c3, c4, d1, d3, d4) / det;
    out.m_matrix[1][1] =  Det3x3(a1, a3, a4, c1, c3, c4, d1, d3, d4) / det;
    out.m_matrix[2][1] = -Det3x3(a1, a3, a4, b1, b3, b4, d1, d3, d4) / det;
    out.m_matrix[3][1] =  Det3x3(a1, a3, a4, b1, b3, b4, c1, c3, c4) / det;

    out.m_matrix[0][2] =  Det3x3(b1, b2, b4, c1, c2, c4, d1, d2, d4) / det;
    out.m_matrix[1][2] = -Det3x3(a1, a2, a4, c1, c2, c4, d1, d2, d4) / det;
    out.m_matrix[2][2] =  Det3x3(a1, a2, a4, b1, b2, b4, d1, d2, d4) / det;
    out.m_matrix[3][2] = -Det3x3(a1, a2, a4, b1, b2, b4, c1, c2, c4) / det;

    out.m_matrix[0][3] = -Det3x3(b1, b2, b3, c1, c2, c3, d1, d2, d3) / det;
    out.m_matrix[1][3] =  Det3x3(a1, a2, a3, c1, c2, c3, d1, d2, d3) / det;
    out.m_matrix[2][3] = -Det3x3(a1, a2, a3, b1, b2, b3, d1, d2, d3) / det;
    out.m_matrix[3][3] =  Det3x3(a1, a2, a3, b1, b2, b3, c1, c2, c3) / det;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (!std::isfinite(out.m_matrix[i][j]))
                return false;
        }
    }
    return true;
}

struct Decomposed2 {
    double scaleX{1.0};
    double scaleY{1.0};
    double translateX{0.0};
    double translateY{0.0};
    double angle{0.0};
    double m11{1.0};
    double m12{0.0};
    double m21{0.0};
    double m22{1.0};
};

bool Decompose2(const TransformationMatrix& m, Decomposed2& result) {
    double row0x = m.m_matrix[0][0];
    double row0y = m.m_matrix[0][1];
    double row1x = m.m_matrix[1][0];
    double row1y = m.m_matrix[1][1];

    const double det = row0x * row1y - row0y * row1x;
    if (!std::isfinite(det) || det == 0.0)
        return false;

    result.translateX = m.m_matrix[3][0];
    result.translateY = m.m_matrix[3][1];
    if (!std::isfinite(result.translateX) || !std::isfinite(result.translateY))
        return false;

    double scaleX = std::hypot(row0x, row0y);
    double scaleY = std::hypot(row1x, row1y);
    if (!std::isfinite(scaleX) || !std::isfinite(scaleY) || scaleX == 0.0 || scaleY == 0.0)
        return false;

    if (det < 0.0) {
        if (row0x < row1y)
            scaleX = -scaleX;
        else
            scaleY = -scaleY;
    }

    row0x /= scaleX;
    row0y /= scaleX;
    row1x /= scaleY;
    row1y /= scaleY;

    const double angle = std::atan2(row0y, row0x);
    const double sn = -row0y;
    const double cs = row0x;

    result.scaleX = scaleX;
    result.scaleY = scaleY;
    result.angle = angle;
    result.m11 = row0x * cs - row0y * sn;
    result.m12 = row0x * sn + row0y * cs;
    result.m21 = row1x * cs - row1y * sn;
    result.m22 = row1x * sn + row1y * cs;
    return std::isfinite(result.angle)
        && std::isfinite(result.m11) && std::isfinite(result.m12)
        && std::isfinite(result.m21) && std::isfinite(result.m22);
}

TransformationMatrix Recompose2(const Decomposed2& d) {
    TransformationMatrix out = Make2DMatrix(d.m11, d.m12, d.m21, d.m22, 0.0, 0.0);
    const double sn = std::sin(d.angle);
    const double cs = std::cos(d.angle);
    const TransformationMatrix rot = Make2DMatrix(cs, sn, -sn, cs, 0.0, 0.0);
    out = MultiplyMatrices(rot, out);
    const TransformationMatrix scale = Make2DMatrix(d.scaleX, 0.0, 0.0, d.scaleY, 0.0, 0.0);
    out = MultiplyMatrices(out, scale);
    out.m_matrix[3][0] = d.translateX;
    out.m_matrix[3][1] = d.translateY;
    return out;
}

void Blend2(TransformationMatrix& to, const TransformationMatrix& from, double progress) {
    Decomposed2 fromDecomp;
    Decomposed2 toDecomp;
    if (!Decompose2(from, fromDecomp) || !Decompose2(to, toDecomp)) {
        if (progress < 0.5)
            to = from;
        return;
    }

    if ((fromDecomp.scaleX < 0.0 && toDecomp.scaleY < 0.0) || (fromDecomp.scaleY < 0.0 && toDecomp.scaleX < 0.0)) {
        fromDecomp.scaleX = -fromDecomp.scaleX;
        fromDecomp.scaleY = -fromDecomp.scaleY;
        fromDecomp.angle += fromDecomp.angle < 0.0 ? kPi : -kPi;
    }

    fromDecomp.angle = std::fmod(fromDecomp.angle, 2.0 * kPi);
    toDecomp.angle = std::fmod(toDecomp.angle, 2.0 * kPi);

    if (fromDecomp.angle != 0.0 || toDecomp.angle != 0.0) {
        if (fromDecomp.angle == 0.0)
            fromDecomp.angle = 2.0 * kPi;
        if (toDecomp.angle == 0.0)
            toDecomp.angle = 2.0 * kPi;
    }

    if (std::fabs(fromDecomp.angle - toDecomp.angle) > kPi) {
        if (fromDecomp.angle > toDecomp.angle)
            fromDecomp.angle -= 2.0 * kPi;
        else
            toDecomp.angle -= 2.0 * kPi;
    }

    Decomposed2 blended;
    blended.scaleX = std::lerp(fromDecomp.scaleX, toDecomp.scaleX, progress);
    blended.scaleY = std::lerp(fromDecomp.scaleY, toDecomp.scaleY, progress);
    blended.translateX = std::lerp(fromDecomp.translateX, toDecomp.translateX, progress);
    blended.translateY = std::lerp(fromDecomp.translateY, toDecomp.translateY, progress);
    blended.angle = fromDecomp.angle + (toDecomp.angle - fromDecomp.angle) * progress;
    blended.m11 = fromDecomp.m11 + (toDecomp.m11 - fromDecomp.m11) * progress;
    blended.m12 = fromDecomp.m12 + (toDecomp.m12 - fromDecomp.m12) * progress;
    blended.m21 = fromDecomp.m21 + (toDecomp.m21 - fromDecomp.m21) * progress;
    blended.m22 = fromDecomp.m22 + (toDecomp.m22 - fromDecomp.m22) * progress;
    to = Recompose2(blended);
}

struct Vec3 {
    double x{0.0};
    double y{0.0};
    double z{0.0};
};

double Vec3Length(const Vec3& v) {
    return std::hypot(v.x, v.y, v.z);
}

double Vec3Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Vec3Cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

Vec3 Vec3Combine(const Vec3& a, const Vec3& b, double ascl, double bscl) {
    return {
        ascl * a.x + bscl * b.x,
        ascl * a.y + bscl * b.y,
        ascl * a.z + bscl * b.z,
    };
}

struct Decomposed4 {
    double scaleX{1.0};
    double scaleY{1.0};
    double scaleZ{1.0};
    double skewXY{0.0};
    double skewXZ{0.0};
    double skewYZ{0.0};
    double quaternionX{0.0};
    double quaternionY{0.0};
    double quaternionZ{0.0};
    double quaternionW{1.0};
    double translateX{0.0};
    double translateY{0.0};
    double translateZ{0.0};
    double perspectiveX{0.0};
    double perspectiveY{0.0};
    double perspectiveZ{0.0};
    double perspectiveW{1.0};
};

bool Decompose4(const TransformationMatrix& input, Decomposed4& result) {
    TransformationMatrix local = input;
    if (local.m_matrix[3][3] == 0.0 || !std::isfinite(local.m_matrix[3][3]))
        return false;

    const double w = local.m_matrix[3][3];
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            local.m_matrix[i][j] /= w;
            if (!std::isfinite(local.m_matrix[i][j]))
                return false;
        }
    }

    TransformationMatrix perspectiveMatrix = local;
    perspectiveMatrix.m_matrix[0][3] = 0.0;
    perspectiveMatrix.m_matrix[1][3] = 0.0;
    perspectiveMatrix.m_matrix[2][3] = 0.0;
    perspectiveMatrix.m_matrix[3][3] = 1.0;

    const double perspectiveDet = Det4x4(perspectiveMatrix);
    if (!std::isfinite(perspectiveDet) || perspectiveDet == 0.0)
        return false;

    if (local.m_matrix[0][3] != 0.0 || local.m_matrix[1][3] != 0.0 || local.m_matrix[2][3] != 0.0) {
        const double rhs[4] = {
            local.m_matrix[0][3],
            local.m_matrix[1][3],
            local.m_matrix[2][3],
            local.m_matrix[3][3],
        };
        TransformationMatrix inversePerspective;
        if (!Invert4x4(perspectiveMatrix, inversePerspective))
            return false;

        result.perspectiveX = rhs[0] * inversePerspective.m_matrix[0][0] + rhs[1] * inversePerspective.m_matrix[0][1]
                            + rhs[2] * inversePerspective.m_matrix[0][2] + rhs[3] * inversePerspective.m_matrix[0][3];
        result.perspectiveY = rhs[0] * inversePerspective.m_matrix[1][0] + rhs[1] * inversePerspective.m_matrix[1][1]
                            + rhs[2] * inversePerspective.m_matrix[1][2] + rhs[3] * inversePerspective.m_matrix[1][3];
        result.perspectiveZ = rhs[0] * inversePerspective.m_matrix[2][0] + rhs[1] * inversePerspective.m_matrix[2][1]
                            + rhs[2] * inversePerspective.m_matrix[2][2] + rhs[3] * inversePerspective.m_matrix[2][3];
        result.perspectiveW = rhs[0] * inversePerspective.m_matrix[3][0] + rhs[1] * inversePerspective.m_matrix[3][1]
                            + rhs[2] * inversePerspective.m_matrix[3][2] + rhs[3] * inversePerspective.m_matrix[3][3];

        local.m_matrix[0][3] = 0.0;
        local.m_matrix[1][3] = 0.0;
        local.m_matrix[2][3] = 0.0;
        local.m_matrix[3][3] = 1.0;
    } else {
        result.perspectiveX = 0.0;
        result.perspectiveY = 0.0;
        result.perspectiveZ = 0.0;
        result.perspectiveW = 1.0;
    }

    result.translateX = local.m_matrix[3][0];
    result.translateY = local.m_matrix[3][1];
    result.translateZ = local.m_matrix[3][2];
    local.m_matrix[3][0] = 0.0;
    local.m_matrix[3][1] = 0.0;
    local.m_matrix[3][2] = 0.0;

    Vec3 row[3] = {
        {local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[0][2]},
        {local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[1][2]},
        {local.m_matrix[2][0], local.m_matrix[2][1], local.m_matrix[2][2]},
    };

    result.scaleX = Vec3Length(row[0]);
    if (!std::isfinite(result.scaleX) || result.scaleX == 0.0)
        return false;
    row[0] = {row[0].x / result.scaleX, row[0].y / result.scaleX, row[0].z / result.scaleX};

    result.skewXY = Vec3Dot(row[0], row[1]);
    row[1] = Vec3Combine(row[1], row[0], 1.0, -result.skewXY);

    result.scaleY = Vec3Length(row[1]);
    if (!std::isfinite(result.scaleY) || result.scaleY == 0.0)
        return false;
    row[1] = {row[1].x / result.scaleY, row[1].y / result.scaleY, row[1].z / result.scaleY};
    result.skewXY /= result.scaleY;

    result.skewXZ = Vec3Dot(row[0], row[2]);
    row[2] = Vec3Combine(row[2], row[0], 1.0, -result.skewXZ);
    result.skewYZ = Vec3Dot(row[1], row[2]);
    row[2] = Vec3Combine(row[2], row[1], 1.0, -result.skewYZ);

    result.scaleZ = Vec3Length(row[2]);
    if (!std::isfinite(result.scaleZ) || result.scaleZ == 0.0)
        return false;
    row[2] = {row[2].x / result.scaleZ, row[2].y / result.scaleZ, row[2].z / result.scaleZ};
    result.skewXZ /= result.scaleZ;
    result.skewYZ /= result.scaleZ;

    const Vec3 pdum3 = Vec3Cross(row[1], row[2]);
    if (Vec3Dot(row[0], pdum3) < 0.0) {
        result.scaleX = -result.scaleX;
        result.scaleY = -result.scaleY;
        result.scaleZ = -result.scaleZ;
        for (int i = 0; i < 3; ++i)
            row[i] = {-row[i].x, -row[i].y, -row[i].z};
    }

    const double trace = row[0].x + row[1].y + row[2].z;
    if (trace > 0.0) {
        const double root = std::sqrt(trace + 1.0);
        result.quaternionW = 0.5 * root;
        const double inv = 0.5 / root;
        result.quaternionX = (row[2].y - row[1].z) * inv;
        result.quaternionY = (row[0].z - row[2].x) * inv;
        result.quaternionZ = (row[1].x - row[0].y) * inv;
    } else if (row[0].x > row[1].y && row[0].x > row[2].z) {
        const double root = std::sqrt(1.0 + row[0].x - row[1].y - row[2].z);
        result.quaternionX = 0.5 * root;
        const double inv = 0.5 / root;
        result.quaternionY = (row[0].y + row[1].x) * inv;
        result.quaternionZ = (row[0].z + row[2].x) * inv;
        result.quaternionW = (row[2].y - row[1].z) * inv;
    } else if (row[1].y > row[2].z) {
        const double root = std::sqrt(1.0 + row[1].y - row[0].x - row[2].z);
        result.quaternionY = 0.5 * root;
        const double inv = 0.5 / root;
        result.quaternionX = (row[0].y + row[1].x) * inv;
        result.quaternionZ = (row[1].z + row[2].y) * inv;
        result.quaternionW = (row[0].z - row[2].x) * inv;
    } else {
        const double root = std::sqrt(1.0 + row[2].z - row[0].x - row[1].y);
        result.quaternionZ = 0.5 * root;
        const double inv = 0.5 / root;
        result.quaternionX = (row[0].z + row[2].x) * inv;
        result.quaternionY = (row[1].z + row[2].y) * inv;
        result.quaternionW = (row[1].x - row[0].y) * inv;
    }
    return std::isfinite(result.scaleX) && std::isfinite(result.scaleY) && std::isfinite(result.scaleZ)
        && std::isfinite(result.skewXY) && std::isfinite(result.skewXZ) && std::isfinite(result.skewYZ)
        && std::isfinite(result.translateX) && std::isfinite(result.translateY) && std::isfinite(result.translateZ)
        && std::isfinite(result.perspectiveX) && std::isfinite(result.perspectiveY)
        && std::isfinite(result.perspectiveZ) && std::isfinite(result.perspectiveW)
        && std::isfinite(result.quaternionX) && std::isfinite(result.quaternionY)
        && std::isfinite(result.quaternionZ) && std::isfinite(result.quaternionW);
}

void SlerpQuaternion(const Decomposed4& from, const Decomposed4& to, double progress, Decomposed4& out) {
    double dot = from.quaternionX * to.quaternionX
               + from.quaternionY * to.quaternionY
               + from.quaternionZ * to.quaternionZ
               + from.quaternionW * to.quaternionW;
    double toX = to.quaternionX;
    double toY = to.quaternionY;
    double toZ = to.quaternionZ;
    double toW = to.quaternionW;
    if (dot < 0.0) {
        dot = -dot;
        toX = -toX;
        toY = -toY;
        toZ = -toZ;
        toW = -toW;
    }
    dot = std::clamp(dot, -1.0, 1.0);
    const double theta = std::acos(dot);
    if (std::fabs(theta) < kSmallNumber) {
        out.quaternionX = from.quaternionX;
        out.quaternionY = from.quaternionY;
        out.quaternionZ = from.quaternionZ;
        out.quaternionW = from.quaternionW;
        return;
    }
    const double sinTheta = std::sin(theta);
    const double scaleFrom = std::sin((1.0 - progress) * theta) / sinTheta;
    const double scaleTo = std::sin(progress * theta) / sinTheta;
    out.quaternionX = scaleFrom * from.quaternionX + scaleTo * toX;
    out.quaternionY = scaleFrom * from.quaternionY + scaleTo * toY;
    out.quaternionZ = scaleFrom * from.quaternionZ + scaleTo * toZ;
    out.quaternionW = scaleFrom * from.quaternionW + scaleTo * toW;
}

TransformationMatrix Recompose4(const Decomposed4& d) {
    TransformationMatrix out;
    out.m_matrix[0][3] = d.perspectiveX;
    out.m_matrix[1][3] = d.perspectiveY;
    out.m_matrix[2][3] = d.perspectiveZ;
    out.m_matrix[3][3] = d.perspectiveW;

    _ZN7WebCore20TransformationMatrix11translate3dEddd(&out, d.translateX, d.translateY, d.translateZ);

    const double x = d.quaternionX;
    const double y = d.quaternionY;
    const double z = d.quaternionZ;
    const double w = d.quaternionW;
    TransformationMatrix rot;
    rot.m_matrix[0][0] = 1.0 - 2.0 * (y * y + z * z);
    rot.m_matrix[0][1] = 2.0 * (x * y - z * w);
    rot.m_matrix[0][2] = 2.0 * (x * z + y * w);
    rot.m_matrix[1][0] = 2.0 * (x * y + z * w);
    rot.m_matrix[1][1] = 1.0 - 2.0 * (x * x + z * z);
    rot.m_matrix[1][2] = 2.0 * (y * z - x * w);
    rot.m_matrix[2][0] = 2.0 * (x * z - y * w);
    rot.m_matrix[2][1] = 2.0 * (y * z + x * w);
    rot.m_matrix[2][2] = 1.0 - 2.0 * (x * x + y * y);
    out = MultiplyMatrices(out, rot);

    if (d.skewYZ != 0.0) {
        TransformationMatrix tmp;
        tmp.m_matrix[2][1] = d.skewYZ;
        out = MultiplyMatrices(out, tmp);
    }
    if (d.skewXZ != 0.0) {
        TransformationMatrix tmp;
        tmp.m_matrix[2][0] = d.skewXZ;
        out = MultiplyMatrices(out, tmp);
    }
    if (d.skewXY != 0.0) {
        TransformationMatrix tmp;
        tmp.m_matrix[1][0] = d.skewXY;
        out = MultiplyMatrices(out, tmp);
    }

    TransformationMatrix scale;
    scale.m_matrix[0][0] = d.scaleX;
    scale.m_matrix[1][1] = d.scaleY;
    scale.m_matrix[2][2] = d.scaleZ;
    out = MultiplyMatrices(out, scale);
    return out;
}

void Blend4(TransformationMatrix& to, const TransformationMatrix& from, double progress) {
    Decomposed4 fromDecomp;
    Decomposed4 toDecomp;
    if (!Decompose4(from, fromDecomp) || !Decompose4(to, toDecomp)) {
        if (progress < 0.5)
            to = from;
        return;
    }

    Decomposed4 blended;
    blended.scaleX = std::lerp(fromDecomp.scaleX, toDecomp.scaleX, progress);
    blended.scaleY = std::lerp(fromDecomp.scaleY, toDecomp.scaleY, progress);
    blended.scaleZ = std::lerp(fromDecomp.scaleZ, toDecomp.scaleZ, progress);
    blended.skewXY = fromDecomp.skewXY + (toDecomp.skewXY - fromDecomp.skewXY) * progress;
    blended.skewXZ = fromDecomp.skewXZ + (toDecomp.skewXZ - fromDecomp.skewXZ) * progress;
    blended.skewYZ = fromDecomp.skewYZ + (toDecomp.skewYZ - fromDecomp.skewYZ) * progress;
    blended.translateX = std::lerp(fromDecomp.translateX, toDecomp.translateX, progress);
    blended.translateY = std::lerp(fromDecomp.translateY, toDecomp.translateY, progress);
    blended.translateZ = std::lerp(fromDecomp.translateZ, toDecomp.translateZ, progress);
    blended.perspectiveX = fromDecomp.perspectiveX + (toDecomp.perspectiveX - fromDecomp.perspectiveX) * progress;
    blended.perspectiveY = fromDecomp.perspectiveY + (toDecomp.perspectiveY - fromDecomp.perspectiveY) * progress;
    blended.perspectiveZ = fromDecomp.perspectiveZ + (toDecomp.perspectiveZ - fromDecomp.perspectiveZ) * progress;
    blended.perspectiveW = fromDecomp.perspectiveW + (toDecomp.perspectiveW - fromDecomp.perspectiveW) * progress;
    SlerpQuaternion(fromDecomp, toDecomp, progress, blended);
    to = Recompose4(blended);
}

void BlendMatrices(TransformationMatrix& to, const TransformationMatrix& from, double progress) {
    if (IsMatrixIdentity(from) && IsMatrixIdentity(to))
        return;
    if (IsMatrixAffine(from) && IsMatrixAffine(to))
        Blend2(to, from, progress);
    else
        Blend4(to, from, progress);
}

bool APS5_VABI MatrixIsRepresentableIn2D(const MatrixTransformOperation* self) {
    static_cast<void>(ValidateOperation(self, OperationValidationMode::ReadOnly, __func__));
    return true;
}

void ConstructMatrix(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f, bool heapAllocated, const char* function) {
    MatrixTransformOperation constructed{};
    constructed.m_vptr = const_cast<OperationVtable<MatrixTransformOperation>*>(&MatrixVtableInstance.dispatch);
    constructed.m_refCount = 1;
    constructed.m_type = static_cast<std::uint8_t>(TransformOperation::Type::Matrix);
    constructed.m_a = a;
    constructed.m_b = b;
    constructed.m_c = c;
    constructed.m_d = d;
    constructed.m_e = e;
    constructed.m_f = f;
    WriteGuestValue(self, constructed, function);
    RegisterLiveOperation(self, LiveOperationKind::Matrix, heapAllocated);
}

void ConstructMatrix3D(Matrix3DTransformOperation* self, const TransformationMatrix& mat, bool heapAllocated, const char* function) {
    Matrix3DTransformOperation constructed{};
    constructed.m_vptr = &Matrix3DVtableInstance.dispatch;
    constructed.m_refCount = 1;
    constructed.m_type = TransformOperation::Type::Matrix3D;
    constructed.m_matrix = mat;
    WriteGuestValue(self, constructed, function);
    RegisterLiveOperation(self, LiveOperationKind::Matrix3D, heapAllocated);
}

MatrixTransformOperation* AllocateMatrix(double a, double b, double c, double d, double e, double f, const char* function) {
    void* mem = _ZN3WTF10fastMallocEm(sizeof(MatrixTransformOperation));
    FastMallocGuard guard{mem};
    auto* object = static_cast<MatrixTransformOperation*>(mem);
    ConstructMatrix(object, a, b, c, d, e, f, true, function);
    guard.ptr = nullptr;
    return object;
}

Matrix3DTransformOperation* AllocateMatrix3D(const TransformationMatrix& mat, const char* function) {
    void* mem = _ZN3WTF10fastMallocEm(sizeof(Matrix3DTransformOperation));
    FastMallocGuard guard{mem};
    auto* object = static_cast<Matrix3DTransformOperation*>(mem);
    ConstructMatrix3D(object, mat, true, function);
    guard.ptr = nullptr;
    return object;
}

}  // namespace

extern "C" {

MatrixTransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation6createEdddddd(MatrixTransformOperation** result, double a, double b, double c, double d, double e, double f) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    return PublishOwnedGuestResult(result, AllocateMatrix(a, b, c, d, e, f, __func__), LiveOperationKind::Matrix, __func__);
}

MatrixTransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(MatrixTransformOperation** result, const TransformationMatrix& t) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    return PublishOwnedGuestResult(
        result,
        AllocateMatrix(local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], __func__),
        LiveOperationKind::Matrix,
        __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1Edddddd(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f) {
    ConstructMatrix(self, a, b, c, d, e, f, false, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2Edddddd(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f) {
    ConstructMatrix(self, a, b, c, d, e, f, false, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(MatrixTransformOperation* self, const TransformationMatrix& t) {
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    ConstructMatrix(self, local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], false, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(MatrixTransformOperation* self, const TransformationMatrix& t) {
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    ConstructMatrix(self, local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], false, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD2Ev(MatrixTransformOperation* self) {
    DestroyInPlaceOperation(self, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD1Ev(MatrixTransformOperation* self) {
    DestroyInPlaceOperation(self, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD0Ev(MatrixTransformOperation* self) {
    DestroyDeletingOperation(self, __func__);
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(const MatrixTransformOperation* self) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return local.m_a == 1.0 && local.m_b == 0.0 && local.m_c == 0.0 && local.m_d == 1.0 && local.m_e == 0.0 && local.m_f == 0.0;
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(const MatrixTransformOperation* self) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return !(local.m_a == 1.0 && local.m_b == 0.0 && local.m_c == 0.0 && local.m_d == 1.0 && local.m_e == 0.0 && local.m_f == 0.0);
}

TransformOperation** APS5_VABI _ZNK7WebCore24MatrixTransformOperation5cloneEv(TransformOperation** result, const MatrixTransformOperation* self) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return PublishOwnedGuestResult(result, AllocateMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f, __func__), LiveOperationKind::Matrix, __func__);
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(const MatrixTransformOperation* self, const TransformOperation& other) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    const std::uint32_t otherType = ReadOperationType(&other, __func__);
    if (otherType != OperationTraits<MatrixTransformOperation>::kExpectedType)
        return false;
    const auto otherMatrix = ValidateOperation(
        reinterpret_cast<const MatrixTransformOperation*>(&other),
        OperationValidationMode::ReadOnly,
        __func__).snapshot;
    return local.m_a == otherMatrix.m_a && local.m_b == otherMatrix.m_b
        && local.m_c == otherMatrix.m_c && local.m_d == otherMatrix.m_d
        && local.m_e == otherMatrix.m_e && local.m_f == otherMatrix.m_f;
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const MatrixTransformOperation* self, TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    static_cast<void>(ReadGuestValue(&borderBoxSize, __func__));
    TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    const TransformationMatrix opMatrix = Make2DMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f);
    _ZN7WebCore20TransformationMatrix8multiplyERKS0_(&localTransform, opMatrix);
    WriteGuestValue(&transform, localTransform, __func__);
    return false;
}

TransformOperation** APS5_VABI _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(TransformOperation** result, MatrixTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    if (from) {
        const std::uint32_t fromType = ReadOperationType(from, __func__);
        if (fromType != OperationTraits<MatrixTransformOperation>::kExpectedType)
            return PublishRetainedGuestResult(result, self, __func__);
    }
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    TransformationMatrix fromT;
    if (from) {
        const auto fromMatrix = ValidateOperation(
            reinterpret_cast<const MatrixTransformOperation*>(from),
            OperationValidationMode::ReadOnly,
            __func__).snapshot;
        fromT = Make2DMatrix(fromMatrix.m_a, fromMatrix.m_b, fromMatrix.m_c, fromMatrix.m_d, fromMatrix.m_e, fromMatrix.m_f);
    }

    TransformationMatrix toT = Make2DMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f);
    if (blendToIdentity)
        std::swap(fromT, toT);

    BlendMatrices(toT, fromT, progress);
    return PublishOwnedGuestResult(
        result,
        AllocateMatrix(toT.m_matrix[0][0], toT.m_matrix[0][1], toT.m_matrix[1][0], toT.m_matrix[1][1], toT.m_matrix[3][0], toT.m_matrix[3][1], __func__),
        LiveOperationKind::Matrix,
        __func__);
}

void APS5_VABI _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(const MatrixTransformOperation* self, TextStream& stream) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    RequireReadableGuestBytes(&stream, sizeof(TextStream), __func__);
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    const auto tail = ReadGuestValue(
        reinterpret_cast<const RawTextStreamTail*>(
            reinterpret_cast<const unsigned char*>(&stream) + offsetof(TextStream, indent)),
        __func__);
    TextStream staged{};
    staged.text.shouldCrashOnOverflow = true;
    staged.indent = tail.indent;
    staged.formattingFlags = tail.formattingFlags;
    staged.multiLineMode = tail.multiLineMode;
    staged.containerSizeLimit = tail.containerSizeLimit;
    _ZN3WTF10TextStreamlsEPKc(&staged, "(");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_a);
    _ZN3WTF10TextStreamlsEPKc(&staged, ", ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_b);
    _ZN3WTF10TextStreamlsEPKc(&staged, ", ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_c);
    _ZN3WTF10TextStreamlsEPKc(&staged, ", ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_d);
    _ZN3WTF10TextStreamlsEPKc(&staged, ", ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_e);
    _ZN3WTF10TextStreamlsEPKc(&staged, ", ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(staged, local.m_f);
    _ZN3WTF10TextStreamlsEPKc(&staged, ")");
    const String formatted = _ZN3WTF10TextStream7releaseEv(&staged);
    AppendStagedStringToGuestStream(&stream, formatted, __func__);
}

Matrix3DTransformOperation** APS5_VABI _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(Matrix3DTransformOperation** result, const TransformationMatrix& mat) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    return PublishOwnedGuestResult(result, AllocateMatrix3D(local, __func__), LiveOperationKind::Matrix3D, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(Matrix3DTransformOperation* self, const TransformationMatrix& mat) {
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    ConstructMatrix3D(self, local, false, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(Matrix3DTransformOperation* self, const TransformationMatrix& mat) {
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    ConstructMatrix3D(self, local, false, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD2Ev(Matrix3DTransformOperation* self) {
    DestroyInPlaceOperation(self, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD1Ev(Matrix3DTransformOperation* self) {
    DestroyInPlaceOperation(self, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD0Ev(Matrix3DTransformOperation* self) {
    DestroyDeletingOperation(self, __func__);
}

TransformationMatrix* APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(TransformationMatrix* result, const Matrix3DTransformOperation* self) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    WriteGuestValue(result, local.m_matrix, __func__);
    return result;
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(const Matrix3DTransformOperation* self) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return IsMatrixIdentity(local.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(const Matrix3DTransformOperation* self) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return IsMatrixAffine(local.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(const Matrix3DTransformOperation* self) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return !IsMatrixIdentity(local.m_matrix);
}

TransformOperation** APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(TransformOperation** result, const Matrix3DTransformOperation* self) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    return PublishOwnedGuestResult(result, AllocateMatrix3D(local.m_matrix, __func__), LiveOperationKind::Matrix3D, __func__);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(const Matrix3DTransformOperation* self, const TransformOperation& other) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    const std::uint32_t otherType = ReadOperationType(&other, __func__);
    if (otherType != OperationTraits<Matrix3DTransformOperation>::kExpectedType)
        return false;
    const auto otherMatrix = ValidateOperation(
        static_cast<const Matrix3DTransformOperation*>(&other),
        OperationValidationMode::ReadOnly,
        __func__).snapshot;
    return MatricesEqual(local.m_matrix, otherMatrix.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const Matrix3DTransformOperation* self, TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    static_cast<void>(ReadGuestValue(&borderBoxSize, __func__));
    TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    _ZN7WebCore20TransformationMatrix8multiplyERKS0_(&localTransform, local.m_matrix);
    WriteGuestValue(&transform, localTransform, __func__);
    return false;
}

TransformOperation** APS5_VABI _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(TransformOperation** result, Matrix3DTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    RequireWritableGuestBytes(result, sizeof(*result), __func__);
    if (from) {
        const std::uint32_t fromType = ReadOperationType(from, __func__);
        if (fromType != OperationTraits<Matrix3DTransformOperation>::kExpectedType)
            return PublishRetainedGuestResult(result, self, __func__);
    }
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    TransformationMatrix fromT;
    if (from) {
        const auto fromMatrix = ValidateOperation(
            static_cast<const Matrix3DTransformOperation*>(from),
            OperationValidationMode::ReadOnly,
            __func__).snapshot;
        fromT = fromMatrix.m_matrix;
    }

    TransformationMatrix toT = local.m_matrix;
    if (blendToIdentity)
        std::swap(fromT, toT);

    BlendMatrices(toT, fromT, progress);
    return PublishOwnedGuestResult(result, AllocateMatrix3D(toT, __func__), LiveOperationKind::Matrix3D, __func__);
}

void APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(const Matrix3DTransformOperation* self, TextStream& stream) {
    const auto local = ValidateOperation(self, OperationValidationMode::ReadOnly, __func__).snapshot;
    RequireReadableGuestBytes(&stream, sizeof(TextStream), __func__);
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    const auto tail = ReadGuestValue(
        reinterpret_cast<const RawTextStreamTail*>(
            reinterpret_cast<const unsigned char*>(&stream) + offsetof(TextStream, indent)),
        __func__);
    TextStream staged{};
    staged.text.shouldCrashOnOverflow = true;
    staged.indent = tail.indent;
    staged.formattingFlags = tail.formattingFlags;
    staged.multiLineMode = tail.multiLineMode;
    staged.containerSizeLimit = tail.containerSizeLimit;
    _ZN3WTF10TextStreamlsEPKc(&staged, "matrix3d(");
    _ZN7WebCorelsERN3WTF10TextStreamERKNS_20TransformationMatrixE(staged, local.m_matrix);
    _ZN3WTF10TextStreamlsEPKc(&staged, ")");
    const String formatted = _ZN3WTF10TextStream7releaseEv(&staged);
    AppendStagedStringToGuestStream(&stream, formatted, __func__);
}

}
