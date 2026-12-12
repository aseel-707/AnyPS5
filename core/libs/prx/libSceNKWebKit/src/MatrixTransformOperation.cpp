/*
 * Copyright (C) 2000 Lars Knoll (knoll@kde.org)
 *           (C) 2000 Antti Koivisto (koivisto@kde.org)
 *           (C) 2000 Dirk Mueller (mueller@kde.org)
 * Copyright (C) 2003, 2005-2008, 2016 Apple Inc. All rights reserved.
 * Copyright (C) 2006 Graham Dennis (graham.dennis@gmail.com)
 * Copyright (C) 2009 Apple Inc. All rights reserved.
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
 *
 * Derived from Source/WebCore/platform/graphics/transforms/MatrixTransformOperation.h@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/MatrixTransformOperation.cpp@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/Matrix3DTransformOperation.h@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/platform/graphics/transforms/TransformationMatrix.cpp@c55364d53f971f63a709976f168d932d558b8909
 */
/*
 * Copyright (C) 2016 Apple Inc.  All rights reserved.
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
 * Derived from Source/WebCore/platform/graphics/transforms/Matrix3DTransformOperation.cpp@c55364d53f971f63a709976f168d932d558b8909
 */

#include "prx/libSceNKWebKit/include/MatrixTransformOperationExports.hpp"

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/WebCoreDumpExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

namespace {

using NKWebKit::WtfAbi::TextStream;
using WebCore::Matrix3DTransformOperation;
using WebCore::MatrixTransformOperation;
using WebCore::MatrixTransformOperationRef;
using WebCore::TransformationMatrix;
using WebCore::TransformOperation;

static_assert(std::is_trivially_copyable_v<TransformOperation>);
static_assert(std::is_trivially_copyable_v<MatrixTransformOperation>);
static_assert(std::is_trivially_copyable_v<Matrix3DTransformOperation>);
static_assert(std::is_trivially_copyable_v<TransformationMatrix>);

constexpr std::uint8_t kNumberRespectingIntegers = 1u << 1;
constexpr double kPi = 3.14159265358979323846;
constexpr double kSmallNumber = 1.0e-8;

template<typename T>
T ReadGuestValue(const T* pointer, const char* function) {
    if (!pointer)
        GuestFault_nid_no_patch(function);
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T)))
        GuestFault_nid_no_patch(function);
    return value;
}

void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!pointer)
        GuestFault_nid_no_patch(function);
    if (!size)
        return;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(pointer, size);
        ok = guard.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok)
        GuestFault_nid_no_patch(function);
}

template<typename T>
void WriteGuestValue(T* pointer, const T& value, const char* function) {
    RequireWritableGuestBytes(pointer, sizeof(T), function);
    if (!GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T)))
        GuestFault_nid_no_patch(function);
}

void IncrementGuestRefCount(void* object, const char* function) {
    if (!object)
        GuestFault_nid_no_patch(function);
    auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(object) + offsetof(TransformOperation, m_refCount));
    const std::uint32_t previous = ReadGuestValue(refCountPtr, function);
    const std::uint32_t next = previous + 1;
    WriteGuestValue(refCountPtr, next, function);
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

    double scaleX = std::sqrt(row0x * row0x + row0y * row0y);
    double scaleY = std::sqrt(row1x * row1x + row1y * row1y);
    if (scaleX == 0.0 || scaleY == 0.0)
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
    return true;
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

    if (std::fabs(fromDecomp.angle - toDecomp.angle) > kPi) {
        if (fromDecomp.angle > toDecomp.angle)
            fromDecomp.angle -= 2.0 * kPi;
        else
            toDecomp.angle -= 2.0 * kPi;
    }

    Decomposed2 blended;
    blended.scaleX = fromDecomp.scaleX + (toDecomp.scaleX - fromDecomp.scaleX) * progress;
    blended.scaleY = fromDecomp.scaleY + (toDecomp.scaleY - fromDecomp.scaleY) * progress;
    blended.translateX = fromDecomp.translateX + (toDecomp.translateX - fromDecomp.translateX) * progress;
    blended.translateY = fromDecomp.translateY + (toDecomp.translateY - fromDecomp.translateY) * progress;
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
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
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
        for (int j = 0; j < 4; ++j)
            local.m_matrix[i][j] /= w;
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
    if (result.scaleX == 0.0)
        return false;
    row[0] = {row[0].x / result.scaleX, row[0].y / result.scaleX, row[0].z / result.scaleX};

    result.skewXY = Vec3Dot(row[0], row[1]);
    row[1] = Vec3Combine(row[1], row[0], 1.0, -result.skewXY);

    result.scaleY = Vec3Length(row[1]);
    if (result.scaleY == 0.0)
        return false;
    row[1] = {row[1].x / result.scaleY, row[1].y / result.scaleY, row[1].z / result.scaleY};
    result.skewXY /= result.scaleY;

    result.skewXZ = Vec3Dot(row[0], row[2]);
    row[2] = Vec3Combine(row[2], row[0], 1.0, -result.skewXZ);
    result.skewYZ = Vec3Dot(row[1], row[2]);
    row[2] = Vec3Combine(row[2], row[1], 1.0, -result.skewYZ);

    result.scaleZ = Vec3Length(row[2]);
    if (result.scaleZ == 0.0)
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
    return true;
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
    blended.scaleX = fromDecomp.scaleX + (toDecomp.scaleX - fromDecomp.scaleX) * progress;
    blended.scaleY = fromDecomp.scaleY + (toDecomp.scaleY - fromDecomp.scaleY) * progress;
    blended.scaleZ = fromDecomp.scaleZ + (toDecomp.scaleZ - fromDecomp.scaleZ) * progress;
    blended.skewXY = fromDecomp.skewXY + (toDecomp.skewXY - fromDecomp.skewXY) * progress;
    blended.skewXZ = fromDecomp.skewXZ + (toDecomp.skewXZ - fromDecomp.skewXZ) * progress;
    blended.skewYZ = fromDecomp.skewYZ + (toDecomp.skewYZ - fromDecomp.skewYZ) * progress;
    blended.translateX = fromDecomp.translateX + (toDecomp.translateX - fromDecomp.translateX) * progress;
    blended.translateY = fromDecomp.translateY + (toDecomp.translateY - fromDecomp.translateY) * progress;
    blended.translateZ = fromDecomp.translateZ + (toDecomp.translateZ - fromDecomp.translateZ) * progress;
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

