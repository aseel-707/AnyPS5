// Derived from Source/WebCore/rendering/HitTestResult.cpp@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
// and Source/WebCore/rendering/HitTestLocation.cpp@73a35b43be7ae44c084885bd3fa4b403e59723c8
/*
 * Copyright (C) 2006, 2008, 2011, 2014-2020 Apple Inc. All rights reserved.
 * Copyright (C) 2012 Nokia Corporation and/or its subsidiary(-ies)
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
 */

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/EnclosingRectExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreExports.hpp"
#include "prx/libSceNKWebKit/include/WebCoreHitTestResultExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreLayoutUnit.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using NKWebKit::WebCoreAbi::DocumentOffsetFrame;
using NKWebKit::WebCoreAbi::Frame;
using NKWebKit::WebCoreAbi::HitTestNodeSet;
using NKWebKit::WebCoreAbi::HitTestNodeSetNode;
using NKWebKit::WebCoreAbi::HitTestResult;
using NKWebKit::WebCoreAbi::LegacyHitTestLocation;
using NKWebKit::WebCoreAbi::Node;
using NKWebKit::WebCoreAbi::NodeFlagIsElementNode;
using NKWebKit::WebCoreAbi::TreeScope;
using NKWebKit::WebCoreAbi::WeakPtrImpl;

constexpr int kFixedPointDenominator = 64;
constexpr std::uint32_t kNodeRefCountIncrement = 2u;
constexpr std::size_t kMaxNodeChainDepth = 65536;
constexpr std::size_t kMaxNodeSetEntries = 65536;
constexpr std::size_t kHashTableMetadataBytes = 4 * sizeof(unsigned);
constexpr unsigned kMinHashTableSize = 8u;

float LayoutUnitToFloat(WebCore::LayoutUnit unit) {
    return static_cast<float>(unit.m_value) / static_cast<float>(kFixedPointDenominator);
}

WebCore::FloatQuad QuadFromRect(float left, float top, float width, float height) {
    const float right = left + width;
    const float bottom = top + height;
    return WebCore::FloatQuad{
        {left, top},
        {right, top},
        {right, bottom},
        {left, bottom},
    };
}

WebCore::FloatQuad QuadFromIntRect(const WebCore::IntRect& rect) {
    return QuadFromRect(
        static_cast<float>(rect.m_location.m_x),
        static_cast<float>(rect.m_location.m_y),
        static_cast<float>(rect.m_size.m_width),
        static_cast<float>(rect.m_size.m_height));
}

template <typename T>
T ReadGuest(const T* pointer, const char* function, const char* label) {
    if (!pointer) throw std::invalid_argument(std::string(function) + ": null " + label);
    T value{};
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T));
    errno = savedErrno;
    if (!ok) throw std::invalid_argument(std::string(function) + ": unreadable " + label);
    return value;
}

template <typename T>
T ReadGuestOffset(const void* base, std::size_t offset, const char* function, const char* label) {
    if (!base) throw std::invalid_argument(std::string(function) + ": null " + label);
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - address) {
        throw std::invalid_argument(std::string(function) + ": unreadable " + label);
    }
    const auto* pointer = reinterpret_cast<const T*>(address + offset);
    T value{};
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T));
    errno = savedErrno;
    if (!ok) throw std::invalid_argument(std::string(function) + ": unreadable " + label);
    return value;
}

template <typename T>
void RequireWritableGuest(T* pointer, const char* function, const char* label) {
    if (!pointer) throw std::invalid_argument(std::string(function) + ": null " + label);
    const int savedErrno = errno;
    const GuestArena::HostWrite guard(pointer, sizeof(T));
    const bool ok = guard.Open() && GuestWritable_nid_no_patch(pointer, sizeof(T));
    errno = savedErrno;
    if (!ok) throw std::invalid_argument(std::string(function) + ": unwritable " + label);
}

template <typename T>
void WriteGuest(T* pointer, const T& value, const char* function, const char* label) {
    if (!pointer) throw std::invalid_argument(std::string(function) + ": null " + label);
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T));
    errno = savedErrno;
    if (!ok) throw std::invalid_argument(std::string(function) + ": unwritable " + label);
}

