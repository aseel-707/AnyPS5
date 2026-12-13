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

#include <cerrno>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>

namespace {

using WebCore::LegacyLength;
using WebCore::LegacyLengthType;

float LengthValue(const LegacyLength& length) {
    return length.m_isFloat ? length.m_floatValue : static_cast<float>(length.m_intValue);
}

float PerspectiveValue(const WebCore::PerspectiveTransformOperation* self) {
    const LegacyLength& length = self->m_p;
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

constexpr std::uint32_t PerspectiveOperationType = 19;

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
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(TValue)))
        GuestFault_nid_no_patch(caller);
}

void RequireWritableGuest(void* destination, std::size_t size, const char* caller) {
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite hostWrite(destination, size);
    if (!hostWrite.Open() || !GuestWritable_nid_no_patch(destination, size))
        GuestFault_nid_no_patch(caller);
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

struct UnpublishedRefGuard {
    WebCore::LegacyTransformOperation* op{nullptr};

    ~UnpublishedRefGuard() {
        if (!op)
            return;
        try {
            ErrnoGuard guard;
            auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
                reinterpret_cast<unsigned char*>(op) + offsetof(WebCore::LegacyTransformOperation, m_refCount));
            std::uint32_t current = 0;
            if (GuestCopyIn_nid_no_patch(&current, refCountPtr, sizeof(current)) && current > 1) {
                const std::uint32_t restored = current - 1;
                static_cast<void>(GuestCopyOut_nid_no_patch(refCountPtr, &restored, sizeof(restored)));
            }
        } catch (...) {
        }
    }
};

void RetainGuestOperation(WebCore::LegacyTransformOperation* self, const char* caller) {
    if (!self)
        GuestFault_nid_no_patch(caller);
    auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(self) + offsetof(WebCore::LegacyTransformOperation, m_refCount));
    const std::uint32_t current = ReadGuest(refCountPtr, caller);
    WriteGuest(refCountPtr, current + 1, caller);
}

void AppendStagedStringToGuestStream(
    NKWebKit::WtfAbi::TextStream* destination,
    const NKWebKit::WtfAbi::String& formatted,
    const char* caller) {
    if (!destination)
        GuestFault_nid_no_patch(caller);
    ErrnoGuard guard;
    const GuestArena::HostWrite hostWrite(destination, sizeof(NKWebKit::WtfAbi::TextStream));
    if (!hostWrite.Open() || !GuestWritable_nid_no_patch(destination, sizeof(NKWebKit::WtfAbi::TextStream)))
        GuestFault_nid_no_patch(caller);
    _ZN3WTF10TextStreamlsERKNS_6StringE(destination, formatted);
}