TextStream& StreamText(TextStream& stream, const char* text) {
    return _ZN3WTF10TextStreamlsEPKc(&stream, text);
}

TextStream& StreamRespectingIntegers(TextStream& stream, double value, const char* function) {
    auto* const flagsPtr = reinterpret_cast<std::uint8_t*>(
        reinterpret_cast<unsigned char*>(&stream) + offsetof(TextStream, formattingFlags));
    const std::uint8_t previousFlags = ReadGuestValue(flagsPtr, function);
    const std::uint8_t updatedFlags = static_cast<std::uint8_t>(previousFlags | kNumberRespectingIntegers);
    WriteGuestValue(flagsPtr, updatedFlags, function);
    struct FlagsRestore {
        std::uint8_t* target;
        std::uint8_t flags;
        ~FlagsRestore() {
            try {
                static_cast<void>(GuestCopyOut_nid_no_patch(target, &flags, sizeof(flags)));
            } catch (...) {
            }
        }
    } restore{flagsPtr, previousFlags};
    return _ZN3WTF10TextStreamlsEd(&stream, value);
}

bool APS5_VABI MatrixIsRepresentableIn2D(const MatrixTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
    return true;
}

template<typename T>
struct OperationVtable {
    void (APS5_VABI* completeDestructor)(T*);
    void (APS5_VABI* deletingDestructor)(T*);
    MatrixTransformOperationRef<TransformOperation> (APS5_VABI* clone)(const T*);
    bool (APS5_VABI* equals)(const T*, const TransformOperation&);
    bool (APS5_VABI* isIdentity)(const T*);
    bool (APS5_VABI* apply)(const T*, TransformationMatrix&, const WebCore::FloatSize&);
    MatrixTransformOperationRef<TransformOperation> (APS5_VABI* blend)(T*, const TransformOperation*, double, bool);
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

void ConstructMatrix(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f, const char* function) {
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
}

void ConstructMatrix3D(Matrix3DTransformOperation* self, const TransformationMatrix& mat, const char* function) {
    Matrix3DTransformOperation constructed{};
    constructed.m_vptr = &Matrix3DVtableInstance.dispatch;
    constructed.m_refCount = 1;
    constructed.m_type = TransformOperation::Type::Matrix3D;
    constructed.m_matrix = mat;
    WriteGuestValue(self, constructed, function);
}

MatrixTransformOperation* AllocateMatrix(double a, double b, double c, double d, double e, double f, const char* function) {
    void* mem = _ZN3WTF10fastMallocEm(sizeof(MatrixTransformOperation));
    FastMallocGuard guard{mem};
    auto* object = static_cast<MatrixTransformOperation*>(mem);
    ConstructMatrix(object, a, b, c, d, e, f, function);
    guard.ptr = nullptr;
    return object;
}

Matrix3DTransformOperation* AllocateMatrix3D(const TransformationMatrix& mat, const char* function) {
    void* mem = _ZN3WTF10fastMallocEm(sizeof(Matrix3DTransformOperation));
    FastMallocGuard guard{mem};
    auto* object = static_cast<Matrix3DTransformOperation*>(mem);
    ConstructMatrix3D(object, mat, function);
    guard.ptr = nullptr;
    return object;
}

}  // namespace