std::uint32_t* NodeRefCountAddress(Node* node) {
    return reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uintptr_t>(node) + offsetof(Node, refCountAndParentBit));
}

void RequireNodeRefWritable(Node* node, const char* function) {
    if (!node) return;
    std::uint32_t* refCountPtr = NodeRefCountAddress(node);
    const std::uint32_t refCount = ReadGuest(refCountPtr, function, "WebCore::Node");
    RequireWritableGuest(refCountPtr, function, "WebCore::Node");
    if (refCount > std::numeric_limits<std::uint32_t>::max() - kNodeRefCountIncrement) {
        throw std::overflow_error(std::string(function) + ": WebCore::Node refcount overflow");
    }
}

void RefNode(Node* node, const char* function) {
    if (!node) return;
    std::uint32_t* refCountPtr = NodeRefCountAddress(node);
    const std::uint32_t refCount = ReadGuest(refCountPtr, function, "WebCore::Node");
    if (refCount > std::numeric_limits<std::uint32_t>::max() - kNodeRefCountIncrement) {
        throw std::overflow_error(std::string(function) + ": WebCore::Node refcount overflow");
    }
    const std::uint32_t updated = refCount + kNodeRefCountIncrement;
    WriteGuest(refCountPtr, updated, function, "WebCore::Node");
}

void DerefNode(Node* node, const char* function) {
    if (!node) return;
    std::uint32_t* refCountPtr = NodeRefCountAddress(node);
    const std::uint32_t refCount = ReadGuest(refCountPtr, function, "WebCore::Node");
    if (refCount < kNodeRefCountIncrement) {
        NotImplemented_nid_no_patch("_ZN7WebCore4Node14removedLastRefEv");
    }
    const std::uint32_t updated = refCount - kNodeRefCountIncrement;
    if (updated == 0) {
        NotImplemented_nid_no_patch("_ZN7WebCore4Node14removedLastRefEv");
    }
    WriteGuest(refCountPtr, updated, function, "WebCore::Node");
}

void RollbackRefNode(Node* node) noexcept {
    if (!node) return;
    std::uint32_t* refCountPtr = NodeRefCountAddress(node);
    std::uint32_t refCount = 0;
    const int savedErrno = errno;
    if (GuestCopyIn_nid_no_patch(&refCount, refCountPtr, sizeof(refCount)) && refCount >= kNodeRefCountIncrement) {
        refCount -= kNodeRefCountIncrement;
        GuestCopyOut_nid_no_patch(refCountPtr, &refCount, sizeof(refCount));
    }
    errno = savedErrno;
}

LegacyHitTestLocation MakeDefaultLocation() {
    LegacyHitTestLocation location{};
    location.isRectBased = false;
    location.isRectilinear = true;
    return location;
}

LegacyHitTestLocation MakePointLocation(const WebCore::LayoutPoint& point, unsigned top, unsigned right, unsigned bottom, unsigned left) {
    LegacyHitTestLocation location{};
    location.point = point;
    location.boundingBox = _ZN7WebCore15HitTestLocation12rectForPointERKNS_11LayoutPointEjjjj(point, top, right, bottom, left);
    location.transformedPoint = {LayoutUnitToFloat(point.m_x), LayoutUnitToFloat(point.m_y)};
    location.transformedRect = QuadFromIntRect(location.boundingBox);
    location.isRectBased = (top != 0u || right != 0u || bottom != 0u || left != 0u);
    location.isRectilinear = true;
    return location;
}

LegacyHitTestLocation MakeRectLocation(const WebCore::LayoutRect& rect) {
    LegacyHitTestLocation location{};
    location.point = {
        {WebCore::SaturatedSum(rect.m_location.m_x.m_value, rect.m_size.m_width.m_value / 2)},
        {WebCore::SaturatedSum(rect.m_location.m_y.m_value, rect.m_size.m_height.m_value / 2)},
    };
    location.boundingBox = _ZN7WebCore16enclosingIntRectERKNS_10LayoutRectE(rect);
    location.transformedPoint = {LayoutUnitToFloat(location.point.m_x), LayoutUnitToFloat(location.point.m_y)};
    location.transformedRect = QuadFromRect(
        LayoutUnitToFloat(rect.m_location.m_x),
        LayoutUnitToFloat(rect.m_location.m_y),
        LayoutUnitToFloat(rect.m_size.m_width),
        LayoutUnitToFloat(rect.m_size.m_height));
    location.isRectBased = true;
    location.isRectilinear = true;
    return location;
}