int ClampToPositiveInteger(double value) {
    if (!(value > 0.0))
        return 0;
    if (value >= static_cast<double>(std::numeric_limits<int>::max()))
        return std::numeric_limits<int>::max();
    return static_cast<int>(value);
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
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        _ZN3WTF10TextStreamlsEPKc(&stream, "px");
        break;
    case LegacyLengthType::Relative:
        _ZN3WTF10TextStreamlsEPKc(&stream, "relative ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::Intrinsic:
        _ZN3WTF10TextStreamlsEPKc(&stream, "intrinsic ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::MinIntrinsic:
        _ZN3WTF10TextStreamlsEPKc(&stream, "min-intrinsic ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::MinContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "min-content ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::MaxContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "max-content ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::FillAvailable:
        _ZN3WTF10TextStreamlsEPKc(&stream, "fill-available ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::FitContent:
        _ZN3WTF10TextStreamlsEPKc(&stream, "fit-content ");
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
        break;
    case LegacyLengthType::Percent:
        NKWebKit::WtfAbi::AppendRespectingIntegers(stream, LengthValue(length));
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

void Construct(WebCore::PerspectiveTransformOperation* self, const LegacyLength* p) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null this");
    if (!p) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null length");
    if (p->m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    const LegacyLength length = *p;
    std::memset(self, 0, sizeof(*self));
    self->m_base.m_vptr = const_cast<OperationVtable*>(&PerspectiveVtable.dispatch);
    self->m_base.m_refCount = 1;
    self->m_base.m_type = PerspectiveOperationType;
    self->m_p = length;
}

WebCore::PerspectiveTransformOperation* Allocate(const LegacyLength* p) {
    if (!p) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null length");
    if (p->m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
    auto* operation = static_cast<WebCore::PerspectiveTransformOperation*>(_ZN3WTF10fastMallocEm(sizeof(WebCore::PerspectiveTransformOperation)));
    Construct(operation, p);
    return operation;
}

void Destroy(WebCore::PerspectiveTransformOperation* self) {
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation: null this");
    if (self->m_p.m_type == LegacyLengthType::Calculated) throw std::invalid_argument("calculated WebCore length");
}

}

extern "C" {

WebCore::PerspectiveTransformOperation** APS5_VABI _ZN7WebCore29PerspectiveTransformOperation6createERKNS_6LengthE(WebCore::PerspectiveTransformOperation** result, const LegacyLength* p) {
    if (!result) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::create: null result");
    *result = Allocate(p);
    return result;
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationC1ERKNS_6LengthE(WebCore::PerspectiveTransformOperation* self, const LegacyLength* p) {
    Construct(self, p);
}

void APS5_VABI _ZN7WebCore29PerspectiveTransformOperationC2ERKNS_6LengthE(WebCore::PerspectiveTransformOperation* self, const LegacyLength* p) {
    Construct(self, p);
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

WebCore::LegacyTransformOperation** APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation5cloneEv(WebCore::LegacyTransformOperation** result, const WebCore::PerspectiveTransformOperation* self) {
    if (!result) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::clone: null result");
    if (!self) throw std::invalid_argument("WebCore::PerspectiveTransformOperation::clone: null this");
    *result = &Allocate(&self->m_p)->m_base;
    return result;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation10isIdentityEv(const WebCore::PerspectiveTransformOperation* self) {
    return !PerspectiveValue(self);
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation27isAffectedByTransformOriginEv(const WebCore::PerspectiveTransformOperation* self) {
    return !_ZNK7WebCore29PerspectiveTransformOperation10isIdentityEv(self);
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation19isRepresentableIn2DEv(const WebCore::PerspectiveTransformOperation*) {
    return false;
}

LegacyLength* APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation11perspectiveEv(LegacyLength* result, const WebCore::PerspectiveTransformOperation* self) {
    if (self->m_p.m_type == LegacyLengthType::Calculated) NotImplemented_nid_no_patch(__func__);
    *result = self->m_p;
    return result;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::PerspectiveTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize&) {
    _ZN7WebCore20TransformationMatrix16applyPerspectiveEd(&transform, PerspectiveValue(self));
    return false;
}

bool APS5_VABI _ZNK7WebCore29PerspectiveTransformOperationeqERKNS_18TransformOperationE(const WebCore::PerspectiveTransformOperation* self, const WebCore::LegacyTransformOperation& other) {
    if (other.m_type != self->m_base.m_type) return false;
    const LegacyLength& left = self->m_p;
    const LegacyLength& right = reinterpret_cast<const WebCore::PerspectiveTransformOperation&>(other).m_p;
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
            RetainGuestOperation(selfBase, __func__);
            UnpublishedRefGuard retained{selfBase};
            WriteGuest(result, selfBase, __func__);
            retained.op = nullptr;
            return result;
        }
        fromOp = ReadGuest(reinterpret_cast<const WebCore::PerspectiveTransformOperation*>(from), __func__);
    }

    const double selfP = PerspectiveValue(&local);
    const double fromP = blendToIdentity ? selfP : (fromOp ? PerspectiveValue(&*fromOp) : 0.0);
    const double toP = blendToIdentity ? 0.0 : selfP;

    const double fromPz = fromP != 0.0 ? -1.0 / fromP : 0.0;
    const double toPz = toP != 0.0 ? -1.0 / toP : 0.0;
    const double blendedPz = fromPz + (toPz - fromPz) * progress;

    LegacyLength blendedLength{};
    blendedLength.m_type = LegacyLengthType::Fixed;
    blendedLength.m_isFloat = false;
    blendedLength.m_hasQuirk = false;
    if (blendedPz != 0.0) {
        blendedLength.m_intValue = ClampToPositiveInteger(-1.0 / blendedPz);
    } else {
        blendedLength.m_intValue = 0;
    }

    auto* created = Allocate(&blendedLength);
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
    staged.text.is8Bit = true;
    staged.multiLineMode = false;
    _ZN3WTF10TextStreamlsEPKc(&staged, "perspective(");
    DumpLegacyLength(staged, local.m_p);
    _ZN3WTF10TextStreamlsEPKc(&staged, ")");
    const NKWebKit::WtfAbi::String formatted = _ZN3WTF10TextStream7releaseEv(&staged);
    AppendStagedStringToGuestStream(&ts, formatted, __func__);
}

}