extern "C" {

MatrixTransformOperationRef<MatrixTransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation6createEdddddd(double a, double b, double c, double d, double e, double f) {
    return MatrixTransformOperationRef<MatrixTransformOperation>{AllocateMatrix(a, b, c, d, e, f, __func__)};
}

MatrixTransformOperationRef<MatrixTransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(const TransformationMatrix& t) {
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    return MatrixTransformOperationRef<MatrixTransformOperation>{
        AllocateMatrix(local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], __func__)
    };
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1Edddddd(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f) {
    ConstructMatrix(self, a, b, c, d, e, f, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2Edddddd(MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f) {
    ConstructMatrix(self, a, b, c, d, e, f, __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(MatrixTransformOperation* self, const TransformationMatrix& t) {
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    ConstructMatrix(self, local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(MatrixTransformOperation* self, const TransformationMatrix& t) {
    const TransformationMatrix local = ReadGuestValue(&t, __func__);
    ConstructMatrix(self, local.m_matrix[0][0], local.m_matrix[0][1], local.m_matrix[1][0], local.m_matrix[1][1], local.m_matrix[3][0], local.m_matrix[3][1], __func__);
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD2Ev(MatrixTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD1Ev(MatrixTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore24MatrixTransformOperationD0Ev(MatrixTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
    _ZN3WTF8fastFreeEPv(self);
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(const MatrixTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return local.m_a == 1.0 && local.m_b == 0.0 && local.m_c == 0.0 && local.m_d == 1.0 && local.m_e == 0.0 && local.m_f == 0.0;
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(const MatrixTransformOperation* self) {
    return !_ZNK7WebCore24MatrixTransformOperation10isIdentityEv(self);
}

MatrixTransformOperationRef<TransformOperation> APS5_VABI _ZNK7WebCore24MatrixTransformOperation5cloneEv(const MatrixTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    auto* copy = AllocateMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f, __func__);
    return MatrixTransformOperationRef<TransformOperation>{reinterpret_cast<TransformOperation*>(copy)};
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(const MatrixTransformOperation* self, const TransformOperation& other) {
    const auto local = ReadGuestValue(self, __func__);
    const auto otherBase = ReadGuestValue(&other, __func__);
    if (local.m_type != static_cast<std::uint8_t>(otherBase.m_type))
        return false;
    const auto otherMatrix = ReadGuestValue(reinterpret_cast<const MatrixTransformOperation*>(&other), __func__);
    return local.m_a == otherMatrix.m_a && local.m_b == otherMatrix.m_b
        && local.m_c == otherMatrix.m_c && local.m_d == otherMatrix.m_d
        && local.m_e == otherMatrix.m_e && local.m_f == otherMatrix.m_f;
}

bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const MatrixTransformOperation* self, TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize) {
    const auto local = ReadGuestValue(self, __func__);
    static_cast<void>(ReadGuestValue(&borderBoxSize, __func__));
    TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    const TransformationMatrix opMatrix = Make2DMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f);
    _ZN7WebCore20TransformationMatrix8multiplyERKS0_(&localTransform, opMatrix);
    WriteGuestValue(&transform, localTransform, __func__);
    return false;
}

MatrixTransformOperationRef<TransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(MatrixTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    const auto local = ReadGuestValue(self, __func__);
    TransformationMatrix fromT;
    if (from) {
        const auto fromBase = ReadGuestValue(from, __func__);
        if (static_cast<std::uint8_t>(fromBase.m_type) != local.m_type) {
            IncrementGuestRefCount(self, __func__);
            return MatrixTransformOperationRef<TransformOperation>{reinterpret_cast<TransformOperation*>(self)};
        }
        const auto fromMatrix = ReadGuestValue(reinterpret_cast<const MatrixTransformOperation*>(from), __func__);
        fromT = Make2DMatrix(fromMatrix.m_a, fromMatrix.m_b, fromMatrix.m_c, fromMatrix.m_d, fromMatrix.m_e, fromMatrix.m_f);
    }

    TransformationMatrix toT = Make2DMatrix(local.m_a, local.m_b, local.m_c, local.m_d, local.m_e, local.m_f);
    if (blendToIdentity)
        std::swap(fromT, toT);

    BlendMatrices(toT, fromT, progress);
    auto* result = AllocateMatrix(toT.m_matrix[0][0], toT.m_matrix[0][1], toT.m_matrix[1][0], toT.m_matrix[1][1], toT.m_matrix[3][0], toT.m_matrix[3][1], __func__);
    return MatrixTransformOperationRef<TransformOperation>{reinterpret_cast<TransformOperation*>(result)};
}

void APS5_VABI _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(const MatrixTransformOperation* self, TextStream& stream) {
    const auto local = ReadGuestValue(self, __func__);
    static_cast<void>(ReadGuestValue(&stream, __func__));
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    StreamText(stream, "matrix(");
    StreamRespectingIntegers(stream, local.m_a, __func__);
    StreamText(stream, ", ");
    StreamRespectingIntegers(stream, local.m_b, __func__);
    StreamText(stream, ", ");
    StreamRespectingIntegers(stream, local.m_c, __func__);
    StreamText(stream, ", ");
    StreamRespectingIntegers(stream, local.m_d, __func__);
    StreamText(stream, ", ");
    StreamRespectingIntegers(stream, local.m_e, __func__);
    StreamText(stream, ", ");
    StreamRespectingIntegers(stream, local.m_f, __func__);
    StreamText(stream, ")");
}

MatrixTransformOperationRef<Matrix3DTransformOperation> APS5_VABI _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(const TransformationMatrix& mat) {
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    return MatrixTransformOperationRef<Matrix3DTransformOperation>{AllocateMatrix3D(local, __func__)};
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(Matrix3DTransformOperation* self, const TransformationMatrix& mat) {
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    ConstructMatrix3D(self, local, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(Matrix3DTransformOperation* self, const TransformationMatrix& mat) {
    const TransformationMatrix local = ReadGuestValue(&mat, __func__);
    ConstructMatrix3D(self, local, __func__);
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD2Ev(Matrix3DTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD1Ev(Matrix3DTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
}

void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD0Ev(Matrix3DTransformOperation* self) {
    static_cast<void>(ReadGuestValue(self, __func__));
    _ZN3WTF8fastFreeEPv(self);
}

TransformationMatrix APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(const Matrix3DTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return local.m_matrix;
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(const Matrix3DTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return IsMatrixIdentity(local.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(const Matrix3DTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    return IsMatrixAffine(local.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(const Matrix3DTransformOperation* self) {
    return !_ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(self);
}

MatrixTransformOperationRef<TransformOperation> APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(const Matrix3DTransformOperation* self) {
    const auto local = ReadGuestValue(self, __func__);
    auto* copy = AllocateMatrix3D(local.m_matrix, __func__);
    return MatrixTransformOperationRef<TransformOperation>{static_cast<TransformOperation*>(copy)};
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(const Matrix3DTransformOperation* self, const TransformOperation& other) {
    const auto local = ReadGuestValue(self, __func__);
    const auto otherBase = ReadGuestValue(&other, __func__);
    if (local.m_type != otherBase.m_type)
        return false;
    const auto otherMatrix = ReadGuestValue(static_cast<const Matrix3DTransformOperation*>(&other), __func__);
    return MatricesEqual(local.m_matrix, otherMatrix.m_matrix);
}

bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const Matrix3DTransformOperation* self, TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize) {
    const auto local = ReadGuestValue(self, __func__);
    static_cast<void>(ReadGuestValue(&borderBoxSize, __func__));
    TransformationMatrix localTransform = ReadGuestValue(&transform, __func__);
    _ZN7WebCore20TransformationMatrix8multiplyERKS0_(&localTransform, local.m_matrix);
    WriteGuestValue(&transform, localTransform, __func__);
    return false;
}

MatrixTransformOperationRef<TransformOperation> APS5_VABI _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(Matrix3DTransformOperation* self, const TransformOperation* from, double progress, bool blendToIdentity) {
    const auto local = ReadGuestValue(self, __func__);
    TransformationMatrix fromT;
    if (from) {
        const auto fromBase = ReadGuestValue(from, __func__);
        if (fromBase.m_type != local.m_type) {
            IncrementGuestRefCount(self, __func__);
            return MatrixTransformOperationRef<TransformOperation>{static_cast<TransformOperation*>(self)};
        }
        const auto fromMatrix = ReadGuestValue(static_cast<const Matrix3DTransformOperation*>(from), __func__);
        fromT = fromMatrix.m_matrix;
    }

    TransformationMatrix toT = local.m_matrix;
    if (blendToIdentity)
        std::swap(fromT, toT);

    BlendMatrices(toT, fromT, progress);
    auto* result = AllocateMatrix3D(toT, __func__);
    return MatrixTransformOperationRef<TransformOperation>{static_cast<TransformOperation*>(result)};
}

void APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(const Matrix3DTransformOperation* self, TextStream& stream) {
    const auto local = ReadGuestValue(self, __func__);
    static_cast<void>(ReadGuestValue(&stream, __func__));
    RequireWritableGuestBytes(&stream, sizeof(TextStream), __func__);
    StreamText(stream, "matrix3d(");
    _ZN7WebCorelsERN3WTF10TextStreamERKNS_20TransformationMatrixE(stream, local.m_matrix);
    StreamText(stream, ")");
}

}