HitTestResult MakeEmptyResult(const LegacyHitTestLocation& location, const WebCore::LayoutPoint& pointInInnerNodeFrame) {
    HitTestResult result{};
    result.hitTestLocation = location;
    result.pointInInnerNodeFrame = pointInInnerNodeFrame;
    return result;
}

unsigned HashPointer(const void* pointer) {
    std::uint64_t key = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer));
    key += ~(key << 32);
    key ^= (key >> 22);
    key += ~(key << 13);
    key ^= (key >> 8);
    key += (key << 3);
    key ^= (key >> 15);
    key += ~(key << 27);
    key ^= (key >> 31);
    return static_cast<unsigned>(key);
}

unsigned ComputeHashTableSize(std::size_t keyCount) {
    unsigned tableSize = kMinHashTableSize;
    while (static_cast<std::size_t>(tableSize) < keyCount * 2 + 1) {
        if (tableSize >= (1u << 24)) {
            throw std::length_error("WebCore::HitTestResult: node set table overflow");
        }
        tableSize <<= 1;
    }
    return tableSize;
}

void FreeHashTable(HitTestNodeSetNode** table) {
    if (!table) return;
    void* raw = reinterpret_cast<std::uint8_t*>(table) - kHashTableMetadataBytes;
    _ZN3WTF8fastFreeEPv(raw);
}

void DestroyNodeSet(HitTestNodeSet* setPtr, const char* function) {
    if (!setPtr) return;
    const HitTestNodeSet set = ReadGuest(setPtr, function, "WebCore::HitTestResult::NodeSet");
    std::vector<HitTestNodeSetNode*> nodesToFree;
    std::vector<Node*> valuesToDeref;
    std::unordered_set<const void*> visited;
    for (HitTestNodeSetNode* cursor = set.head; cursor;) {
        if (!visited.insert(cursor).second || nodesToFree.size() >= kMaxNodeSetEntries) {
            throw std::invalid_argument(std::string(function) + ": cyclic or oversized NodeSet");
        }
        const HitTestNodeSetNode entry = ReadGuest(cursor, function, "WebCore::HitTestResult::NodeSet node");
        nodesToFree.push_back(cursor);
        if (entry.value) valuesToDeref.push_back(entry.value);
        cursor = entry.next;
    }
    for (HitTestNodeSetNode* node : nodesToFree) {
        _ZN3WTF8fastFreeEPv(node);
    }
    FreeHashTable(set.table);
    _ZN3WTF8fastFreeEPv(setPtr);
    for (Node* value : valuesToDeref) {
        DerefNode(value, function);
    }
}

