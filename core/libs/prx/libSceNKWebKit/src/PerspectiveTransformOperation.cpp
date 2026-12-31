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
 */
/*
 * Derived from Source/WebCore/platform/graphics/transforms/PerspectiveTransformOperation.h@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/PerspectiveTransformOperation.cpp@c55364d53f971f63a709976f168d932d558b8909
 */
/*
    Copyright (C) 1999 Lars Knoll (knoll@kde.org)
    Copyright (C) 2006, 2008, 2014 Apple Inc. All rights reserved.
    Copyright (C) 2011 Rik Cabanier (cabanier@adobe.com)
    Copyright (C) 2011 Adobe Systems Incorporated. All rights reserved.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Library General Public
    License as published by the Free Software Foundation; either
    version 2 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Library General Public License for more details.

    You should have received a copy of the GNU Library General Public License
    along with this library; see the file COPYING.LIB.  If not, write to
    the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
    Boston, MA 02110-1301, USA.

    Derived from Source/WebCore/platform/Length.h@c55364d53f971f63a709976f168d932d558b8909
*/

#include "prx/libSceNKWebKit/include/PerspectiveTransformOperationExports.hpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/LegacyExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

using WebCore::LegacyLength;
using WebCore::LegacyLengthType;

template<typename T>
T ReadGuestValue(const T* pointer, const char* function) {
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T)))
        throw std::invalid_argument(std::string(function) + ": unreadable guest value");
    return value;
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(pointer, size);
        ok = guard.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok) throw std::invalid_argument(std::string(function) + ": unwritable guest value");
}

template<typename T>
void RequireWritableGuestValue(T* pointer, const char* function) {
    RequireWritableGuestBytes(pointer, sizeof(T), function);
}

template<typename T>
bool TryPublishGuestValue(T* pointer, const T& value, const T& previous, bool canRestore) {
    if (GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T))) return true;
    if (canRestore) static_cast<void>(GuestCopyOut_nid_no_patch(pointer, &previous, sizeof(T)));
    return false;
}

template<typename T>
bool TrySnapshotGuestValue(const T* pointer, T& value) {
    try {
        return GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T));
    } catch (const std::runtime_error&) {
        return false;
    }
}

struct FastMallocGuard {
    void* ptr = nullptr;

    ~FastMallocGuard() {
        if (ptr) {
            try {
                _ZN3WTF8fastFreeEPv(ptr);
            } catch (...) {
            }
        }
    }
};

float LengthValue(const LegacyLength& length) {
    return length.m_isFloat ? length.m_floatValue : static_cast<float>(length.m_intValue);
}

float PerspectiveValue(const LegacyLength& length) {
    switch (length.m_type) {
    case LegacyLengthType::Fixed:
        return LengthValue(length);
    case LegacyLengthType::Percent:
        return static_cast<float>(1.0f * LengthValue(length) / 100.0f);
    case LegacyLengthType::FillAvailable:
    case LegacyLengthType::Auto:
        return 1.0f;
    case LegacyLengthType::Calculated:
        throw std::invalid_argument("calculated WebCore length");
    default:
        return 0.0f;
    }
}

constexpr std::uint32_t PerspectiveOperationType = static_cast<std::uint32_t>(WebCore::TransformOperation::Type::Perspective);

struct ErrnoGuard {
    int saved{errno};
    ~ErrnoGuard() { errno = saved; }
};

template<typename TValue>
TValue ReadGuest(const TValue* source, const char* caller) {
    if (!source)
        GuestFault_nid_no_patch(caller);
    TValue out{};
    ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(&out, source, sizeof(TValue)))
        GuestFault_nid_no_patch(caller);
    return out;
}

template<typename TValue>
void WriteGuest(TValue* destination, const TValue& value, const char* caller) {
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite hostWrite(destination, sizeof(TValue));
    if (!hostWrite.Open() || !GuestWritable_nid_no_patch(destination, sizeof(TValue)))
        GuestFault_nid_no_patch(caller);
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(TValue)))
        GuestFault_nid_no_patch(caller);
}

