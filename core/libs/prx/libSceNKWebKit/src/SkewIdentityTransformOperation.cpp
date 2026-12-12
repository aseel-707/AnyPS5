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
 * You should have received a copy of the GNU Library General Public
 * License along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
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
 * You should have received a copy of the GNU Library General Public
 * License along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 */
/*
 * Derived from Source/WebCore/platform/graphics/transforms/SkewTransformOperation.h@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/SkewTransformOperation.cpp@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/IdentityTransformOperation.h@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/IdentityTransformOperation.cpp@c55364d53f971f63a709976f168d932d558b8909
 */

#include "prx/libSceNKWebKit/include/SkewIdentityTransformOperationExports.hpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>

namespace {

using NKWebKit::WtfAbi::TextStream;
using WebCore::IdentityTransformOperation;
using WebCore::LegacyTransformOperation;
using WebCore::SkewTransformOperation;
using WebCore::TransformOperationOwnedRef;

constexpr std::uint32_t kOperationSkewX = 9;
constexpr std::uint32_t kOperationSkewY = 10;
constexpr std::uint32_t kOperationSkew = 11;
constexpr std::uint32_t kOperationIdentity = 20;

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

void RetainGuestOperation(LegacyTransformOperation* self, const char* caller) {
    auto header = ReadGuest(self, caller);
    ++header.m_refCount;
    WriteGuest(self, header, caller);
}

bool IsSkewOperationType(std::uint32_t type) {
    return type == kOperationSkewX || type == kOperationSkewY || type == kOperationSkew;
}

double BlendDouble(double from, double to, double progress) {
    return from + (to - from) * progress;
}

const char* OperationTypeName(std::uint32_t type) {
    switch (type) {
    case 0: return "scaleX";
    case 1: return "scaleY";
    case 2: return "scale";
    case 3: return "translateX";
    case 4: return "translateY";
    case 5: return "translate";
    case 6: return "rotateX";
    case 7: return "rotateY";
    case 8: return "rotate";
    case 9: return "skewX";
    case 10: return "skewY";
    case 11: return "skew";
    case 12: return "matrix";
    case 13: return "scaleZ";
    case 14: return "scale3d";
    case 15: return "translateZ";
    case 16: return "translate3d";
    case 17: return "rotate3d";
    case 18: return "matrix3d";
    case 19: return "perspective";
    case 20: return "identity";
    case 21: return "none";
    default: return nullptr;
    }
}

bool APS5_VABI ReturnTrue2D(const LegacyTransformOperation*) {
    return true;
}

bool APS5_VABI ReturnFalseOrigin(const LegacyTransformOperation*) {
    return false;
}

struct SkewVtable {
    void (APS5_VABI* completeDestructor)(SkewTransformOperation*);
    void (APS5_VABI* deletingDestructor)(SkewTransformOperation*);
    TransformOperationOwnedRef<LegacyTransformOperation> (APS5_VABI* clone)(const SkewTransformOperation*);
    bool (APS5_VABI* equals)(const SkewTransformOperation*, const LegacyTransformOperation&);
    bool (APS5_VABI* isIdentity)(const SkewTransformOperation*);
    bool (APS5_VABI* apply)(const SkewTransformOperation*, WebCore::TransformationMatrix&, const WebCore::FloatSize&);
    TransformOperationOwnedRef<LegacyTransformOperation> (APS5_VABI* blend)(SkewTransformOperation*, const LegacyTransformOperation*, double, bool);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const SkewTransformOperation*);
    bool (APS5_VABI* isRepresentableIn2D)(const LegacyTransformOperation*);
    void (APS5_VABI* dump)(const SkewTransformOperation*, TextStream&);
};

struct SkewVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    SkewVtable dispatch;
};