HitTestNodeSet* CloneNodeSet(const HitTestNodeSet* sourcePtr, const char* function) {
    if (!sourcePtr) return nullptr;
    const HitTestNodeSet source = ReadGuest(sourcePtr, function, "WebCore::HitTestResult::NodeSet");

    std::vector<Node*> values;
    std::unordered_set<const void*> visited;
    for (HitTestNodeSetNode* cursor = source.head; cursor;) {
        if (!visited.insert(cursor).second || values.size() >= kMaxNodeSetEntries) {
            throw std::invalid_argument(std::string(function) + ": cyclic or oversized NodeSet");
        }
        const HitTestNodeSetNode entry = ReadGuest(cursor, function, "WebCore::HitTestResult::NodeSet node");
        if (entry.value) RequireNodeRefWritable(entry.value, function);
        values.push_back(entry.value);
        cursor = entry.next;
    }

    auto* clonedSet = static_cast<HitTestNodeSet*>(_ZN3WTF16fastZeroedMallocEm(sizeof(HitTestNodeSet)));
    if (!clonedSet) throw std::bad_alloc();
    if (values.empty()) return clonedSet;

    std::vector<HitTestNodeSetNode*> clonedNodes;
    clonedNodes.reserve(values.size());
    std::vector<Node*> reffedNodes;
    reffedNodes.reserve(values.size());
    HitTestNodeSetNode** table = nullptr;

    try {
        for (Node* value : values) {
            auto* clonedNode = static_cast<HitTestNodeSetNode*>(_ZN3WTF16fastZeroedMallocEm(sizeof(HitTestNodeSetNode)));
            if (!clonedNode) throw std::bad_alloc();
            clonedNodes.push_back(clonedNode);
            if (value) {
                RefNode(value, function);
                reffedNodes.push_back(value);
            }
        }

        const unsigned tableSize = ComputeHashTableSize(values.size());
        const unsigned sizeMask = tableSize - 1u;
        const std::size_t tableBytes = kHashTableMetadataBytes + static_cast<std::size_t>(tableSize) * sizeof(HitTestNodeSetNode*);
        auto* rawTable = static_cast<std::uint8_t*>(_ZN3WTF16fastZeroedMallocEm(tableBytes));
        if (!rawTable) throw std::bad_alloc();
        table = reinterpret_cast<HitTestNodeSetNode**>(rawTable + kHashTableMetadataBytes);

        const unsigned metadata[4] = {0u, static_cast<unsigned>(values.size()), sizeMask, tableSize};
        if (!GuestCopyOut_nid_no_patch(rawTable, metadata, sizeof(metadata))) {
            throw std::invalid_argument(std::string(function) + ": unwritable NodeSet hash table");
        }

        std::vector<HitTestNodeSetNode*> buckets(tableSize, nullptr);
        for (std::size_t i = 0; i < clonedNodes.size(); ++i) {
            HitTestNodeSetNode entry{};
            entry.value = values[i];
            entry.prev = (i > 0) ? clonedNodes[i - 1] : nullptr;
            entry.next = (i + 1 < clonedNodes.size()) ? clonedNodes[i + 1] : nullptr;
            WriteGuest(clonedNodes[i], entry, function, "WebCore::HitTestResult::NodeSet node");

            unsigned slot = HashPointer(values[i]) & sizeMask;
            unsigned probe = 0;
            while (buckets[slot] != nullptr) {
                ++probe;
                slot = (slot + probe) & sizeMask;
            }
            buckets[slot] = clonedNodes[i];
        }

        const std::size_t bucketsBytes = buckets.size() * sizeof(HitTestNodeSetNode*);
        if (!GuestCopyOut_nid_no_patch(table, buckets.data(), bucketsBytes)) {
            throw std::invalid_argument(std::string(function) + ": unwritable NodeSet hash table");
        }

        const HitTestNodeSet setData{table, clonedNodes.front(), clonedNodes.back()};
        WriteGuest(clonedSet, setData, function, "WebCore::HitTestResult::NodeSet");
        return clonedSet;
    } catch (...) {
        for (Node* value : reffedNodes) {
            RollbackRefNode(value);
        }
        for (HitTestNodeSetNode* node : clonedNodes) {
            _ZN3WTF8fastFreeEPv(node);
        }
        FreeHashTable(table);
        _ZN3WTF8fastFreeEPv(clonedSet);
        throw;
    }
}

void ConstructDefault(HitTestResult* self, const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const HitTestResult result = MakeEmptyResult(MakeDefaultLocation(), {});
    WriteGuest(self, result, function, "WebCore::HitTestResult");
}

void ConstructFromPoint(HitTestResult* self, const WebCore::LayoutPoint* point, const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const WebCore::LayoutPoint pointCopy = ReadGuest(point, function, "WebCore::LayoutPoint");
    const HitTestResult result = MakeEmptyResult(MakePointLocation(pointCopy, 0u, 0u, 0u, 0u), pointCopy);
    WriteGuest(self, result, function, "WebCore::HitTestResult");
}

void ConstructFromPaddedPoint(
    HitTestResult* self,
    const WebCore::LayoutPoint* centerPoint,
    unsigned topPadding,
    unsigned rightPadding,
    unsigned bottomPadding,
    unsigned leftPadding,
    const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const WebCore::LayoutPoint pointCopy = ReadGuest(centerPoint, function, "WebCore::LayoutPoint");
    const HitTestResult result = MakeEmptyResult(MakePointLocation(pointCopy, topPadding, rightPadding, bottomPadding, leftPadding), pointCopy);
    WriteGuest(self, result, function, "WebCore::HitTestResult");
}