void RequireReadableGuest(const void* source, std::size_t size, const char* caller) {
    if (size == 0)
        return;
    if (!source)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    if (!GuestReadable_nid_no_patch(source, size))
        GuestFault_nid_no_patch(caller);
}

void RequireWritableGuest(void* destination, std::size_t size, const char* caller) {
    if (size == 0)
        return;
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite hostWrite(destination, size);
    if (!hostWrite.Open() || !GuestWritable_nid_no_patch(destination, size))
        GuestFault_nid_no_patch(caller);
}

WebCore::LegacyTransformOperation** PublishRetainedGuestResult(
    WebCore::LegacyTransformOperation** result,
    WebCore::LegacyTransformOperation* selfBase,
    const char* caller) {
    if (!result || !selfBase)
        GuestFault_nid_no_patch(caller);
    auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(selfBase) + offsetof(WebCore::LegacyTransformOperation, m_refCount));
    const std::uint32_t current = ReadGuest(refCountPtr, caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite resultWrite(result, sizeof(*result));
    const GuestArena::HostWrite refWrite(refCountPtr, sizeof(current));
    if (!resultWrite.Open() || !GuestWritable_nid_no_patch(result, sizeof(*result)) ||
        !refWrite.Open() || !GuestWritable_nid_no_patch(refCountPtr, sizeof(current)))
        GuestFault_nid_no_patch(caller);
    const std::uint32_t next = current + 1;
    if (!GuestCopyOut_nid_no_patch(result, &selfBase, sizeof(selfBase)))
        GuestFault_nid_no_patch(caller);
    if (!GuestCopyOut_nid_no_patch(refCountPtr, &next, sizeof(next)))
        GuestFault_nid_no_patch(caller);
    return result;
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
static_assert(sizeof(RawCurrentStringBuilder) == sizeof(NKWebKit::WtfAbi::StringBuilder));

void AppendStagedStringToGuestStream(
    NKWebKit::WtfAbi::TextStream* destination,
    const NKWebKit::WtfAbi::String& formatted,
    const char* caller) {
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite streamWrite(destination, sizeof(NKWebKit::WtfAbi::TextStream));
    if (!streamWrite.Open() || !GuestWritable_nid_no_patch(destination, sizeof(NKWebKit::WtfAbi::TextStream)))
        GuestFault_nid_no_patch(caller);
    const unsigned addLen = formatted.impl ? formatted.impl->length : 0u;
    constexpr std::uint64_t kMaxCapacity = 0x7FFFFFFFu;
    if (!NKWebKit::WtfAbi::IsLegacy(destination->text)) {
        const auto cur = ReadGuest(reinterpret_cast<const RawCurrentStringBuilder*>(&destination->text), caller);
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
                const auto activeData = ReadGuest(activeImpl, caller);
                elemSize = (activeData.hashAndFlags & 4u) != 0 ? 1u : sizeof(char16_t);
            }
            if (cur.stringImpl) {
                const auto strImpl = ReadGuest(cur.stringImpl, caller);
                stringImplWrite.emplace(cur.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl));
                if (!stringImplWrite->Open() || !GuestWritable_nid_no_patch(cur.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl)))
                    GuestFault_nid_no_patch(caller);
                if (strImpl.refCount == 2 && (strImpl.hashAndFlags & 3u) == 2u) {
                    auto* const parentSlot = reinterpret_cast<NKWebKit::WtfAbi::StringImpl* const*>(
                        reinterpret_cast<const unsigned char*>(cur.stringImpl) + sizeof(NKWebKit::WtfAbi::StringImpl));
                    auto* const parent = ReadGuest(parentSlot, caller);
                    if (parent) {
                        static_cast<void>(ReadGuest(parent, caller));
                        parentImplWrite.emplace(parent, sizeof(NKWebKit::WtfAbi::StringImpl));
                        if (!parentImplWrite->Open() || !GuestWritable_nid_no_patch(parent, sizeof(NKWebKit::WtfAbi::StringImpl)))
                            GuestFault_nid_no_patch(caller);
                    }
                }
                if (!cur.buffer && currentLen > 0) {
                    if (strImpl.length < currentLen)
                        GuestFault_nid_no_patch(caller);
                    RequireReadableGuest(strImpl.data, static_cast<std::size_t>(currentLen) * elemSize, caller);
                }
            } else if (!cur.buffer && currentLen > 0) {
                GuestFault_nid_no_patch(caller);
            }
            if (cur.buffer) {
                const auto bufImpl = ReadGuest(cur.buffer, caller);
                if (requiredLen <= bufImpl.length) {
                    if (!bufImpl.data)
                        GuestFault_nid_no_patch(caller);
                    auto* const destChars = static_cast<unsigned char*>(const_cast<void*>(bufImpl.data)) + static_cast<std::size_t>(currentLen) * elemSize;
                    const std::size_t writeBytes = static_cast<std::size_t>(addLen) * elemSize;
                    const GuestArena::HostWrite charsWrite(destChars, writeBytes);
                    if (!charsWrite.Open() || !GuestWritable_nid_no_patch(destChars, writeBytes))
                        GuestFault_nid_no_patch(caller);
                } else {
                    const std::uint64_t copyLen = std::max<std::uint64_t>(currentLen, bufImpl.length);
                    if (copyLen > 0)
                        RequireReadableGuest(bufImpl.data, static_cast<std::size_t>(copyLen) * elemSize, caller);
                    bufferImplWrite.emplace(cur.buffer, sizeof(NKWebKit::WtfAbi::StringImpl));
                    if (!bufferImplWrite->Open() || !GuestWritable_nid_no_patch(cur.buffer, sizeof(NKWebKit::WtfAbi::StringImpl)))
                        GuestFault_nid_no_patch(caller);
                }
            }
        }
        _ZN3WTF10TextStreamlsERKNS_6StringE(destination, formatted);
        return;
    }
    const auto raw = ReadGuest(reinterpret_cast<const RawStringBuilder*>(&destination->text), caller);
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
            const auto strImpl = ReadGuest(raw.stringImpl, caller);
            stringImplWrite.emplace(raw.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl));
            if (!stringImplWrite->Open() || !GuestWritable_nid_no_patch(raw.stringImpl, sizeof(NKWebKit::WtfAbi::StringImpl)))
                GuestFault_nid_no_patch(caller);
            if (strImpl.refCount == 2 && (strImpl.hashAndFlags & 3u) == 2u) {
                auto* const parentSlot = reinterpret_cast<NKWebKit::WtfAbi::StringImpl* const*>(
                    reinterpret_cast<const unsigned char*>(raw.stringImpl) + sizeof(NKWebKit::WtfAbi::StringImpl));
                auto* const parent = ReadGuest(parentSlot, caller);
                if (parent) {
                    static_cast<void>(ReadGuest(parent, caller));
                    parentImplWrite.emplace(parent, sizeof(NKWebKit::WtfAbi::StringImpl));
                    if (!parentImplWrite->Open() || !GuestWritable_nid_no_patch(parent, sizeof(NKWebKit::WtfAbi::StringImpl)))
                        GuestFault_nid_no_patch(caller);
                }
            }
            if (!raw.buffer && currentLen > 0) {
                if (strImpl.length < currentLen)
                    GuestFault_nid_no_patch(caller);
                RequireReadableGuest(strImpl.data, static_cast<std::size_t>(currentLen) * elemSize, caller);
            }
        } else if (!raw.buffer && currentLen > 0) {
            GuestFault_nid_no_patch(caller);
        }
        if (raw.buffer) {
            const auto bufImpl = ReadGuest(raw.buffer, caller);
            if (requiredLen <= bufImpl.length) {
                if (!raw.characters)
                    GuestFault_nid_no_patch(caller);
                auto* const destChars = static_cast<unsigned char*>(raw.characters) + static_cast<std::size_t>(currentLen) * elemSize;
                const std::size_t writeBytes = static_cast<std::size_t>(addLen) * elemSize;
                charsWrite.emplace(destChars, writeBytes);
                if (!charsWrite->Open() || !GuestWritable_nid_no_patch(destChars, writeBytes))
                    GuestFault_nid_no_patch(caller);
            } else {
                const std::uint64_t copyLen = std::max<std::uint64_t>(currentLen, bufImpl.length);
                if (copyLen > 0)
                    RequireReadableGuest(bufImpl.data, static_cast<std::size_t>(copyLen) * elemSize, caller);
                bufferImplWrite.emplace(raw.buffer, sizeof(NKWebKit::WtfAbi::StringImpl));
                if (!bufferImplWrite->Open() || !GuestWritable_nid_no_patch(raw.buffer, sizeof(NKWebKit::WtfAbi::StringImpl)))
                    GuestFault_nid_no_patch(caller);
            }
        }
    }
    _ZN3WTF10TextStreamlsERKNS_6StringE(destination, formatted);
}