const SkewVtableStorage kSkewVtable = {
    0,
    nullptr,
    {
        &_ZN7WebCore22SkewTransformOperationD1Ev,
        &_ZN7WebCore22SkewTransformOperationD0Ev,
        &_ZNK7WebCore22SkewTransformOperation5cloneEv,
        &_ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore22SkewTransformOperation10isIdentityEv,
        &_ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb,
        &_ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv,
        &ReturnTrue2D,
        &_ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

struct IdentityVtable {
    void (APS5_VABI* completeDestructor)(IdentityTransformOperation*);
    void (APS5_VABI* deletingDestructor)(IdentityTransformOperation*);
    TransformOperationOwnedRef<LegacyTransformOperation> (APS5_VABI* clone)(const IdentityTransformOperation*);
    bool (APS5_VABI* equals)(const IdentityTransformOperation*, const LegacyTransformOperation&);
    bool (APS5_VABI* isIdentity)(const IdentityTransformOperation*);
    bool (APS5_VABI* apply)(const IdentityTransformOperation*, WebCore::TransformationMatrix&, const WebCore::FloatSize&);
    TransformOperationOwnedRef<LegacyTransformOperation> (APS5_VABI* blend)(IdentityTransformOperation*, const LegacyTransformOperation*, double, bool);
    bool (APS5_VABI* isAffectedByTransformOrigin)(const LegacyTransformOperation*);
    bool (APS5_VABI* isRepresentableIn2D)(const LegacyTransformOperation*);
    void (APS5_VABI* dump)(const IdentityTransformOperation*, TextStream&);
};

struct IdentityVtableStorage {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    IdentityVtable dispatch;
};

const IdentityVtableStorage kIdentityVtable = {
    0,
    nullptr,
    {
        &_ZN7WebCore26IdentityTransformOperationD1Ev,
        &_ZN7WebCore26IdentityTransformOperationD0Ev,
        &_ZNK7WebCore26IdentityTransformOperation5cloneEv,
        &_ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE,
        &_ZNK7WebCore26IdentityTransformOperation10isIdentityEv,
        &_ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE,
        &_ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb,
        &ReturnFalseOrigin,
        &ReturnTrue2D,
        &_ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE,
    },
};

} // namespace

extern "C" {

TransformOperationOwnedRef<SkewTransformOperation> APS5_VABI _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(
    double angleX, double angleY, std::uint32_t type) {
    if (!IsSkewOperationType(type))
        GuestFault_nid_no_patch(__func__);
    void* mem = _ZN3WTF10fastMallocEm(sizeof(SkewTransformOperation));
    FastMallocGuard alloc{mem};
    auto* object = static_cast<SkewTransformOperation*>(mem);
    _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(object, angleX, angleY, type);
    alloc.ptr = nullptr;
    return TransformOperationOwnedRef<SkewTransformOperation>(object);
}

void APS5_VABI _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(
    SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type) {
    if (!IsSkewOperationType(type))
        GuestFault_nid_no_patch(__func__);
    SkewTransformOperation constructed{};
    constructed.m_base.m_vptr = const_cast<SkewVtable*>(&kSkewVtable.dispatch);
    constructed.m_base.m_refCount = 1;
    constructed.m_base.m_type = type;
    constructed.m_angleX = angleX;
    constructed.m_angleY = angleY;
    WriteGuest(self, constructed, __func__);
}

void APS5_VABI _ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE(
    SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type) {
    _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(self, angleX, angleY, type);
}

void APS5_VABI _ZN7WebCore22SkewTransformOperationD2Ev(SkewTransformOperation* self) {
    static_cast<void>(ReadGuest(self, __func__));
}

void APS5_VABI _ZN7WebCore22SkewTransformOperationD1Ev(SkewTransformOperation* self) {
    _ZN7WebCore22SkewTransformOperationD2Ev(self);
}

void APS5_VABI _ZN7WebCore22SkewTransformOperationD0Ev(SkewTransformOperation* self) {
    _ZN7WebCore22SkewTransformOperationD1Ev(self);
    _ZN3WTF8fastFreeEPv(self);
}

double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleXEv(const SkewTransformOperation* self) {
    const auto local = ReadGuest(self, __func__);
    return local.m_angleX;
}

double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleYEv(const SkewTransformOperation* self) {
    const auto local = ReadGuest(self, __func__);
    return local.m_angleY;
}

bool APS5_VABI _ZNK7WebCore22SkewTransformOperation10isIdentityEv(const SkewTransformOperation* self) {
    const auto local = ReadGuest(self, __func__);
    return local.m_angleX == 0.0 && local.m_angleY == 0.0;
}

bool APS5_VABI _ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(const SkewTransformOperation* self) {
    const auto local = ReadGuest(self, __func__);
    return !(local.m_angleX == 0.0 && local.m_angleY == 0.0);
}

TransformOperationOwnedRef<LegacyTransformOperation> APS5_VABI _ZNK7WebCore22SkewTransformOperation5cloneEv(
    const SkewTransformOperation* self) {
    const auto local = ReadGuest(self, __func__);
    auto created = _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(
        local.m_angleX, local.m_angleY, local.m_base.m_type);
    return TransformOperationOwnedRef<LegacyTransformOperation>(&created.leakRef()->m_base);
}

bool APS5_VABI _ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(
    const SkewTransformOperation* self, const LegacyTransformOperation& other) {
    const auto local = ReadGuest(self, __func__);
    const auto otherHeader = ReadGuest(&other, __func__);
    if (local.m_base.m_type != otherHeader.m_type)
        return false;
    const auto otherSkew = ReadGuest(reinterpret_cast<const SkewTransformOperation*>(&other), __func__);
    return local.m_angleX == otherSkew.m_angleX && local.m_angleY == otherSkew.m_angleY;
}

bool APS5_VABI _ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
    const SkewTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize&) {
    const auto local = ReadGuest(self, __func__);
    auto localTransform = ReadGuest(&transform, __func__);
    RequireWritableGuest(&transform, sizeof(localTransform), __func__);
    _ZN7WebCore20TransformationMatrix4skewEdd(&localTransform, local.m_angleX, local.m_angleY);
    WriteGuest(&transform, localTransform, __func__);
    return false;
}

TransformOperationOwnedRef<LegacyTransformOperation> APS5_VABI _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(
    SkewTransformOperation* self, const LegacyTransformOperation* from, double progress, bool blendToIdentity) {
    const auto local = ReadGuest(self, __func__);
    SkewTransformOperation fromSkew{};
    bool hasFrom = false;
    if (from) {
        const auto fromHeader = ReadGuest(from, __func__);
        if (fromHeader.m_type != local.m_base.m_type) {
            auto* selfBase = reinterpret_cast<LegacyTransformOperation*>(self);
            RetainGuestOperation(selfBase, __func__);
            return TransformOperationOwnedRef<LegacyTransformOperation>(selfBase);
        }
        fromSkew = ReadGuest(reinterpret_cast<const SkewTransformOperation*>(from), __func__);
        hasFrom = true;
    }

    if (blendToIdentity) {
        auto created = _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(
            BlendDouble(local.m_angleX, 0.0, progress),
            BlendDouble(local.m_angleY, 0.0, progress),
            local.m_base.m_type);
        return TransformOperationOwnedRef<LegacyTransformOperation>(&created.leakRef()->m_base);
    }

    const double fromAngleX = hasFrom ? fromSkew.m_angleX : 0.0;
    const double fromAngleY = hasFrom ? fromSkew.m_angleY : 0.0;
    auto created = _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(
        BlendDouble(fromAngleX, local.m_angleX, progress),
        BlendDouble(fromAngleY, local.m_angleY, progress),
        local.m_base.m_type);
    return TransformOperationOwnedRef<LegacyTransformOperation>(&created.leakRef()->m_base);
}

void APS5_VABI _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(
    const SkewTransformOperation* self, TextStream& ts) {
    const auto local = ReadGuest(self, __func__);
    auto localStream = ReadGuest(&ts, __func__);
    RequireWritableGuest(&ts, sizeof(localStream), __func__);
    const char* name = OperationTypeName(local.m_base.m_type);
    if (!name)
        GuestFault_nid_no_patch(__func__);
    _ZN3WTF10TextStreamlsEPKc(&localStream, name);
    _ZN3WTF10TextStreamlsEPKc(&localStream, "(");
    NKWebKit::WtfAbi::AppendRespectingIntegers(localStream, local.m_angleX);
    _ZN3WTF10TextStreamlsEPKc(&localStream, "deg, ");
    NKWebKit::WtfAbi::AppendRespectingIntegers(localStream, local.m_angleY);
    _ZN3WTF10TextStreamlsEPKc(&localStream, "deg)");
    WriteGuest(&ts, localStream, __func__);
}

TransformOperationOwnedRef<IdentityTransformOperation> APS5_VABI _ZN7WebCore26IdentityTransformOperation6createEv() {
    void* mem = _ZN3WTF10fastMallocEm(sizeof(IdentityTransformOperation));
    FastMallocGuard alloc{mem};
    auto* object = static_cast<IdentityTransformOperation*>(mem);
    _ZN7WebCore26IdentityTransformOperationC1Ev(object);
    alloc.ptr = nullptr;
    return TransformOperationOwnedRef<IdentityTransformOperation>(object);
}

void APS5_VABI _ZN7WebCore26IdentityTransformOperationC1Ev(IdentityTransformOperation* self) {
    IdentityTransformOperation constructed{};
    constructed.m_base.m_vptr = const_cast<IdentityVtable*>(&kIdentityVtable.dispatch);
    constructed.m_base.m_refCount = 1;
    constructed.m_base.m_type = kOperationIdentity;
    WriteGuest(self, constructed, __func__);
}

void APS5_VABI _ZN7WebCore26IdentityTransformOperationC2Ev(IdentityTransformOperation* self) {
    _ZN7WebCore26IdentityTransformOperationC1Ev(self);
}

void APS5_VABI _ZN7WebCore26IdentityTransformOperationD2Ev(IdentityTransformOperation* self) {
    static_cast<void>(ReadGuest(self, __func__));
}

void APS5_VABI _ZN7WebCore26IdentityTransformOperationD1Ev(IdentityTransformOperation* self) {
    _ZN7WebCore26IdentityTransformOperationD2Ev(self);
}

void APS5_VABI _ZN7WebCore26IdentityTransformOperationD0Ev(IdentityTransformOperation* self) {
    _ZN7WebCore26IdentityTransformOperationD1Ev(self);
    _ZN3WTF8fastFreeEPv(self);
}

bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation10isIdentityEv(const IdentityTransformOperation* self) {
    static_cast<void>(ReadGuest(self, __func__));
    return true;
}

TransformOperationOwnedRef<LegacyTransformOperation> APS5_VABI _ZNK7WebCore26IdentityTransformOperation5cloneEv(
    const IdentityTransformOperation* self) {
    static_cast<void>(ReadGuest(self, __func__));
    auto created = _ZN7WebCore26IdentityTransformOperation6createEv();
    return TransformOperationOwnedRef<LegacyTransformOperation>(&created.leakRef()->m_base);
}

bool APS5_VABI _ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(
    const IdentityTransformOperation* self, const LegacyTransformOperation& other) {
    const auto local = ReadGuest(self, __func__);
    const auto otherHeader = ReadGuest(&other, __func__);
    return local.m_base.m_type == otherHeader.m_type;
}

bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(
    const IdentityTransformOperation* self, WebCore::TransformationMatrix&, const WebCore::FloatSize&) {
    static_cast<void>(ReadGuest(self, __func__));
    return false;
}

TransformOperationOwnedRef<LegacyTransformOperation> APS5_VABI _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(
    IdentityTransformOperation* self, const LegacyTransformOperation*, double, bool) {
    auto* selfBase = reinterpret_cast<LegacyTransformOperation*>(self);
    RetainGuestOperation(selfBase, __func__);
    return TransformOperationOwnedRef<LegacyTransformOperation>(selfBase);
}

void APS5_VABI _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(
    const IdentityTransformOperation* self, TextStream& ts) {
    const auto local = ReadGuest(self, __func__);
    auto localStream = ReadGuest(&ts, __func__);
    RequireWritableGuest(&ts, sizeof(localStream), __func__);
    const char* name = OperationTypeName(local.m_base.m_type);
    if (!name)
        GuestFault_nid_no_patch(__func__);
    _ZN3WTF10TextStreamlsEPKc(&localStream, name);
    WriteGuest(&ts, localStream, __func__);
}

}