void ConstructFromLocation(HitTestResult* self, const LegacyHitTestLocation* location, const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const LegacyHitTestLocation locationCopy = ReadGuest(location, function, "WebCore::HitTestLocation");
    const HitTestResult result = MakeEmptyResult(locationCopy, locationCopy.point);
    WriteGuest(self, result, function, "WebCore::HitTestResult");
}

void ConstructFromRect(HitTestResult* self, const WebCore::LayoutRect* rect, const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const WebCore::LayoutRect rectCopy = ReadGuest(rect, function, "WebCore::LayoutRect");
    const LegacyHitTestLocation location = MakeRectLocation(rectCopy);
    const HitTestResult result = MakeEmptyResult(location, location.point);
    WriteGuest(self, result, function, "WebCore::HitTestResult");
}

void ConstructCopy(HitTestResult* self, const HitTestResult* other, const char* function) {
    RequireWritableGuest(self, function, "WebCore::HitTestResult");
    const HitTestResult otherCopy = ReadGuest(other, function, "WebCore::HitTestResult");
    if (otherCopy.scrollbar) {
        NotImplemented_nid_no_patch(function);
    }
    RequireNodeRefWritable(otherCopy.innerNode, function);
    RequireNodeRefWritable(otherCopy.innerNonSharedNode, function);
    RequireNodeRefWritable(otherCopy.innerURLElement, function);

    HitTestNodeSet* clonedList = CloneNodeSet(otherCopy.listBasedTestResult, function);
    bool reffedInner = false;
    bool reffedNonShared = false;
    bool reffedUrl = false;
    try {
        if (otherCopy.innerNode) {
            RefNode(otherCopy.innerNode, function);
            reffedInner = true;
        }
        if (otherCopy.innerNonSharedNode) {
            RefNode(otherCopy.innerNonSharedNode, function);
            reffedNonShared = true;
        }
        if (otherCopy.innerURLElement) {
            RefNode(otherCopy.innerURLElement, function);
            reffedUrl = true;
        }
        HitTestResult copy = otherCopy;
        copy.listBasedTestResult = clonedList;
        WriteGuest(self, copy, function, "WebCore::HitTestResult");
    } catch (...) {
        if (reffedUrl) RollbackRefNode(otherCopy.innerURLElement);
        if (reffedNonShared) RollbackRefNode(otherCopy.innerNonSharedNode);
        if (reffedInner) RollbackRefNode(otherCopy.innerNode);
        if (clonedList) {
            try {
                DestroyNodeSet(clonedList, function);
            } catch (...) {
            }
        }
        throw;
    }
}

void DestroyResult(HitTestResult* self, const char* function) {
    const HitTestResult current = ReadGuest(self, function, "WebCore::HitTestResult");
    if (current.scrollbar) {
        NotImplemented_nid_no_patch(function);
    }
    DestroyNodeSet(current.listBasedTestResult, function);
    DerefNode(current.innerURLElement, function);
    DerefNode(current.innerNonSharedNode, function);
    DerefNode(current.innerNode, function);
}

bool IsElement(const Node& node) {
    return (node.nodeFlags & NodeFlagIsElementNode) != 0;
}

}  // namespace