int ClampToPositiveInteger(double value) {
    if (!(value > 0.0))
        return 0;
    if (value >= static_cast<double>(std::numeric_limits<int>::max()))
        return std::numeric_limits<int>::max();
    return static_cast<int>(value);
}

void DumpLegacyLengthNumber(NKWebKit::WtfAbi::TextStream& stream, const LegacyLength& length) {
    if (length.m_isFloat)
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, length.m_floatValue);
    else
        _ZN3WTF10TextStreamlsEi(&stream, length.m_intValue);
}

void DumpLegacyLength(NKWebKit::WtfAbi::TextStream& stream, const LegacyLength& length) {
    switch (length.m_type) {
    case LegacyLengthType::Auto:
        _ZN3WTF10TextStreamlsEPKc(&stream, "auto");
        break;
    case LegacyLengthType::Undefined:
        _ZN3WTF10TextStreamlsEPKc(&stream, "undefined");
        break;
    case LegacyLengthType::Fixed:
        DumpLegacyLengthNumber(stream, length);
        _ZN3WTF10TextStreamlsEPKc(&stream, "px");
        break;
    case LegacyLengthType::Relative:
        _ZN3WTF10TextStreamlsEPKc(&stream, "relative ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::Intrinsic:
        _ZN3WTF10TextStreamlsEPKc(&stream, "intrinsic ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::MinIntrinsic:
        _ZN3WTF10TextStreamlsEPKc(&stream, "min-intrinsic ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::MinContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "min-content ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::MaxContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "max-content ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::FillAvailable:
        _ZN3WTF10TextStreamlsEPKc(&stream, "fill-available ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::FitContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "fit-content ");
        DumpLegacyLengthNumber(stream, length);
        break;
    case LegacyLengthType::Percent:
        DumpLegacyLengthNumber(stream, length);
        _ZN3WTF10TextStreamlsEPKc(&stream, "%");
        break;
    case LegacyLengthType::Calculated:
        NotImplemented_nid_no_patch(__func__);
    default:
        GuestFault_nid_no_patch(__func__);
    }
    if (length.m_hasQuirk)
        _ZN3WTF10TextStreamlsEPKc(&stream, " has-quirk");
}

struct OperationVtable {
    void (APS5_VABI* completeDestructor)(WebCore::PerspectiveTransformOperation*);
    void (APS5_VABI* deletingDestructor)(WebCore::PerspectiveTransformOperation*);
    WebCore::LegacyTransformOperation** (APS5_VABI* clone)(WebCore::LegacyTransformOperation**, const WebCore::PerspectiveTransformOperation*);
    bool (APS5_VABI* equals)(const WebCore::PerspectiveTransformOperation*, const WebCore::LegacyTransformOperation&);
    bool (APS5_VABI* isIdentity)(const WebCore::PerspectiveTransformOperation*);
    bool (APS5_VABI* apply)(const WebCore::PerspectiveTransformOperation*, WebCore::TransformationMatrix&, const WebCore::FloatSize&);
    WebCore::LegacyTransformOperation** (APS5_VABI* blend)(WebCore::LegacyTransformOperation**, WebCore::PerspectiveTransformOperation*, const WebCore::LegacyTransformOperation*, double, bool);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const WebCore::PerspectiveTransformOperation*);
    bool (APS5_VABI* isRepresentableIn2D)(const WebCore::PerspectiveTransformOperation*);
    void (APS5_VABI* dump)(const WebCore::PerspectiveTransformOperation*, NKWebKit::WtfAbi::TextStream&);
};

struct OperationVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    OperationVtable dispatch;
};

const OperationVtableStorage PerspectiveVtable = {
    0,
    nullptr,
    {
        &_ZN7WebCore29PerspectiveTransformOperationD1Ev,
        &_ZN7WebCore29PerspectiveTransformOperationD0Ev,
        &_ZNK7WebCore29PerspectiveTransformOperation5cloneEv,
        &_ZNK7WebCore29PerspectiveTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore29PerspectiveTransformOperation10isIdentityEv,
        &_ZNK7WebCore29PerspectiveTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore29PerspectiveTransformOperation5blendEPKNS_18TransformOperationEdb,
        &_ZNK7WebCore29PerspectiveTransformOperation27isAffectedByTransformOriginEv,
        &_ZNK7WebCore29PerspectiveTransformOperation19isRepresentableIn2DEv,
        &_ZNK7WebCore29PerspectiveTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

void ConstructHost(WebCore::PerspectiveTransformOperation* self, const LegacyLength& length) {
    std::memset(self, 0, sizeof(*self));
    self->m_base.m_vptr = const_cast<OperationVtable*>(&PerspectiveVtable.dispatch);
    self->m_base.m_refCount = 1;
    self->m_base.m_type = PerspectiveOperationType;
    self->m_p = length;
}

WebCore::PerspectiveTransformOperation* Allocate(const LegacyLength& length) {
    if (length.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    auto* operation = static_cast<WebCore::PerspectiveTransformOperation*>(_ZN3WTF10fastMallocEm(sizeof(WebCore::PerspectiveTransformOperation)));
    ConstructHost(operation, length);
    return operation;
}

void Destroy(WebCore::PerspectiveTransformOperation* self) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null this");
    const auto local = ReadGuestValue(self, __func__);
    if (local.m_p.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
}

}  // namespace

extern "C" {

WebCore::PerspectiveTransformOperation** APS5_VABI _ZN7WebCore29PerspectiveTransformOperation6createERKNS_6LengthE(
    WebCore::PerspectiveTransformOperation** result, const LegacyLength* p) {
    if (!result) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::create: null result");
    if (!p) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null length");
    const LegacyLength length = ReadGuestValue(p, __func__);
    if (length.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    WebCore::PerspectiveTransformOperation* previous = nullptr;
    const bool canRestore = TrySnapshotGuestValue(result, previous);
    RequireWritableGuestValue(result, __func__);
    WebCore::PerspectiveTransformOperation* created = Allocate(length);
    FastMallocGuard createdGuard{created};
    if (!TryPublishGuestValue(result, created, previous, canRestore))
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest value");
    createdGuard.ptr = nullptr;
    return result;
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationC1ERKNS_6LengthE(WebCore::PerspectiveTransformOperation* self,
                                                                        const LegacyLength* p) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null this");
    if (!p) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null length");
    const LegacyLength length = ReadGuestValue(p, __func__);
    if (length.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    WebCore::PerspectiveTransformOperation previous{};
    const bool canRestore = TrySnapshotGuestValue(self, previous);
    RequireWritableGuestValue(self, __func__);
    WebCore::PerspectiveTransformOperation constructed{};
    ConstructHost(&constructed, length);
    if (!TryPublishGuestValue(self, constructed, previous, canRestore))
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest value");
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationC2ERKNS_6LengthE(WebCore::PerspectiveTransformOperation* self,
                                                                        const LegacyLength* p) {
    _ZN7WebCore29PerspectiveTransformOperationC1ERKNS_6LengthE(self, p);
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationD1Ev(WebCore::PerspectiveTransformOperation* self) {
    Destroy(self);
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationD2Ev(WebCore::PerspectiveTransformOperation* self) {
    Destroy(self);
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationD0Ev(WebCore::PerspectiveTransformOperation* self) {
    Destroy(self);
    _ZN3WTF8fastFreeEPv(self);
}

WebCore::LegacyTransformOperation** APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation5cloneEv(
    WebCore::LegacyTransformOperation** result, const WebCore::PerspectiveTransformOperation* self) {
    if (!result) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::clone: null result");
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::clone: null this");
    const auto local = ReadGuestValue(self, __func__);
    if (local.m_p.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    WebCore::LegacyTransformOperation* previous = nullptr;
    const bool canRestore = TrySnapshotGuestValue(result, previous);
    RequireWritableGuestValue(result, __func__);
    WebCore::PerspectiveTransformOperation* copy = Allocate(local.m_p);
    FastMallocGuard copyGuard{copy};
    WebCore::LegacyTransformOperation* value = &copy->m_base;
    if (!TryPublishGuestValue(result, value, previous, canRestore))
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest value");
    copyGuard.ptr = nullptr;
    return result;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation10isIdentityEv(const WebCore::PerspectiveTransformOperation* self) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::isIdentity: null this");
    const auto local = ReadGuestValue(self, __func__);
    return !PerspectiveValue(local.m_p);
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation27isAffectedByTransformOriginEv(
    const WebCore::PerspectiveTransformOperation* self) {
    return !_ZNK7WebCore29PerspectiveTransformOperation10isIdentityEv(self);
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation19isRepresentableIn2DEv(const WebCore::PerspectiveTransformOperation*) {
    return false;
}

WebCore::LegacyLength* APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation11perspectiveEv(
    WebCore::LegacyLength* result, const WebCore::PerspectiveTransformOperation* self) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::perspective: null this");
    const auto local = ReadGuestValue(self, __func__);
    if (local.m_p.m_type == LegacyLengthType::Calculated) NotImplemented_nid_no_patch(__func__);
    if (!result) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::perspective: null result");
    WebCore::LegacyLength previous{};
    const bool canRestore = TrySnapshotGuestValue(result, previous);
    RequireWritableGuestValue(result, __func__);
    if (!TryPublishGuestValue(result, local.m_p, previous, canRestore))
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest value");
    return result;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
    const WebCore::PerspectiveTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& size) {
    (void)size;
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::apply: null this");
    const auto local = ReadGuestValue(self, __func__);
    const float perspective = PerspectiveValue(local.m_p);
    WebCore::TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    const WebCore::TransformationMatrix previousTransform = localTransform;
    RequireWritableGuestValue(&transform, __func__);
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&localTransform, perspective);
    if (!TryPublishGuestValue(&transform, localTransform, previousTransform, true))
        throw std::invalid_argument(std::string(__func__) + ": unwritable guest value");
    return false;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperationeqERKNS_18TransformOperationE(
    const WebCore::PerspectiveTransformOperation* self, const WebCore::LegacyTransformOperation& other) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::operator==: null this");
    const auto local = ReadGuestValue(self, __func__);
    const auto otherBase = ReadGuestValue(&other, __func__);
    if (otherBase.m_type != local.m_base.m_type) return false;
    const auto otherPerspective = ReadGuestValue(reinterpret_cast<const WebCore::PerspectiveTransformOperation*>(&other), __func__);
    const LegacyLength& left = local.m_p;
    const LegacyLength& right = otherPerspective.m_p;
    if (left.m_type != right.m_type || left.m_hasQuirk != right.m_hasQuirk) return false;
    if (left.m_type == LegacyLengthType::Undefined) return true;
    if (left.m_type == LegacyLengthType::Calculated) NotImplemented_nid_no_patch(__func__);
    return LengthValue(left) == LengthValue(right);
}

WebCore::LegacyTransformOperation** APS5_VABI _ZN7WebCore29PerspectiveTransformOperation5blendEPKNS_18TransformOperationEdb(
    WebCore::LegacyTransformOperation** result,
    WebCore::PerspectiveTransformOperation* self,
    const WebCore::LegacyTransformOperation* from,
    double progress,
    bool blendToIdentity) {
    RequireWritableGuest(result, sizeof(*result), __func__);
    const auto local = ReadGuest(self, __func__);
    std::optional<WebCore::PerspectiveTransformOperation> fromOp;
    if (from) {
        const auto fromHeader = ReadGuest(from, __func__);
        if (fromHeader.m_type != local.m_base.m_type) {
            auto* selfBase = reinterpret_cast<WebCore::LegacyTransformOperation*>(self);
            return PublishRetainedGuestResult(result, selfBase, __func__);
        }
        fromOp = ReadGuest(reinterpret_cast<const WebCore::PerspectiveTransformOperation*>(from), __func__);
    }

    const double selfP = PerspectiveValue(local.m_p);
    const double fromP = blendToIdentity ? selfP : (fromOp ? PerspectiveValue(fromOp->m_p) : 0.0);
    const double toP = blendToIdentity ? 0.0 : selfP;

    const double fromPz = fromP != 0.0 ? -1.0 / fromP : 0.0;
    const double toPz = toP != 0.0 ? -1.0 / toP : 0.0;
    const double blendedPz = fromPz + (toPz - fromPz) * progress;

    LegacyLength blendedLength{};
    blendedLength.m_type = LegacyLengthType::Fixed;
    blendedLength.m_isFloat = false;
    blendedLength.m_hasQuirk = false;
    if (progress == 0.0) {
        blendedLength.m_intValue = ClampToPositiveInteger(fromP);
    } else if (progress == 1.0) {
        blendedLength.m_intValue = ClampToPositiveInteger(toP);
    } else if (blendedPz != 0.0) {
        blendedLength.m_intValue = ClampToPositiveInteger(-1.0 / blendedPz);
    } else {
        blendedLength.m_intValue = 0;
    }

    auto* created = Allocate(blendedLength);
    FastMallocGuard alloc{created};
    WebCore::LegacyTransformOperation* out = &created->m_base;
    WriteGuest(result, out, __func__);
    alloc.ptr = nullptr;
    return result;
}

void APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation4dumpERN3WTF10TextStreamE(
    const WebCore::PerspectiveTransformOperation* self,
    NKWebKit::WtfAbi::TextStream& ts) {
    const auto local = ReadGuest(self, __func__);
    if (local.m_p.m_type == LegacyLengthType::Calculated)
        NotImplemented_nid_no_patch(__func__);
    if (static_cast<std::uint8_t>(local.m_p.m_type) > static_cast<std::uint8_t>(LegacyLengthType::Undefined))
        GuestFault_nid_no_patch(__func__);
    NKWebKit::WtfAbi::TextStream staged{};
    staged.text.shouldCrashOnOverflow = true;
    staged.multiLineMode = false;
    _ZN3WTF10TextStreamlsEPKc(&staged, "perspective(");
    DumpLegacyLength(staged, local.m_p);
    _ZN3WTF10TextStreamlsEPKc(&staged, ")");
    const NKWebKit::WtfAbi::String formatted = _ZN3WTF10TextStream7releaseEv(&staged);
    AppendStagedStringToGuestStream(&ts, formatted, __func__);
}

}
