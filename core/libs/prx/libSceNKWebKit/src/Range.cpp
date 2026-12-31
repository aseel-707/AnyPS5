/*
 * (C) 1999 Lars Knoll (knoll@kde.org)
 * (C) 2000 Gunnstein Lye (gunnstein@netcom.no)
 * (C) 2000 Frederik Holljen (frederik.holljen@hig.no)
 * (C) 2001 Peter Kelly (pmk@post.com)
 * Copyright (C) 2004-2020 Apple Inc. All rights reserved.
 * Copyright (C) 2011 Motorola Mobility. All rights reserved.
 *
 * Derived from Source/WebCore/dom/Range.cpp@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/WebCore/dom/RangeBoundaryPoint.h@c55364d53f971f63a709976f168d932d558b8909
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
#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/RangeExports.hpp"
#include "prx/libSceNKWebKit/include/TreeWalkerExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/NodeRefCount.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using NKWebKit::WebCoreAbi::CharacterData;
using NKWebKit::WebCoreAbi::ContainerNode;
using NKWebKit::WebCoreAbi::ExceptionCodeIndexSizeError;
using NKWebKit::WebCoreAbi::ExceptionCodeInvalidNodeTypeError;
using NKWebKit::WebCoreAbi::ExceptionCodeNotFoundError;
using NKWebKit::WebCoreAbi::ExceptionCodeNotSupportedError;
using NKWebKit::WebCoreAbi::ExceptionCodeWrongDocumentError;
using NKWebKit::WebCoreAbi::ExceptionOrBool;
using NKWebKit::WebCoreAbi::ExceptionOrInt16;
using NKWebKit::WebCoreAbi::RangeExceptionOrVoid;
using NKWebKit::WebCoreAbi::Node;
using NKWebKit::WebCoreAbi::NodeFlagIsCharacterData;
using NKWebKit::WebCoreAbi::NodeFlagIsContainerNode;
using NKWebKit::WebCoreAbi::NodeFlagIsDocumentNode;
using NKWebKit::WebCoreAbi::NodeFlagIsElementNode;
using NKWebKit::WebCoreAbi::NodeFlagIsTextNode;
using NKWebKit::WebCoreAbi::NodeTypeCdataSection;
using NKWebKit::WebCoreAbi::NodeTypeComment;
using NKWebKit::WebCoreAbi::NodeTypeDocument;
using NKWebKit::WebCoreAbi::NodeTypeDocumentFragment;
using NKWebKit::WebCoreAbi::NodeTypeDocumentType;
using NKWebKit::WebCoreAbi::NodeTypeElement;
using NKWebKit::WebCoreAbi::NodeTypeProcessingInstruction;
using NKWebKit::WebCoreAbi::NodeTypeText;
using NKWebKit::WebCoreAbi::NodeVtable;
using NKWebKit::WebCoreAbi::Range;
using NKWebKit::WebCoreAbi::RangeBoundaryPoint;
using NKWebKit::WebCoreAbi::RangeCompareEndToEnd;
using NKWebKit::WebCoreAbi::RangeCompareEndToStart;
using NKWebKit::WebCoreAbi::RangeCompareNodeAfter;
using NKWebKit::WebCoreAbi::RangeCompareNodeBefore;
using NKWebKit::WebCoreAbi::RangeCompareNodeBeforeAndAfter;
using NKWebKit::WebCoreAbi::RangeCompareNodeInside;
using NKWebKit::WebCoreAbi::RangeCompareStartToEnd;
using NKWebKit::WebCoreAbi::RangeCompareStartToStart;
using NKWebKit::WtfAbi::CreateUninitialized;
using NKWebKit::WtfAbi::EmptyStringImpl;
using NKWebKit::WtfAbi::StringImpl;

constexpr std::uint32_t StringFlag8Bit = 1u << 2;
constexpr std::size_t MaxTreeSteps = 65536;
constexpr std::size_t MaxWtfStringCodeUnits = 0x7FFFFFFFu;
constexpr std::size_t TextCopyChunkUnits = 16384;
constexpr std::size_t RangeReleaseSlotCount = 5;
constexpr std::size_t MaxLedgerNodes = RangeReleaseSlotCount * 2 + 2;

struct OwnedNodeEntry {
    Node* node{nullptr};
    std::uint64_t count{0};
};

struct PendingRangeRelease {
    std::array<Node*, RangeReleaseSlotCount> releasedNodes{};
    std::uint8_t mask{0};
    bool recoveryPending{false};
    bool useOwnedLedger{false};
    bool hasPreviousSnapshot{false};
    Range previousSnapshot{};
    std::array<OwnedNodeEntry, MaxLedgerNodes> owned{};
    std::size_t ownedCount{0};
};

std::mutex& RangeMutex() {
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<const Range*, PendingRangeRelease>& PendingDestructorReleases() {
    static std::unordered_map<const Range*, PendingRangeRelease> pending;
    return pending;
}

void ClearPendingDestructorReleases(const Range* self) {
    PendingDestructorReleases().erase(self);
}

std::array<Node*, RangeReleaseSlotCount> RangeSlotsOf(const Range& range) {
    return {
        range.start.containerNode,
        range.start.childBeforeBoundary,
        range.end.containerNode,
        range.end.childBeforeBoundary,
        range.ownerDocument,
    };
}

void AdjustOwned(
    std::array<OwnedNodeEntry, MaxLedgerNodes>& owned,
    std::size_t& ownedCount,
    Node* node,
    std::int64_t delta) {
    if (!node || delta == 0) return;
    for (std::size_t i = 0; i < ownedCount; ++i) {
        if (owned[i].node == node) {
            if (delta > 0) {
                owned[i].count += static_cast<std::uint64_t>(delta);
            } else {
                const std::uint64_t sub = static_cast<std::uint64_t>(-delta);
                owned[i].count = owned[i].count > sub ? owned[i].count - sub : 0;
            }
            return;
        }
    }
    if (delta > 0 && ownedCount < owned.size()) {
        owned[ownedCount++] = OwnedNodeEntry{node, static_cast<std::uint64_t>(delta)};
    }
}

void BuildOwnedFromSlots(
    const std::array<Node*, RangeReleaseSlotCount>& slots,
    std::array<OwnedNodeEntry, MaxLedgerNodes>& owned,
    std::size_t& ownedCount) {
    ownedCount = 0;
    for (Node* node : slots) {
        AdjustOwned(owned, ownedCount, node, 1);
    }
}

std::uint64_t OwnedCountFor(
    const std::array<OwnedNodeEntry, MaxLedgerNodes>& owned,
    std::size_t ownedCount,
    Node* node) {
    for (std::size_t i = 0; i < ownedCount; ++i) {
        if (owned[i].node == node) return owned[i].count;
    }
    return 0;
}

bool OwnedMatchesSlots(
    const std::array<OwnedNodeEntry, MaxLedgerNodes>& owned,
    std::size_t ownedCount,
    const std::array<Node*, RangeReleaseSlotCount>& slots) {
    std::array<OwnedNodeEntry, MaxLedgerNodes> expected{};
    std::size_t expectedCount = 0;
    BuildOwnedFromSlots(slots, expected, expectedCount);
    for (std::size_t i = 0; i < ownedCount; ++i) {
        if (owned[i].count != OwnedCountFor(expected, expectedCount, owned[i].node)) return false;
    }
    for (std::size_t i = 0; i < expectedCount; ++i) {
        if (expected[i].count != OwnedCountFor(owned, ownedCount, expected[i].node)) return false;
    }
    return true;
}

template<typename T>
T ReadGuest(const T* pointer, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    T value{};
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
    return value;
}

Range ReadCoherentRangeLocked(const Range* self, const char* function) {
    auto& pending = PendingDestructorReleases();
    if (const auto it = pending.find(self);
        it != pending.end()
        && (it->second.recoveryPending || it->second.mask != 0 || it->second.useOwnedLedger)) {
        if (it->second.mask == 0 && it->second.useOwnedLedger && it->second.hasPreviousSnapshot) {
            const Range observed = ReadGuest(self, function);
            if (std::memcmp(&observed, &it->second.previousSnapshot, sizeof(Range)) == 0
                && OwnedMatchesSlots(it->second.owned, it->second.ownedCount, RangeSlotsOf(observed))) {
                pending.erase(it);
                return observed;
            }
        }
        GuestFault_nid_no_patch(function);
    }
    return ReadGuest(self, function);
}

Range ReadCoherentRange(const Range* self, const char* function) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    return ReadCoherentRangeLocked(self, function);
}

std::pair<Range, Range> ReadCoherentRangePair(const Range* first, const Range* second, const char* function) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range lhs = ReadCoherentRangeLocked(first, function);
    const Range rhs = ReadCoherentRangeLocked(second, function);
    return {lhs, rhs};
}

void ReadGuestBytes(void* destination, const void* source, std::size_t bytes, const char* function) {
    if (!bytes) return;
    if (!source) GuestFault_nid_no_patch(function);
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

void RequireReadableGuest(const void* pointer, std::size_t bytes, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    const int savedErrno = errno;
    const bool ok = GuestReadable_nid_no_patch(pointer, bytes);
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

template<typename T>
void RequireWritableGuest(T* pointer, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    const int savedErrno = errno;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(pointer, sizeof(T));
        ok = guard.Open() && GuestWritable_nid_no_patch(pointer, sizeof(T));
    }
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

template<typename T>
void WriteGuest(T* pointer, const T& value, const char* function) {
    if (!pointer) GuestFault_nid_no_patch(function);
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T));
    errno = savedErrno;
    if (!ok) GuestFault_nid_no_patch(function);
}

void PreflightRefNodeCount(Node* node, std::size_t count, const char* function) {
    NKWebKit::WebCoreAbi::PreflightAddNodeRefCount(node, count, function);
}

void AddRefCount(Node* node, std::uint64_t count, const char* function) {
    NKWebKit::WebCoreAbi::AddNodeRefCount(node, count, function);
}

void SubRefCount(Node* node, std::uint64_t count, bool allowZero, const char* function) {
    NKWebKit::WebCoreAbi::SubNodeRefCount(node, count, allowZero, function);
}

void DerefNode(Node* node, const char* function) {
    SubRefCount(node, 1, false, function);
}

Node** RangeNodeSlot(Range* self, std::size_t offset) {
    return reinterpret_cast<Node**>(reinterpret_cast<unsigned char*>(self) + offset);
}

std::int32_t NodeTypeOf(const Node* node, const char* function) {
    const Node copy = ReadGuest(node, function);
    if (copy.vtable) {
        const NodeVtable vtable = ReadGuest(static_cast<const NodeVtable*>(copy.vtable), function);
        if (vtable.nodeType) {
            const int savedErrno = errno;
            const bool executable = GuestExecutableAddress_nid_no_patch(reinterpret_cast<std::uintptr_t>(vtable.nodeType));
            errno = savedErrno;
            if (!executable) GuestFault_nid_no_patch(function);
            return vtable.nodeType(node);
        }
    }
    if (copy.nodeFlags & NodeFlagIsTextNode) return NodeTypeText;
    if (copy.nodeFlags & NodeFlagIsCharacterData) return NodeTypeComment;
    if (copy.nodeFlags & NodeFlagIsDocumentNode) return NodeTypeDocument;
    if (copy.nodeFlags & NodeFlagIsElementNode) return NodeTypeElement;
    if (copy.nodeFlags & NodeFlagIsContainerNode) return NodeTypeDocumentFragment;
    return NodeTypeElement;
}

bool IsCharacterDataType(std::int32_t type) {
    return type == NodeTypeText || type == NodeTypeCdataSection
        || type == NodeTypeProcessingInstruction || type == NodeTypeComment;
}

bool IsTextType(std::int32_t type) {
    return type == NodeTypeText || type == NodeTypeCdataSection;
}

Node* FirstChildOf(const Node* node, const char* function) {
    const Node copy = ReadGuest(node, function);
    if (!(copy.nodeFlags & NodeFlagIsContainerNode)) return nullptr;
    return ReadGuest(static_cast<const ContainerNode*>(node), function).firstChild;
}

std::uint32_t NodeLength(const Node* node, const char* function) {
    const std::int32_t type = NodeTypeOf(node, function);
    if (IsCharacterDataType(type)) {
        const CharacterData data = ReadGuest(static_cast<const CharacterData*>(node), function);
        if (!data.data) return 0;
        return ReadGuest(data.data, function).length;
    }
    const Node copy = ReadGuest(node, function);
    if (!(copy.nodeFlags & NodeFlagIsContainerNode)) return 0;
    const ContainerNode container = ReadGuest(static_cast<const ContainerNode*>(node), function);
    std::uint32_t count = 0;
    Node* child = container.firstChild;
    while (child) {
        if (count >= MaxTreeSteps) GuestFault_nid_no_patch(function);
        ++count;
        child = ReadGuest(child, function).next;
    }
    return count;
}

std::uint32_t NodeIndex(const Node* node, const char* function) {
    std::uint32_t index = 0;
    Node* current = ReadGuest(node, function).previous;
    while (current) {
        if (index >= MaxTreeSteps) GuestFault_nid_no_patch(function);
        ++index;
        current = ReadGuest(current, function).previous;
    }
    return index;
}

Node* ChildAt(const Node* container, std::uint32_t index, const char* function) {
    Node* child = FirstChildOf(container, function);
    std::uint32_t step = 0;
    while (child && step < index) {
        if (step >= MaxTreeSteps) GuestFault_nid_no_patch(function);
        child = ReadGuest(child, function).next;
        ++step;
    }
    return child;
}

const Node* RootOf(const Node* node, const char* function) {
    const Node* current = node;
    std::size_t depth = 0;
    while (true) {
        const Node copy = ReadGuest(current, function);
        if (!copy.parentNode) return current;
        if (++depth > MaxTreeSteps) GuestFault_nid_no_patch(function);
        current = copy.parentNode;
    }
}

std::vector<const Node*> AncestorChain(const Node* node, const char* function) {
    std::vector<const Node*> chain;
    const Node* current = node;
    while (current) {
        if (chain.size() >= MaxTreeSteps) GuestFault_nid_no_patch(function);
        chain.push_back(current);
        current = ReadGuest(current, function).parentNode;
    }
    return chain;
}

Node* NextSkippingChildren(const Node* node, const char* function) {
    const Node* current = node;
    std::size_t depth = 0;
    while (current) {
        const Node copy = ReadGuest(current, function);
        if (copy.next) return copy.next;
        if (++depth > MaxTreeSteps) GuestFault_nid_no_patch(function);
        current = copy.parentNode;
    }
    return nullptr;
}

Node* NextInTreeOrder(const Node* node, const char* function) {
    if (Node* first = FirstChildOf(node, function)) return first;
    return NextSkippingChildren(node, function);
}

std::uint32_t BoundaryOffset(const RangeBoundaryPoint& point, const char* function) {
    if (point.offsetInContainer.engaged) return point.offsetInContainer.value;
    if (point.childBeforeBoundary) return NodeIndex(point.childBeforeBoundary, function) + 1;
    return 0;
}

Node* ChildBeforeFor(Node* container, std::uint32_t offset, const char* function) {
    if (!container || offset == 0) return nullptr;
    const Node copy = ReadGuest(container, function);
    if (!(copy.nodeFlags & NodeFlagIsContainerNode)) return nullptr;
    return ChildAt(container, offset - 1, function);
}

std::optional<std::int16_t> ComparePositions(
    const Node* containerA, std::uint32_t offsetA,
    const Node* containerB, std::uint32_t offsetB,
    const char* function) {
    if (!containerA || !containerB) GuestFault_nid_no_patch(function);
    if (containerA == containerB) {
        if (offsetA == offsetB) return 0;
        return offsetA < offsetB ? -1 : 1;
    }

    const std::vector<const Node*> chainA = AncestorChain(containerA, function);
    const std::vector<const Node*> chainB = AncestorChain(containerB, function);
    if (chainA.back() != chainB.back()) return std::nullopt;

    for (std::size_t i = 0; i + 1 < chainA.size(); ++i) {
        if (chainA[i + 1] == containerB) {
            const std::uint32_t childIndex = NodeIndex(chainA[i], function);
            return childIndex < offsetB ? -1 : 1;
        }
    }

    for (std::size_t i = 0; i + 1 < chainB.size(); ++i) {
        if (chainB[i + 1] == containerA) {
            const std::uint32_t childIndex = NodeIndex(chainB[i], function);
            return offsetA <= childIndex ? -1 : 1;
        }
    }

    std::size_t indexA = chainA.size();
    std::size_t indexB = chainB.size();
    while (indexA > 0 && indexB > 0 && chainA[indexA - 1] == chainB[indexB - 1]) {
        --indexA;
        --indexB;
    }
    const std::uint32_t orderA = NodeIndex(chainA[indexA - 1], function);
    const std::uint32_t orderB = NodeIndex(chainB[indexB - 1], function);
    return orderA < orderB ? -1 : 1;
}

std::optional<std::int32_t> CheckNodeWithOffset(const Node* node, std::uint32_t offset, const char* function) {
    const std::int32_t type = NodeTypeOf(node, function);
    if (type == NodeTypeDocumentType) return ExceptionCodeInvalidNodeTypeError;
    if (IsCharacterDataType(type)) {
        const CharacterData data = ReadGuest(static_cast<const CharacterData*>(node), function);
        const std::uint32_t length = data.data ? ReadGuest(data.data, function).length : 0;
        if (offset > length) return ExceptionCodeIndexSizeError;
        return std::nullopt;
    }
    if (offset == 0) return std::nullopt;
    const Node copy = ReadGuest(node, function);
    if (!(copy.nodeFlags & NodeFlagIsContainerNode)) return ExceptionCodeIndexSizeError;
    if (!ChildAt(node, offset - 1, function)) return ExceptionCodeIndexSizeError;
    return std::nullopt;
}

Node* OwnerDocumentFor(Node* container, Node* fallbackDocument, const char* function) {
    const Node* root = RootOf(container, function);
    if (root && NodeTypeOf(root, function) == NodeTypeDocument) return const_cast<Node*>(root);
    return fallbackDocument;
}

Node* CheckNodeBeforeAfter(const Node* node, const char* function) {
    return ReadGuest(node, function).parentNode;
}

void WriteVoidSuccess(RangeExceptionOrVoid* result, const char* function) {
    RangeExceptionOrVoid out{};
    out.hasValue = true;
    WriteGuest(result, out, function);
}

void WriteVoidException(RangeExceptionOrVoid* result, std::int32_t code, const char* function) {
    RangeExceptionOrVoid out{};
    out.exception.code = code;
    out.exception.message = nullptr;
    out.hasValue = false;
    WriteGuest(result, out, function);
}

void WriteInt16Value(ExceptionOrInt16* result, std::int16_t value, const char* function) {
    ExceptionOrInt16 out{};
    out.value = value;
    out.hasValue = true;
    WriteGuest(result, out, function);
}

void WriteInt16Exception(ExceptionOrInt16* result, std::int32_t code, const char* function) {
    ExceptionOrInt16 out{};
    out.exception.code = code;
    out.exception.message = nullptr;
    out.hasValue = false;
    WriteGuest(result, out, function);
}

void WriteBoolValue(ExceptionOrBool* result, bool value, const char* function) {
    ExceptionOrBool out{};
    out.value = value;
    out.hasValue = true;
    WriteGuest(result, out, function);
}

void WriteBoolException(ExceptionOrBool* result, std::int32_t code, const char* function) {
    ExceptionOrBool out{};
    out.exception.code = code;
    out.exception.message = nullptr;
    out.hasValue = false;
    WriteGuest(result, out, function);
}

RangeBoundaryPoint MakeBoundaryPoint(Node* container, std::uint32_t offset, Node* childBefore) {
    RangeBoundaryPoint point{};
    point.containerNode = container;
    point.offsetInContainer.engaged = true;
    point.offsetInContainer.value = offset;
    point.childBeforeBoundary = childBefore;
    return point;
}

struct NodeDelta {
    Node* node{nullptr};
    std::int64_t delta{0};
};

struct BoundaryUpdateRollbackGuard {
    const char* function{nullptr};
    Range* self{nullptr};
    Range previous{};
    Range updated{};
    RangeExceptionOrVoid* result{nullptr};
    RangeExceptionOrVoid previousResult{};
    Node** adoptedSlot{nullptr};
    Node* adoptedContainer{nullptr};
    std::unordered_map<const Range*, PendingRangeRelease>* pendingMap{nullptr};
    std::unordered_map<const Range*, PendingRangeRelease>::iterator pendingIt{};
    bool hasPendingIt{false};
    std::array<OwnedNodeEntry, MaxLedgerNodes> owned{};
    std::size_t ownedCount{0};
    bool resultWriteAttempted{false};
    bool slotWriteAttempted{false};
    bool slotCleared{false};
    bool selfWriteAttempted{false};
    bool active{true};

    bool RestoreAdoptedSlot(bool& observedNull) const {
        observedNull = false;
        if (!slotWriteAttempted || !adoptedSlot) return false;
        try {
            WriteGuest(adoptedSlot, adoptedContainer, function);
            return true;
        } catch (...) {
            Node* observedSlot = nullptr;
            const int savedErrno = errno;
            const bool copied = GuestCopyIn_nid_no_patch(&observedSlot, adoptedSlot, sizeof(Node*));
            errno = savedErrno;
            if (copied && observedSlot == adoptedContainer) return true;
            if (copied && observedSlot == nullptr) observedNull = true;
            return false;
        }
    }

    void RestoreResult() const {
        if (!resultWriteAttempted || !result) return;
        try {
            WriteGuest(result, previousResult, function);
        } catch (...) {
        }
    }

    ~BoundaryUpdateRollbackGuard() {
        if (!active) return;
        const std::array<Node*, RangeReleaseSlotCount> prevSlots = RangeSlotsOf(previous);
        const std::array<Node*, RangeReleaseSlotCount> updSlots = RangeSlotsOf(updated);

        bool selfRestored = true;
        bool haveObserved = false;
        Range observed{};
        if (selfWriteAttempted && self) {
            selfRestored = false;
            try {
                WriteGuest(self, previous, function);
                selfRestored = true;
            } catch (...) {
                const int savedErrno = errno;
                haveObserved = GuestCopyIn_nid_no_patch(&observed, self, sizeof(Range));
                errno = savedErrno;
                if (haveObserved && std::memcmp(&observed, &previous, sizeof(Range)) == 0) {
                    selfRestored = true;
                }
            }
        }

        bool observedSlotNull = false;
        const bool slotRestored = RestoreAdoptedSlot(observedSlotNull);
        if (slotCleared && slotRestored) {
            AdjustOwned(owned, ownedCount, adoptedContainer, -1);
        } else if (!slotCleared && slotWriteAttempted && !slotRestored && observedSlotNull) {
            AdjustOwned(owned, ownedCount, adoptedContainer, 1);
        }
        RestoreResult();

        std::array<OwnedNodeEntry, MaxLedgerNodes> targetOwned{};
        std::size_t targetCount = 0;
        if (selfRestored || !haveObserved) {
            BuildOwnedFromSlots(prevSlots, targetOwned, targetCount);
        } else {
            const std::array<Node*, RangeReleaseSlotCount> obsSlots = RangeSlotsOf(observed);
            for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
                if (obsSlots[i] && (obsSlots[i] == prevSlots[i] || obsSlots[i] == updSlots[i])) {
                    AdjustOwned(targetOwned, targetCount, obsSlots[i], 1);
                }
            }
        }

        std::array<NodeDelta, MaxLedgerNodes> reconcile{};
        std::size_t reconcileCount = 0;
        auto addReconcile = [&](Node* node, std::int64_t change) {
            if (!node || change == 0) return;
            for (std::size_t i = 0; i < reconcileCount; ++i) {
                if (reconcile[i].node == node) {
                    reconcile[i].delta += change;
                    return;
                }
            }
            if (reconcileCount < reconcile.size()) {
                reconcile[reconcileCount++] = NodeDelta{node, change};
            }
        };

        for (std::size_t i = 0; i < targetCount; ++i) {
            addReconcile(targetOwned[i].node, static_cast<std::int64_t>(targetOwned[i].count));
        }
        for (std::size_t i = 0; i < ownedCount; ++i) {
            addReconcile(owned[i].node, -static_cast<std::int64_t>(owned[i].count));
        }

        for (std::size_t i = 0; i < reconcileCount; ++i) {
            if (reconcile[i].delta > 0) {
                try {
                    AddRefCount(reconcile[i].node, static_cast<std::uint64_t>(reconcile[i].delta), function);
                    AdjustOwned(owned, ownedCount, reconcile[i].node, reconcile[i].delta);
                } catch (...) {
                }
            }
        }
        for (std::size_t i = 0; i < reconcileCount; ++i) {
            if (reconcile[i].delta < 0) {
                try {
                    SubRefCount(reconcile[i].node, static_cast<std::uint64_t>(-reconcile[i].delta), true, function);
                    AdjustOwned(owned, ownedCount, reconcile[i].node, reconcile[i].delta);
                } catch (...) {
                }
            }
        }

        if (hasPendingIt && pendingMap) {
            if (!selfRestored || !OwnedMatchesSlots(owned, ownedCount, prevSlots)) {
                pendingIt->second.releasedNodes = {};
                pendingIt->second.mask = 0;
                pendingIt->second.recoveryPending = true;
                pendingIt->second.useOwnedLedger = true;
                pendingIt->second.hasPreviousSnapshot = true;
                pendingIt->second.previousSnapshot = previous;
                pendingIt->second.owned = owned;
                pendingIt->second.ownedCount = ownedCount;
            } else {
                pendingMap->erase(pendingIt);
            }
        }
    }
};

void ApplyBoundaryUpdate(
    RangeExceptionOrVoid* result,
    Range* self,
    const Range& previous,
    const Range& updated,
    Node* adoptedContainer,
    Node** adoptedSlot,
    const char* function) {
    RangeExceptionOrVoid previousResult{};
    if (result) {
        previousResult = ReadGuest(result, function);
        RequireWritableGuest(result, function);
    }
    RequireWritableGuest(self, function);
    if (adoptedSlot) RequireWritableGuest(adoptedSlot, function);

    std::array<NodeDelta, MaxLedgerNodes> deltas{};
    std::size_t deltaCount = 0;
    auto addDelta = [&](Node* node, std::int64_t change) {
        if (!node || change == 0) return;
        for (std::size_t i = 0; i < deltaCount; ++i) {
            if (deltas[i].node == node) {
                deltas[i].delta += change;
                return;
            }
        }
        if (deltaCount < deltas.size()) {
            deltas[deltaCount++] = NodeDelta{node, change};
        }
    };

    auto collectBoundary = [&addDelta](const RangeBoundaryPoint& point, std::int64_t change) {
        addDelta(point.containerNode, change);
        addDelta(point.childBeforeBoundary, change);
    };

    collectBoundary(updated.start, 1);
    collectBoundary(updated.end, 1);
    addDelta(updated.ownerDocument, 1);
    collectBoundary(previous.start, -1);
    collectBoundary(previous.end, -1);
    addDelta(previous.ownerDocument, -1);

    bool adopted = false;
    if (adoptedContainer) {
        const bool inUpdated = updated.start.containerNode == adoptedContainer
            || updated.start.childBeforeBoundary == adoptedContainer
            || updated.end.containerNode == adoptedContainer
            || updated.end.childBeforeBoundary == adoptedContainer
            || updated.ownerDocument == adoptedContainer;
        if (inUpdated) {
            addDelta(adoptedContainer, -1);
            adopted = true;
        }
    }

    for (std::size_t i = 0; i < deltaCount; ++i) {
        if (deltas[i].delta > 0) {
            PreflightRefNodeCount(deltas[i].node, static_cast<std::size_t>(deltas[i].delta), function);
        } else if (deltas[i].delta < 0) {
            NKWebKit::WebCoreAbi::PreflightSubNodeRefCount(
                deltas[i].node,
                static_cast<std::size_t>(-deltas[i].delta),
                function);
        }
    }

    auto& pendingMap = PendingDestructorReleases();
    auto [pendingIt, inserted] = pendingMap.try_emplace(self);
    static_cast<void>(inserted);

    BoundaryUpdateRollbackGuard guard{
        function,
        self,
        previous,
        updated,
        result,
        previousResult,
        adoptedSlot,
        adoptedContainer,
        &pendingMap,
        pendingIt,
        true,
        {},
        0,
        false,
        false,
        false,
        false,
        true};
    BuildOwnedFromSlots(RangeSlotsOf(previous), guard.owned, guard.ownedCount);

    if (result) {
        WriteGuest(result, previousResult, function);
    }

    for (std::size_t i = 0; i < deltaCount; ++i) {
        if (deltas[i].delta > 0) {
            AddRefCount(deltas[i].node, static_cast<std::uint64_t>(deltas[i].delta), function);
            AdjustOwned(guard.owned, guard.ownedCount, deltas[i].node, deltas[i].delta);
        }
    }
    for (std::size_t i = 0; i < deltaCount; ++i) {
        if (deltas[i].delta < 0) {
            NKWebKit::WebCoreAbi::PreflightSubNodeRefCount(
                deltas[i].node,
                static_cast<std::size_t>(-deltas[i].delta),
                function);
        }
    }

    guard.selfWriteAttempted = true;
    WriteGuest(self, updated, function);

    for (std::size_t i = 0; i < deltaCount; ++i) {
        if (deltas[i].delta < 0) {
            const std::uint64_t count = static_cast<std::uint64_t>(-deltas[i].delta);
            SubRefCount(deltas[i].node, count, false, function);
            AdjustOwned(guard.owned, guard.ownedCount, deltas[i].node, deltas[i].delta);
        }
    }

    if (adoptedSlot && adopted) {
        Node* nullNode = nullptr;
        guard.slotWriteAttempted = true;
        WriteGuest(adoptedSlot, nullNode, function);
        guard.slotCleared = true;
        AdjustOwned(guard.owned, guard.ownedCount, adoptedContainer, 1);
    }

    if (result) {
        guard.resultWriteAttempted = true;
        WriteVoidSuccess(result, function);
    }
    pendingMap.erase(pendingIt);
    guard.hasPendingIt = false;
    guard.active = false;
}

void SetStartImpl(
    RangeExceptionOrVoid* result, Range* self, Node* container, std::uint32_t offset,
    Node** adoptedSlot, const char* function) {
    RequireWritableGuest(result, function);
    static_cast<void>(ReadCoherentRange(self, function));
    RequireWritableGuest(self, function);
    if (adoptedSlot) RequireWritableGuest(adoptedSlot, function);

    if (const auto err = CheckNodeWithOffset(container, offset, function)) {
        WriteVoidException(result, *err, function);
        return;
    }

    Node* childBefore = ChildBeforeFor(container, offset, function);
    Node* targetOwnerDoc = OwnerDocumentFor(container, nullptr, function);
    const RangeBoundaryPoint newStart = MakeBoundaryPoint(container, offset, childBefore);

    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range current = ReadCoherentRangeLocked(self, function);
    Range updated = current;
    updated.ownerDocument = targetOwnerDoc ? targetOwnerDoc : current.ownerDocument;
    updated.start = newStart;

    bool collapseEnd = false;
    if (!current.end.containerNode) {
        collapseEnd = true;
    } else {
        const std::uint32_t endOffset = BoundaryOffset(current.end, function);
        const auto cmp = ComparePositions(container, offset, current.end.containerNode, endOffset, function);
        if (!cmp || *cmp > 0) collapseEnd = true;
    }
    if (collapseEnd) updated.end = newStart;

    ApplyBoundaryUpdate(result, self, current, updated, adoptedSlot ? container : nullptr, adoptedSlot, function);
}

void SetEndImpl(
    RangeExceptionOrVoid* result, Range* self, Node* container, std::uint32_t offset,
    Node** adoptedSlot, const char* function) {
    RequireWritableGuest(result, function);
    static_cast<void>(ReadCoherentRange(self, function));
    RequireWritableGuest(self, function);
    if (adoptedSlot) RequireWritableGuest(adoptedSlot, function);

    if (const auto err = CheckNodeWithOffset(container, offset, function)) {
        WriteVoidException(result, *err, function);
        return;
    }

    Node* childBefore = ChildBeforeFor(container, offset, function);
    Node* targetOwnerDoc = OwnerDocumentFor(container, nullptr, function);
    const RangeBoundaryPoint newEnd = MakeBoundaryPoint(container, offset, childBefore);

    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range current = ReadCoherentRangeLocked(self, function);
    Range updated = current;
    updated.ownerDocument = targetOwnerDoc ? targetOwnerDoc : current.ownerDocument;
    updated.end = newEnd;

    bool collapseStart = false;
    if (!current.start.containerNode) {
        collapseStart = true;
    } else {
        const std::uint32_t startOffset = BoundaryOffset(current.start, function);
        const auto cmp = ComparePositions(current.start.containerNode, startOffset, container, offset, function);
        if (!cmp || *cmp > 0) collapseStart = true;
    }
    if (collapseStart) updated.start = newEnd;

    ApplyBoundaryUpdate(result, self, current, updated, adoptedSlot ? container : nullptr, adoptedSlot, function);
}

Node* FirstNodeOf(const Range& range, const char* function) {
    Node* startContainer = range.start.containerNode;
    if (!startContainer) return nullptr;
    if (IsCharacterDataType(NodeTypeOf(startContainer, function))) return startContainer;
    const std::uint32_t startOffset = BoundaryOffset(range.start, function);
    if (Node* child = ChildAt(startContainer, startOffset, function)) return child;
    if (startOffset == 0) return startContainer;
    return NextSkippingChildren(startContainer, function);
}

Node* PastLastNodeOf(const Range& range, const char* function) {
    Node* endContainer = range.end.containerNode;
    if (!endContainer) return nullptr;
    if (IsCharacterDataType(NodeTypeOf(endContainer, function))) return NextSkippingChildren(endContainer, function);
    const std::uint32_t endOffset = BoundaryOffset(range.end, function);
    if (Node* child = ChildAt(endContainer, endOffset, function)) return child;
    return NextSkippingChildren(endContainer, function);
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

struct NodeRefRollbackGuard {
    const char* function{nullptr};
    std::array<OwnedNodeEntry, RangeReleaseSlotCount> acquired{};
    std::size_t count{0};
    bool active{true};
    void Record(Node* node, std::uint64_t refs) {
        if (!node || refs == 0 || count >= acquired.size()) return;
        acquired[count++] = OwnedNodeEntry{node, refs};
    }
    ~NodeRefRollbackGuard() {
        if (!active) return;
        for (std::size_t i = count; i > 0; --i) {
            try {
                SubRefCount(acquired[i - 1].node, acquired[i - 1].count, true, function);
            } catch (...) {
            }
        }
    }
};

struct StringImplGuard {
    StringImpl* ptr{nullptr};
    ~StringImplGuard() {
        if (ptr) {
            try {
                NKWebKit::WtfAbi::Release(ptr);
            } catch (...) {
            }
        }
    }
};

void CompareBoundaryPointsImpl(
    ExceptionOrInt16* result,
    const Range* self,
    std::uint32_t how,
    const Range* sourceRange,
    const char* function) {
    RequireWritableGuest(result, function);
    const auto [lhs, rhs] = ReadCoherentRangePair(self, sourceRange, function);

    const Node* thisContainer = nullptr;
    std::uint32_t thisOffset = 0;
    const Node* sourceContainer = nullptr;
    std::uint32_t sourceOffset = 0;

    switch (how) {
    case RangeCompareStartToStart:
        thisContainer = lhs.start.containerNode;
        thisOffset = BoundaryOffset(lhs.start, function);
        sourceContainer = rhs.start.containerNode;
        sourceOffset = BoundaryOffset(rhs.start, function);
        break;
    case RangeCompareStartToEnd:
        thisContainer = lhs.end.containerNode;
        thisOffset = BoundaryOffset(lhs.end, function);
        sourceContainer = rhs.start.containerNode;
        sourceOffset = BoundaryOffset(rhs.start, function);
        break;
    case RangeCompareEndToEnd:
        thisContainer = lhs.end.containerNode;
        thisOffset = BoundaryOffset(lhs.end, function);
        sourceContainer = rhs.end.containerNode;
        sourceOffset = BoundaryOffset(rhs.end, function);
        break;
    case RangeCompareEndToStart:
        thisContainer = lhs.start.containerNode;
        thisOffset = BoundaryOffset(lhs.start, function);
        sourceContainer = rhs.end.containerNode;
        sourceOffset = BoundaryOffset(rhs.end, function);
        break;
    default:
        WriteInt16Exception(result, ExceptionCodeNotSupportedError, function);
        return;
    }

    const auto cmp = ComparePositions(thisContainer, thisOffset, sourceContainer, sourceOffset, function);
    if (!cmp) {
        WriteInt16Exception(result, ExceptionCodeWrongDocumentError, function);
        return;
    }
    WriteInt16Value(result, *cmp, function);
}

void ReserveGeometrically(std::vector<char16_t>& out, std::size_t needed) {
    if (needed <= out.capacity()) return;
    const std::size_t currentCap = out.capacity();
    const std::size_t doubled = currentCap <= MaxWtfStringCodeUnits / 2
        ? currentCap * 2
        : MaxWtfStringCodeUnits;
    out.reserve(std::min(MaxWtfStringCodeUnits, std::max(needed, doubled)));
}

void AppendTextSlice(
    const Node* node,
    std::uint32_t startOffset,
    std::uint32_t endOffset,
    std::vector<char16_t>& out,
    bool& all8Bit,
    const char* function) {
    const CharacterData data = ReadGuest(static_cast<const CharacterData*>(node), function);
    if (!data.data) return;
    const StringImpl impl = ReadGuest(data.data, function);
    if (impl.length == 0 || startOffset >= impl.length) return;
    const std::uint32_t clampedEnd = std::min(endOffset, impl.length);
    if (clampedEnd <= startOffset) return;
    const std::size_t count = clampedEnd - startOffset;
    if (count > MaxWtfStringCodeUnits || out.size() > MaxWtfStringCodeUnits - count) {
        throw std::length_error("WebCore::Range::toString: string exceeds maximum length");
    }
    const bool is8Bit = (impl.hashAndFlags & StringFlag8Bit) != 0;
    if (is8Bit) {
        unsigned char chunk[TextCopyChunkUnits];
        std::size_t done = 0;
        while (done < count) {
            const std::size_t step = std::min(TextCopyChunkUnits, count - done);
            const auto* src = static_cast<const unsigned char*>(impl.data) + startOffset + done;
            ReadGuestBytes(chunk, src, step, function);
            ReserveGeometrically(out, out.size() + step);
            for (std::size_t i = 0; i < step; ++i) out.push_back(static_cast<char16_t>(chunk[i]));
            done += step;
        }
    } else {
        all8Bit = false;
        char16_t chunk[TextCopyChunkUnits];
        std::size_t done = 0;
        while (done < count) {
            const std::size_t step = std::min(TextCopyChunkUnits, count - done);
            const auto* src = static_cast<const char16_t*>(impl.data) + startOffset + done;
            ReadGuestBytes(chunk, src, step * sizeof(char16_t), function);
            ReserveGeometrically(out, out.size() + step);
            out.insert(out.end(), chunk, chunk + step);
            done += step;
        }
    }
}

}  // namespace

extern "C" {

Range** APS5_VABI _ZN7WebCore5Range6createERNS_8DocumentE(Range** result, Node* document) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadGuest(document, __func__));
    PreflightRefNodeCount(document, 3, __func__);

    void* memory = _ZN3WTF10fastMallocEm(sizeof(Range));
    if (!memory) GuestFault_nid_no_patch(__func__);
    FastMallocGuard guard{memory};

    auto* range = static_cast<Range*>(memory);
    Range constructed{};
    constructed.refCount = 1;
    constructed.ownerDocument = document;
    constructed.start = MakeBoundaryPoint(document, 0, nullptr);
    constructed.end = MakeBoundaryPoint(document, 0, nullptr);

    RequireWritableGuest(range, __func__);
    WriteGuest(range, constructed, __func__);
    NodeRefRollbackGuard refGuard{__func__, {}, 0, true};
    AddRefCount(document, 3, __func__);
    refGuard.Record(document, 3);
    ClearPendingDestructorReleases(range);
    WriteGuest(result, range, __func__);
    refGuard.active = false;
    guard.ptr = nullptr;
    return result;
}

void APS5_VABI _ZN7WebCore5RangeD2Ev(Range* self) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range copy = ReadGuest(self, __func__);
    RequireWritableGuest(self, __func__);

    struct ReleaseSlot {
        std::size_t offset;
        Node* node;
    };

    const ReleaseSlot slots[RangeReleaseSlotCount] = {
        {offsetof(Range, start) + offsetof(RangeBoundaryPoint, containerNode), copy.start.containerNode},
        {offsetof(Range, start) + offsetof(RangeBoundaryPoint, childBeforeBoundary), copy.start.childBeforeBoundary},
        {offsetof(Range, end) + offsetof(RangeBoundaryPoint, containerNode), copy.end.containerNode},
        {offsetof(Range, end) + offsetof(RangeBoundaryPoint, childBeforeBoundary), copy.end.childBeforeBoundary},
        {offsetof(Range, ownerDocument), copy.ownerDocument},
    };

    auto& pendingMap = PendingDestructorReleases();
    if (auto pendingIt = pendingMap.find(self);
        pendingIt != pendingMap.end() && pendingIt->second.useOwnedLedger) {
        auto& pending = pendingIt->second;
        for (std::size_t i = 0; i < pending.ownedCount; ++i) {
            if (pending.owned[i].node && pending.owned[i].count > 0) {
                NKWebKit::WebCoreAbi::PreflightSubNodeRefCount(
                    pending.owned[i].node,
                    static_cast<std::size_t>(pending.owned[i].count),
                    __func__);
            }
        }
        for (std::size_t i = 0; i < pending.ownedCount; ++i) {
            if (pending.owned[i].node && pending.owned[i].count > 0) {
                SubRefCount(pending.owned[i].node, pending.owned[i].count, false, __func__);
                pending.owned[i].count = 0;
            }
        }
        Node* nullNode = nullptr;
        for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
            if (!slots[i].node) continue;
            WriteGuest(RangeNodeSlot(self, slots[i].offset), nullNode, __func__);
        }
        pendingMap.erase(pendingIt);
        return;
    }

    std::uint8_t alreadyReleasedMask = 0;
    if (auto pendingIt = pendingMap.find(self); pendingIt != pendingMap.end()) {
        for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
            const std::uint8_t bit = static_cast<std::uint8_t>(1u << i);
            if ((pendingIt->second.mask & bit) != 0) {
                if (slots[i].node != nullptr && slots[i].node == pendingIt->second.releasedNodes[i]) {
                    alreadyReleasedMask |= bit;
                } else {
                    pendingIt->second.mask = static_cast<std::uint8_t>(pendingIt->second.mask & ~bit);
                    pendingIt->second.releasedNodes[i] = nullptr;
                }
            }
        }
        if (pendingIt->second.mask == 0 && !pendingIt->second.recoveryPending) pendingMap.erase(pendingIt);
    }

    std::vector<NodeDelta> toDeref;
    for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
        if (!slots[i].node) continue;
        if ((alreadyReleasedMask & static_cast<std::uint8_t>(1u << i)) != 0) continue;
        bool found = false;
        for (NodeDelta& entry : toDeref) {
            if (entry.node == slots[i].node) {
                ++entry.delta;
                found = true;
                break;
            }
        }
        if (!found) toDeref.push_back(NodeDelta{slots[i].node, 1});
    }

    for (const NodeDelta& entry : toDeref) {
        NKWebKit::WebCoreAbi::PreflightSubNodeRefCount(entry.node, static_cast<std::size_t>(entry.delta), __func__);
    }

    bool hasAnySlot = false;
    for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
        if (slots[i].node) {
            hasAnySlot = true;
            break;
        }
    }
    if (!hasAnySlot) {
        pendingMap.erase(self);
        return;
    }

    auto [pendingIt, inserted] = pendingMap.try_emplace(self);
    static_cast<void>(inserted);
    struct PendingEntryCleanup {
        std::unordered_map<const Range*, PendingRangeRelease>& map;
        std::unordered_map<const Range*, PendingRangeRelease>::iterator it;
        bool active{true};
        ~PendingEntryCleanup() {
            if (active && it->second.mask == 0 && !it->second.recoveryPending) map.erase(it);
        }
    } pendingCleanup{pendingMap, pendingIt, true};

    Node* nullNode = nullptr;
    for (std::size_t i = 0; i < RangeReleaseSlotCount; ++i) {
        if (!slots[i].node) continue;
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << i);
        const bool alreadyReleased = (alreadyReleasedMask & bit) != 0;
        if (!alreadyReleased) {
            DerefNode(slots[i].node, __func__);
        }
        try {
            WriteGuest(RangeNodeSlot(self, slots[i].offset), nullNode, __func__);
        } catch (...) {
            if (!alreadyReleased) {
                bool restored = false;
                try {
                    AddRefCount(slots[i].node, 1, __func__);
                    restored = true;
                } catch (...) {
                }
                if (!restored) {
                    pendingIt->second.releasedNodes[i] = slots[i].node;
                    pendingIt->second.mask |= bit;
                    pendingIt->second.recoveryPending = true;
                }
            }
            throw;
        }
        if (alreadyReleased) {
            pendingIt->second.mask = static_cast<std::uint8_t>(pendingIt->second.mask & ~bit);
            pendingIt->second.releasedNodes[i] = nullptr;
        }
    }
    pendingMap.erase(pendingIt);
    pendingCleanup.active = false;
}

void APS5_VABI _ZN7WebCore5RangeD1Ev(Range* self) {
    _ZN7WebCore5RangeD2Ev(self);
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(
    RangeExceptionOrVoid* result, Range* self, Node** refNode, std::uint32_t offset) {
    Node* node = ReadGuest(refNode, __func__);
    if (!node) GuestFault_nid_no_patch(__func__);
    SetStartImpl(result, self, node, offset, refNode, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(
    RangeExceptionOrVoid* result, Range* self, Node** refNode, std::uint32_t offset) {
    Node* node = ReadGuest(refNode, __func__);
    if (!node) GuestFault_nid_no_patch(__func__);
    SetEndImpl(result, self, node, offset, refNode, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    Node* parent = CheckNodeBeforeAfter(refNode, __func__);
    if (!parent) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    SetStartImpl(result, self, parent, NodeIndex(refNode, __func__), nullptr, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range13setStartAfterERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    Node* parent = CheckNodeBeforeAfter(refNode, __func__);
    if (!parent) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    SetStartImpl(result, self, parent, NodeIndex(refNode, __func__) + 1, nullptr, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range12setEndBeforeERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    Node* parent = CheckNodeBeforeAfter(refNode, __func__);
    if (!parent) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    SetEndImpl(result, self, parent, NodeIndex(refNode, __func__), nullptr, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range11setEndAfterERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    Node* parent = CheckNodeBeforeAfter(refNode, __func__);
    if (!parent) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    SetEndImpl(result, self, parent, NodeIndex(refNode, __func__) + 1, nullptr, __func__);
    return result;
}

void APS5_VABI _ZN7WebCore5Range8collapseEb(Range* self, bool toStart) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range current = ReadCoherentRangeLocked(self, __func__);
    Range updated = current;
    if (toStart) updated.end = current.start;
    else updated.start = current.end;
    ApplyBoundaryUpdate(nullptr, self, current, updated, nullptr, nullptr, __func__);
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range10selectNodeERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    Node* parent = CheckNodeBeforeAfter(refNode, __func__);
    if (!parent) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    const std::uint32_t index = NodeIndex(refNode, __func__);
    Node* childBefore = ChildBeforeFor(parent, index, __func__);
    Node* targetOwnerDoc = OwnerDocumentFor(parent, nullptr, __func__);

    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range current = ReadCoherentRangeLocked(self, __func__);
    Range updated = current;
    updated.ownerDocument = targetOwnerDoc ? targetOwnerDoc : current.ownerDocument;
    updated.start = MakeBoundaryPoint(parent, index, childBefore);
    updated.end = MakeBoundaryPoint(parent, index + 1, refNode);
    ApplyBoundaryUpdate(result, self, current, updated, nullptr, nullptr, __func__);
    return result;
}

RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(
    RangeExceptionOrVoid* result, Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    static_cast<void>(ReadCoherentRange(self, __func__));
    RequireWritableGuest(self, __func__);
    if (NodeTypeOf(refNode, __func__) == NodeTypeDocumentType) {
        WriteVoidException(result, ExceptionCodeInvalidNodeTypeError, __func__);
        return result;
    }
    const std::uint32_t length = NodeLength(refNode, __func__);
    Node* childBefore = ChildBeforeFor(refNode, length, __func__);
    Node* targetOwnerDoc = OwnerDocumentFor(refNode, nullptr, __func__);

    std::lock_guard<std::mutex> lock(RangeMutex());
    const Range current = ReadCoherentRangeLocked(self, __func__);
    Range updated = current;
    updated.ownerDocument = targetOwnerDoc ? targetOwnerDoc : current.ownerDocument;
    updated.start = MakeBoundaryPoint(refNode, 0, nullptr);
    updated.end = MakeBoundaryPoint(refNode, length, childBefore);
    ApplyBoundaryUpdate(result, self, current, updated, nullptr, nullptr, __func__);
    return result;
}

void APS5_VABI _ZN7WebCore5Range6detachEv(Range* self) {
    RequireReadableGuest(self, sizeof(Range), __func__);
}

Range** APS5_VABI _ZNK7WebCore5Range10cloneRangeEv(Range** result, const Range* self) {
    std::lock_guard<std::mutex> lock(RangeMutex());
    RequireWritableGuest(result, __func__);
    const Range source = ReadCoherentRangeLocked(self, __func__);

    std::array<OwnedNodeEntry, MaxLedgerNodes> toRef{};
    std::size_t toRefCount = 0;
    BuildOwnedFromSlots(RangeSlotsOf(source), toRef, toRefCount);
    for (std::size_t i = 0; i < toRefCount; ++i) {
        PreflightRefNodeCount(toRef[i].node, static_cast<std::size_t>(toRef[i].count), __func__);
    }

    void* memory = _ZN3WTF10fastMallocEm(sizeof(Range));
    if (!memory) GuestFault_nid_no_patch(__func__);
    FastMallocGuard guard{memory};

    auto* cloned = static_cast<Range*>(memory);
    Range copy = source;
    copy.refCount = 1;
    RequireWritableGuest(cloned, __func__);
    WriteGuest(cloned, copy, __func__);

    NodeRefRollbackGuard refGuard{__func__, {}, 0, true};
    for (std::size_t i = 0; i < toRefCount; ++i) {
        AddRefCount(toRef[i].node, toRef[i].count, __func__);
        refGuard.Record(toRef[i].node, toRef[i].count);
    }
    ClearPendingDestructorReleases(cloned);
    WriteGuest(result, cloned, __func__);
    refGuard.active = false;
    guard.ptr = nullptr;
    return result;
}

bool APS5_VABI _ZNK7WebCore5Range19boundaryPointsValidEv(const Range* self) {
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) return false;
    const std::uint32_t startOffset = BoundaryOffset(copy.start, __func__);
    const std::uint32_t endOffset = BoundaryOffset(copy.end, __func__);
    const auto cmp = ComparePositions(copy.start.containerNode, startOffset, copy.end.containerNode, endOffset, __func__);
    return cmp.has_value() && *cmp <= 0;
}

Node* APS5_VABI _ZNK7WebCore5Range9firstNodeEv(const Range* self) {
    const Range copy = ReadCoherentRange(self, __func__);
    return FirstNodeOf(copy, __func__);
}

ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(
    ExceptionOrInt16* result, const Range* self, std::uint32_t how, const Range* sourceRange) {
    CompareBoundaryPointsImpl(result, self, how, sourceRange, __func__);
    return result;
}

ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range32compareBoundaryPointsForBindingsEtRKS0_(
    ExceptionOrInt16* result, const Range* self, std::uint16_t how, const Range* sourceRange) {
    CompareBoundaryPointsImpl(result, self, how, sourceRange, __func__);
    return result;
}

ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range12comparePointERNS_4NodeEj(
    ExceptionOrInt16* result, const Range* self, Node* refNode, std::uint32_t offset) {
    RequireWritableGuest(result, __func__);
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) GuestFault_nid_no_patch(__func__);

    if (RootOf(refNode, __func__) != RootOf(copy.start.containerNode, __func__)) {
        WriteInt16Exception(result, ExceptionCodeWrongDocumentError, __func__);
        return result;
    }

    if (const auto err = CheckNodeWithOffset(refNode, offset, __func__)) {
        WriteInt16Exception(result, *err, __func__);
        return result;
    }

    const auto cmpStart = ComparePositions(
        refNode, offset, copy.start.containerNode, BoundaryOffset(copy.start, __func__), __func__);
    if (!cmpStart) {
        WriteInt16Exception(result, ExceptionCodeWrongDocumentError, __func__);
        return result;
    }
    if (*cmpStart < 0) {
        WriteInt16Value(result, -1, __func__);
        return result;
    }

    const auto cmpEnd = ComparePositions(
        refNode, offset, copy.end.containerNode, BoundaryOffset(copy.end, __func__), __func__);
    if (!cmpEnd) {
        WriteInt16Exception(result, ExceptionCodeWrongDocumentError, __func__);
        return result;
    }
    if (*cmpEnd > 0) {
        WriteInt16Value(result, 1, __func__);
        return result;
    }

    WriteInt16Value(result, 0, __func__);
    return result;
}

ExceptionOrBool* APS5_VABI _ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(
    ExceptionOrBool* result, Range* self, Node* refNode, std::uint32_t offset) {
    RequireWritableGuest(result, __func__);
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) GuestFault_nid_no_patch(__func__);

    if (RootOf(refNode, __func__) != RootOf(copy.start.containerNode, __func__)) {
        WriteBoolValue(result, false, __func__);
        return result;
    }

    if (const auto err = CheckNodeWithOffset(refNode, offset, __func__)) {
        WriteBoolException(result, *err, __func__);
        return result;
    }

    const auto cmpStart = ComparePositions(
        refNode, offset, copy.start.containerNode, BoundaryOffset(copy.start, __func__), __func__);
    if (!cmpStart || *cmpStart < 0) {
        WriteBoolValue(result, false, __func__);
        return result;
    }

    const auto cmpEnd = ComparePositions(
        refNode, offset, copy.end.containerNode, BoundaryOffset(copy.end, __func__), __func__);
    if (!cmpEnd || *cmpEnd > 0) {
        WriteBoolValue(result, false, __func__);
        return result;
    }

    WriteBoolValue(result, true, __func__);
    return result;
}

ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range11compareNodeERNS_4NodeE(
    ExceptionOrInt16* result, const Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) GuestFault_nid_no_patch(__func__);

    const Node* refRoot = RootOf(refNode, __func__);
    if (NodeTypeOf(refRoot, __func__) != NodeTypeDocument) {
        WriteInt16Value(result, RangeCompareNodeBefore, __func__);
        return result;
    }
    const Node* ownerDoc = copy.ownerDocument ? copy.ownerDocument : RootOf(copy.start.containerNode, __func__);
    if (refRoot != ownerDoc) {
        WriteInt16Value(result, RangeCompareNodeBefore, __func__);
        return result;
    }

    Node* parent = ReadGuest(refNode, __func__).parentNode;
    if (!parent) {
        WriteInt16Exception(result, ExceptionCodeNotFoundError, __func__);
        return result;
    }

    const std::uint32_t index = NodeIndex(refNode, __func__);
    const auto cmpStart = ComparePositions(
        parent, index, copy.start.containerNode, BoundaryOffset(copy.start, __func__), __func__);
    if (!cmpStart) {
        WriteInt16Value(result, RangeCompareNodeBefore, __func__);
        return result;
    }
    const auto cmpEnd = ComparePositions(
        parent, index + 1, copy.end.containerNode, BoundaryOffset(copy.end, __func__), __func__);
    if (!cmpEnd) {
        WriteInt16Value(result, RangeCompareNodeBefore, __func__);
        return result;
    }

    const bool nodeBeforeStart = *cmpStart < 0;
    const bool nodeAfterEnd = *cmpEnd > 0;
    if (nodeBeforeStart) {
        WriteInt16Value(result, nodeAfterEnd ? RangeCompareNodeBeforeAndAfter : RangeCompareNodeBefore, __func__);
        return result;
    }
    WriteInt16Value(result, nodeAfterEnd ? RangeCompareNodeAfter : RangeCompareNodeInside, __func__);
    return result;
}

ExceptionOrBool* APS5_VABI _ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(
    ExceptionOrBool* result, const Range* self, Node* refNode) {
    RequireWritableGuest(result, __func__);
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) GuestFault_nid_no_patch(__func__);

    if (RootOf(refNode, __func__) != RootOf(copy.start.containerNode, __func__)) {
        WriteBoolValue(result, false, __func__);
        return result;
    }

    Node* parent = ReadGuest(refNode, __func__).parentNode;
    if (!parent) {
        WriteBoolValue(result, true, __func__);
        return result;
    }

    const std::uint32_t index = NodeIndex(refNode, __func__);
    const auto cmpEnd = ComparePositions(
        parent, index, copy.end.containerNode, BoundaryOffset(copy.end, __func__), __func__);
    const auto cmpStart = ComparePositions(
        parent, index + 1, copy.start.containerNode, BoundaryOffset(copy.start, __func__), __func__);
    const bool intersects = cmpEnd.has_value() && *cmpEnd < 0 && cmpStart.has_value() && *cmpStart > 0;
    WriteBoolValue(result, intersects, __func__);
    return result;
}

bool APS5_VABI _ZNK7WebCore5Range8containsERKS0_(const Range* self, const Range* other) {
    const auto [lhs, rhs] = ReadCoherentRangePair(self, other, __func__);
    if (!lhs.start.containerNode || !lhs.end.containerNode || !rhs.start.containerNode || !rhs.end.containerNode) {
        return false;
    }
    const auto cmpStart = ComparePositions(
        lhs.start.containerNode, BoundaryOffset(lhs.start, __func__),
        rhs.start.containerNode, BoundaryOffset(rhs.start, __func__), __func__);
    if (!cmpStart || *cmpStart > 0) return false;
    const auto cmpEnd = ComparePositions(
        lhs.end.containerNode, BoundaryOffset(lhs.end, __func__),
        rhs.end.containerNode, BoundaryOffset(rhs.end, __func__), __func__);
    return cmpEnd.has_value() && *cmpEnd >= 0;
}

StringImpl** APS5_VABI _ZNK7WebCore5Range8toStringEv(StringImpl** result, const Range* self) {
    RequireWritableGuest(result, __func__);
    const Range copy = ReadCoherentRange(self, __func__);
    if (!copy.start.containerNode || !copy.end.containerNode) GuestFault_nid_no_patch(__func__);

    const std::uint32_t startOffset = BoundaryOffset(copy.start, __func__);
    const std::uint32_t endOffset = BoundaryOffset(copy.end, __func__);

    if (copy.start.containerNode == copy.end.containerNode && startOffset == endOffset) {
        StringImplGuard outGuard{EmptyStringImpl()};
        WriteGuest(result, outGuard.ptr, __func__);
        outGuard.ptr = nullptr;
        return result;
    }

    std::vector<char16_t> collected;
    bool all8Bit = true;

    if (copy.start.containerNode == copy.end.containerNode) {
        if (IsTextType(NodeTypeOf(copy.start.containerNode, __func__))) {
            AppendTextSlice(copy.start.containerNode, startOffset, endOffset, collected, all8Bit, __func__);
        } else {
            Node* pastLast = PastLastNodeOf(copy, __func__);
            std::size_t steps = 0;
            for (Node* node = FirstNodeOf(copy, __func__); node && node != pastLast; node = NextInTreeOrder(node, __func__)) {
                if (++steps > MaxTreeSteps) GuestFault_nid_no_patch(__func__);
                if (IsTextType(NodeTypeOf(node, __func__))) {
                    AppendTextSlice(node, 0, UINT32_MAX, collected, all8Bit, __func__);
                }
            }
        }
    } else {
        Node* pastLast = PastLastNodeOf(copy, __func__);
        std::size_t steps = 0;
        for (Node* node = FirstNodeOf(copy, __func__); node && node != pastLast; node = NextInTreeOrder(node, __func__)) {
            if (++steps > MaxTreeSteps) GuestFault_nid_no_patch(__func__);
            if (IsTextType(NodeTypeOf(node, __func__))) {
                const std::uint32_t sliceStart = (node == copy.start.containerNode) ? startOffset : 0;
                const std::uint32_t sliceEnd = (node == copy.end.containerNode) ? endOffset : UINT32_MAX;
                AppendTextSlice(node, sliceStart, sliceEnd, collected, all8Bit, __func__);
            }
        }
    }

    StringImplGuard outGuard{};
    if (collected.empty()) {
        outGuard.ptr = EmptyStringImpl();
    } else if (all8Bit) {
        void* chars = nullptr;
        outGuard.ptr = CreateUninitialized(static_cast<unsigned>(collected.size()), true, chars);
        auto* dst = static_cast<unsigned char*>(chars);
        for (std::size_t i = 0; i < collected.size(); ++i) dst[i] = static_cast<unsigned char>(collected[i]);
    } else {
        void* chars = nullptr;
        outGuard.ptr = CreateUninitialized(static_cast<unsigned>(collected.size()), false, chars);
        std::memcpy(chars, collected.data(), collected.size() * sizeof(char16_t));
    }

    WriteGuest(result, outGuard.ptr, __func__);
    outGuard.ptr = nullptr;
    return result;
}

}