extern "C" {

void APS5_VABI _ZN7WebCore13HitTestResultC1Ev(HitTestResult* self) {
    ConstructDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2Ev(HitTestResult* self) {
    ConstructDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE(HitTestResult* self, const WebCore::LayoutPoint* point) {
    ConstructFromPoint(self, point, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointE(HitTestResult* self, const WebCore::LayoutPoint* point) {
    ConstructFromPoint(self, point, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointEjjjj(
    HitTestResult* self,
    const WebCore::LayoutPoint* centerPoint,
    unsigned topPadding,
    unsigned rightPadding,
    unsigned bottomPadding,
    unsigned leftPadding) {
    ConstructFromPaddedPoint(self, centerPoint, topPadding, rightPadding, bottomPadding, leftPadding, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointEjjjj(
    HitTestResult* self,
    const WebCore::LayoutPoint* centerPoint,
    unsigned topPadding,
    unsigned rightPadding,
    unsigned bottomPadding,
    unsigned leftPadding) {
    ConstructFromPaddedPoint(self, centerPoint, topPadding, rightPadding, bottomPadding, leftPadding, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_15HitTestLocationE(HitTestResult* self, const LegacyHitTestLocation* location) {
    ConstructFromLocation(self, location, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_15HitTestLocationE(HitTestResult* self, const LegacyHitTestLocation* location) {
    ConstructFromLocation(self, location, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_10LayoutRectE(HitTestResult* self, const WebCore::LayoutRect* rect) {
    ConstructFromRect(self, rect, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_10LayoutRectE(HitTestResult* self, const WebCore::LayoutRect* rect) {
    ConstructFromRect(self, rect, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC1ERKS0_(HitTestResult* self, const HitTestResult* other) {
    ConstructCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultC2ERKS0_(HitTestResult* self, const HitTestResult* other) {
    ConstructCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultD1Ev(HitTestResult* self) {
    DestroyResult(self, __func__);
}

void APS5_VABI _ZN7WebCore13HitTestResultD2Ev(HitTestResult* self) {
    DestroyResult(self, __func__);
}

HitTestResult* APS5_VABI _ZN7WebCore13HitTestResultaSERKS0_(HitTestResult* self, const HitTestResult* other) {
    const HitTestResult selfCopy = ReadGuest(self, __func__, "WebCore::HitTestResult");
    RequireWritableGuest(self, __func__, "WebCore::HitTestResult");
    const HitTestResult otherCopy = ReadGuest(other, __func__, "WebCore::HitTestResult");
    if (self == other) return self;
    if (selfCopy.scrollbar || otherCopy.scrollbar) {
        NotImplemented_nid_no_patch(__func__);
    }
    RequireNodeRefWritable(otherCopy.innerNode, __func__);
    RequireNodeRefWritable(otherCopy.innerNonSharedNode, __func__);
    RequireNodeRefWritable(otherCopy.innerURLElement, __func__);

    HitTestNodeSet* clonedList = CloneNodeSet(otherCopy.listBasedTestResult, __func__);
    bool reffedInner = false;
    bool reffedNonShared = false;
    bool reffedUrl = false;
    try {
        if (otherCopy.innerNode) {
            RefNode(otherCopy.innerNode, __func__);
            reffedInner = true;
        }
        if (otherCopy.innerNonSharedNode) {
            RefNode(otherCopy.innerNonSharedNode, __func__);
            reffedNonShared = true;
        }
        if (otherCopy.innerURLElement) {
            RefNode(otherCopy.innerURLElement, __func__);
            reffedUrl = true;
        }
        HitTestResult updated = otherCopy;
        updated.listBasedTestResult = clonedList;
        WriteGuest(self, updated, __func__, "WebCore::HitTestResult");
    } catch (...) {
        if (reffedUrl) RollbackRefNode(otherCopy.innerURLElement);
        if (reffedNonShared) RollbackRefNode(otherCopy.innerNonSharedNode);
        if (reffedInner) RollbackRefNode(otherCopy.innerNode);
        if (clonedList) {
            try {
                DestroyNodeSet(clonedList, __func__);
            } catch (...) {
            }
        }
        throw;
    }

    DestroyNodeSet(selfCopy.listBasedTestResult, __func__);
    DerefNode(selfCopy.innerURLElement, __func__);
    DerefNode(selfCopy.innerNonSharedNode, __func__);
    DerefNode(selfCopy.innerNode, __func__);
    return self;
}

void APS5_VABI _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(HitTestResult* self, Node* node) {
    HitTestResult current = ReadGuest(self, __func__, "WebCore::HitTestResult");
    RequireWritableGuest(self, __func__, "WebCore::HitTestResult");
    if (node) {
        std::uint32_t* refCountPtr = NodeRefCountAddress(node);
        const std::uint32_t refCount = ReadGuest(refCountPtr, __func__, "WebCore::Node");
        RequireWritableGuest(refCountPtr, __func__, "WebCore::Node");
        if (refCount > std::numeric_limits<std::uint32_t>::max() - (2u * kNodeRefCountIncrement)) {
            throw std::overflow_error(std::string(__func__) + ": WebCore::Node refcount overflow");
        }
    }

    Node* oldInnerNode = current.innerNode;
    Node* oldInnerNonSharedNode = current.innerNonSharedNode;

    bool reffedNonShared = false;
    bool reffedInner = false;
    try {
        if (node) {
            RefNode(node, __func__);
            reffedNonShared = true;
            RefNode(node, __func__);
            reffedInner = true;
        }
        current.innerNonSharedNode = node;
        current.innerNode = node;
        WriteGuest(self, current, __func__, "WebCore::HitTestResult");
    } catch (...) {
        if (reffedInner) RollbackRefNode(node);
        if (reffedNonShared) RollbackRefNode(node);
        throw;
    }

    DerefNode(oldInnerNonSharedNode, __func__);
    DerefNode(oldInnerNode, __func__);
}

const HitTestNodeSet* APS5_VABI _ZNK7WebCore13HitTestResult19listBasedTestResultEv(const HitTestResult* self) {
    const HitTestResult current = ReadGuest(self, __func__, "WebCore::HitTestResult");
    if (current.listBasedTestResult) {
        return current.listBasedTestResult;
    }
    auto* mutableField = reinterpret_cast<HitTestNodeSet**>(
        reinterpret_cast<std::uintptr_t>(self) + offsetof(HitTestResult, listBasedTestResult));
    RequireWritableGuest(mutableField, __func__, "WebCore::HitTestResult");
    auto* allocated = static_cast<HitTestNodeSet*>(_ZN3WTF16fastZeroedMallocEm(sizeof(HitTestNodeSet)));
    if (!allocated) throw std::bad_alloc();
    try {
        WriteGuest(mutableField, allocated, __func__, "WebCore::HitTestResult");
    } catch (...) {
        _ZN3WTF8fastFreeEPv(allocated);
        throw;
    }
    return allocated;
}

Node* APS5_VABI _ZNK7WebCore13HitTestResult21innerNonSharedElementEv(const HitTestResult* self) {
    const HitTestResult current = ReadGuest(self, __func__, "WebCore::HitTestResult");
    Node* node = current.innerNonSharedNode;
    if (!node) return nullptr;
    const Node nodeCopy = ReadGuest(node, __func__, "WebCore::Node");
    if (IsElement(nodeCopy)) return node;
    Node* parent = nodeCopy.parentNode;
    if (!parent) return nullptr;
    const Node parentCopy = ReadGuest(parent, __func__, "WebCore::Node");
    return IsElement(parentCopy) ? parent : nullptr;
}

Node* APS5_VABI _ZNK7WebCore13HitTestResult13targetElementEv(const HitTestResult* self) {
    const HitTestResult current = ReadGuest(self, __func__, "WebCore::HitTestResult");
    std::size_t depth = 0;
    for (Node* node = current.innerNode; node;) {
        if (++depth > kMaxNodeChainDepth) {
            throw std::invalid_argument(std::string(__func__) + ": cyclic or overly deep WebCore::Node chain");
        }
        const Node nodeCopy = ReadGuest(node, __func__, "WebCore::Node");
        if (IsElement(nodeCopy)) return node;
        node = nodeCopy.parentNode;
    }
    return nullptr;
}

Frame* APS5_VABI _ZNK7WebCore13HitTestResult14innerNodeFrameEv(const HitTestResult* self) {
    const HitTestResult current = ReadGuest(self, __func__, "WebCore::HitTestResult");
    Node* node = current.innerNonSharedNode ? current.innerNonSharedNode : current.innerNode;
    if (!node) return nullptr;
    const Node nodeCopy = ReadGuest(node, __func__, "WebCore::Node");
    if (!nodeCopy.treeScope) return nullptr;
    const TreeScope scope = ReadGuest(static_cast<const TreeScope*>(nodeCopy.treeScope), __func__, "WebCore::TreeScope");
    if (!scope.documentScope) return nullptr;
    const auto* frameWeak = ReadGuestOffset<const WeakPtrImpl*>(scope.documentScope, DocumentOffsetFrame, __func__, "WebCore::Document");
    if (!frameWeak) return nullptr;
    return static_cast<Frame*>(ReadGuest(frameWeak, __func__, "WTF::WeakPtrImpl").pointer);
}

}
