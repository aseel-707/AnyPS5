#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/RangeExports.hpp"
#include "prx/libSceNKWebKit/include/TreeWalkerExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using NKWebKit::WebCoreAbi::CharacterData;
using NKWebKit::WebCoreAbi::ContainerNode;
using NKWebKit::WebCoreAbi::ExceptionOrInt16;
using NKWebKit::WebCoreAbi::ExceptionOrNode;
using NKWebKit::WebCoreAbi::RangeExceptionOrVoid;
using NKWebKit::WebCoreAbi::Node;
using NKWebKit::WebCoreAbi::NodeFlagIsContainerNode;
using NKWebKit::WebCoreAbi::NodeFlagIsDocumentNode;
using NKWebKit::WebCoreAbi::NodeFlagIsElementNode;
using NKWebKit::WebCoreAbi::NodeTypeDocument;
using NKWebKit::WebCoreAbi::NodeTypeElement;
using NKWebKit::WebCoreAbi::NodeVtable;
using NKWebKit::WebCoreAbi::Range;
using NKWebKit::WebCoreAbi::TreeWalker;
using NKWebKit::WtfAbi::String;
using NKWebKit::WtfAbi::StringImpl;

constexpr std::uint32_t OneRef = 2;

int failCopyOutAt = -1;
int copyOutCalls = 0;
std::function<void(const void*, std::size_t)> onCopyIn;
std::function<void(void*, std::size_t)> onCopyOut;
std::function<bool(const void*, std::size_t)> shouldFailCopyIn;
std::function<bool(void*, std::size_t)> shouldFailCopyOut;

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "Range fault-injection check failed at line %u\n", location.line());
        std::abort();
    }
}

void ResetFaultInjection() {
    failCopyOutAt = -1;
    copyOutCalls = 0;
    onCopyIn = nullptr;
    onCopyOut = nullptr;
    shouldFailCopyIn = nullptr;
    shouldFailCopyOut = nullptr;
}

template<typename Fn>
void RequireGuestFault(Fn&& fn, std::string_view expectedFunc, std::source_location location = std::source_location::current()) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string_view message = error.what();
        Require(message.find("called with an input the console module faults on") != std::string_view::npos, location);
        Require(message.find(expectedFunc) != std::string_view::npos, location);
        caught = true;
    }
    Require(caught, location);
}

template<typename Fn>
void RequireNotImplemented(Fn&& fn, std::source_location location = std::source_location::current()) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string_view message = error.what();
        Require(message.find("not implemented") != std::string_view::npos, location);
        caught = true;
    }
    Require(caught, location);
}

struct TestNode {
    union {
        ContainerNode container;
        CharacterData characterData;
    };
    std::int32_t type;
};

std::int32_t APS5_VABI TestNodeType(const Node* self) {
    return reinterpret_cast<const TestNode*>(self)->type;
}

const NodeVtable testNodeVtable = [] {
    NodeVtable vtable{};
    vtable.nodeType = TestNodeType;
    return vtable;
}();

class DomFixture {
    std::deque<TestNode> nodes;

public:
    Node* MakeDocument() {
        TestNode& slot = nodes.emplace_back();
        std::memset(&slot, 0, sizeof(slot));
        slot.container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        slot.container.refCountAndParentBit = OneRef * 4;
        slot.container.nodeFlags = NodeFlagIsContainerNode | NodeFlagIsDocumentNode;
        slot.type = NodeTypeDocument;
        return &slot.container;
    }

    Node* MakeElement() {
        TestNode& slot = nodes.emplace_back();
        std::memset(&slot, 0, sizeof(slot));
        slot.container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        slot.container.refCountAndParentBit = OneRef * 4;
        slot.container.nodeFlags = NodeFlagIsContainerNode | NodeFlagIsElementNode;
        slot.type = NodeTypeElement;
        return &slot.container;
    }

    static void Append(Node* parent, Node* child) {
        auto* container = static_cast<ContainerNode*>(parent);
        child->parentNode = container;
        child->previous = container->lastChild;
        child->next = nullptr;
        if (container->lastChild) container->lastChild->next = child;
        else container->firstChild = child;
        container->lastChild = child;
    }
};

bool RangesBitEqual(const Range& lhs, const Range& rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(Range)) == 0;
}

void TestBoundaryEditSetStartCommitOrNothing() {
    for (int failStep = 0;; ++failStep) {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);

        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const Range snapshot = *range;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 99;

        ResetFaultInjection();
        failCopyOutAt = failStep;
        bool faulted = false;
        try {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        } catch (const std::runtime_error& error) {
            const std::string_view message = error.what();
            Require(message.find("called with an input the console module faults on") != std::string_view::npos);
            faulted = true;
        }
        ResetFaultInjection();

        if (!faulted) {
            Require(failStep >= 5);
            Require(ex.hasValue);
            Require(adoptedSlot == nullptr);
            Require(range->ownerDocument == doc2);
            Require(range->start.containerNode == el2 && range->start.offsetInContainer.value == 1 && range->start.childBeforeBoundary == childB);
            Require(range->end.containerNode == el2 && range->end.offsetInContainer.value == 1 && range->end.childBeforeBoundary == childB);
            _ZN7WebCore5RangeD1Ev(range);
            _ZN3WTF8fastFreeEPv(range);
            break;
        }

        Require(RangesBitEqual(*range, snapshot));
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 99);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1) == &ex);
        Require(ex.hasValue);
        Require(adoptedSlot == nullptr);
        Require(range->ownerDocument == doc2);
        Require(range->start.containerNode == el2 && range->start.childBeforeBoundary == childB);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref + OneRef);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref + OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef + 2 * OneRef);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }
}

void TestBoundaryEditSetEndCollapseAndSelectCommitOrNothing() {
    auto runCase = [](const std::function<void(Range*, RangeExceptionOrVoid*, Node**, Node*, Node*)>& action, bool usesAdopted, bool usesResult) {
        for (int failStep = 0;; ++failStep) {
            ResetFaultInjection();
            DomFixture dom;
            Node* doc1 = dom.MakeDocument();
            Node* doc2 = dom.MakeDocument();
            Node* el1 = dom.MakeElement();
            Node* el2 = dom.MakeElement();
            Node* childA = dom.MakeElement();
            Node* childB = dom.MakeElement();
            DomFixture::Append(doc1, el1);
            DomFixture::Append(el1, childA);
            DomFixture::Append(doc2, el2);
            DomFixture::Append(el2, childB);

            Range* range = nullptr;
            Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);

            RangeExceptionOrVoid setupEx{};
            Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

            if (usesAdopted) el2->refCountAndParentBit += OneRef;
            Node* adoptedSlot = el2;
            const Range snapshot = *range;
            const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
            const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
            const std::uint32_t el1Ref = el1->refCountAndParentBit;
            const std::uint32_t el2Ref = el2->refCountAndParentBit;
            const std::uint32_t childARef = childA->refCountAndParentBit;
            const std::uint32_t childBRef = childB->refCountAndParentBit;

            RangeExceptionOrVoid ex{};
            ex.hasValue = false;
            ex.exception.code = 77;

            ResetFaultInjection();
            failCopyOutAt = failStep;
            bool faulted = false;
            try {
                action(range, &ex, &adoptedSlot, el2, childB);
            } catch (const std::runtime_error& error) {
                const std::string_view message = error.what();
                Require(message.find("called with an input the console module faults on") != std::string_view::npos);
                faulted = true;
            }
            ResetFaultInjection();

            if (!faulted) {
                Require(failStep >= 2);
                if (usesResult) Require(ex.hasValue);
                if (usesAdopted) Require(adoptedSlot == nullptr);
                _ZN7WebCore5RangeD1Ev(range);
                _ZN3WTF8fastFreeEPv(range);
                break;
            }

            Require(RangesBitEqual(*range, snapshot));
            if (usesAdopted) Require(adoptedSlot == el2);
            if (usesResult) Require(!ex.hasValue && ex.exception.code == 77);
            Require(doc1->refCountAndParentBit == doc1Ref);
            Require(doc2->refCountAndParentBit == doc2Ref);
            Require(el1->refCountAndParentBit == el1Ref);
            Require(el2->refCountAndParentBit == el2Ref);
            Require(childA->refCountAndParentBit == childARef);
            Require(childB->refCountAndParentBit == childBRef);

            action(range, &ex, &adoptedSlot, el2, childB);
            if (usesResult) Require(ex.hasValue);
            if (usesAdopted) Require(adoptedSlot == nullptr);

            _ZN7WebCore5RangeD1Ev(range);
            _ZN3WTF8fastFreeEPv(range);
        }
    };

    runCase([](Range* range, RangeExceptionOrVoid* ex, Node** slot, Node*, Node*) {
        _ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(ex, range, slot, 1);
    }, true, true);

    runCase([](Range* range, RangeExceptionOrVoid*, Node**, Node*, Node*) {
        _ZN7WebCore5Range8collapseEb(range, true);
    }, false, false);

    runCase([](Range* range, RangeExceptionOrVoid* ex, Node**, Node*, Node* childB) {
        _ZN7WebCore5Range10selectNodeERNS_4NodeE(ex, range, childB);
    }, false, true);

    runCase([](Range* range, RangeExceptionOrVoid* ex, Node**, Node* el2, Node*) {
        _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(ex, range, el2);
    }, false, true);
}

void TestBoundaryEditConcurrentLastRefRollback() {
    ResetFaultInjection();
    DomFixture dom;
    Node* doc1 = dom.MakeDocument();
    Node* doc2 = dom.MakeDocument();
    Node* el1 = dom.MakeElement();
    Node* el2 = dom.MakeElement();
    Node* childA = dom.MakeElement();
    DomFixture::Append(doc1, el1);
    DomFixture::Append(el1, childA);
    DomFixture::Append(doc2, el2);

    Range* range = nullptr;
    Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);

    RangeExceptionOrVoid setupEx{};
    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

    el2->refCountAndParentBit += OneRef;
    Node* adoptedSlot = el2;
    const Range snapshot = *range;
    const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
    const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
    const std::uint32_t el1Ref = el1->refCountAndParentBit;
    const std::uint32_t el2Ref = el2->refCountAndParentBit;
    const std::uint32_t childARef = childA->refCountAndParentBit;

    bool droppedOnce = false;
    onCopyOut = [&](void* dst, std::size_t) {
        if (!droppedOnce && dst == &doc2->refCountAndParentBit) {
            droppedOnce = true;
            childA->refCountAndParentBit = OneRef;
        }
    };

    RangeExceptionOrVoid ex{};
    ex.hasValue = false;
    ex.exception.code = 55;
    RequireNotImplemented([&] {
        _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 0);
    });
    ResetFaultInjection();

    Require(droppedOnce);
    Require(RangesBitEqual(*range, snapshot));
    Require(adoptedSlot == el2);
    Require(!ex.hasValue && ex.exception.code == 55);
    Require(doc1->refCountAndParentBit == doc1Ref);
    Require(doc2->refCountAndParentBit == doc2Ref);
    Require(el1->refCountAndParentBit == el1Ref);
    Require(el2->refCountAndParentBit == el2Ref);
    Require(childA->refCountAndParentBit == OneRef);

    childA->refCountAndParentBit = childARef;
    _ZN7WebCore5RangeD1Ev(range);
    _ZN3WTF8fastFreeEPv(range);
}

void TestDestructionRecordsCompletedReleasesAcrossRetries() {
    for (int failStep = 0;; ++failStep) {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc = dom.MakeDocument();
        Node* elA = dom.MakeElement();
        Node* elB = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc, elA);
        DomFixture::Append(elA, childA);
        DomFixture::Append(doc, elB);
        DomFixture::Append(elB, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc) == &range && range != nullptr);

        RangeExceptionOrVoid ex{};
        elA->refCountAndParentBit += OneRef;
        Node* startRef = elA;
        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &startRef, 1) == &ex && ex.hasValue);
        elB->refCountAndParentBit += OneRef;
        Node* endRef = elB;
        Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &endRef, 1) == &ex && ex.hasValue);

        Require(range->start.containerNode == elA);
        Require(range->start.childBeforeBoundary == childA);
        Require(range->end.containerNode == elB);
        Require(range->end.childBeforeBoundary == childB);
        Require(range->ownerDocument == doc);

        const std::uint32_t docRef = doc->refCountAndParentBit;
        const std::uint32_t elARef = elA->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t elBRef = elB->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        ResetFaultInjection();
        failCopyOutAt = failStep;
        bool faulted = false;
        try {
            _ZN7WebCore5RangeD2Ev(range);
        } catch (const std::runtime_error& error) {
            const std::string_view message = error.what();
            Require(message.find("called with an input the console module faults on") != std::string_view::npos);
            faulted = true;
        }
        ResetFaultInjection();

        if (!faulted) {
            Require(failStep == 10);
            Require(range->start.containerNode == nullptr);
            Require(range->start.childBeforeBoundary == nullptr);
            Require(range->end.containerNode == nullptr);
            Require(range->end.childBeforeBoundary == nullptr);
            Require(range->ownerDocument == nullptr);
            Require(doc->refCountAndParentBit == docRef - OneRef);
            Require(elA->refCountAndParentBit == elARef - OneRef);
            Require(childA->refCountAndParentBit == childARef - OneRef);
            Require(elB->refCountAndParentBit == elBRef - OneRef);
            Require(childB->refCountAndParentBit == childBRef - OneRef);
            _ZN3WTF8fastFreeEPv(range);
            break;
        }

        const auto expectMatchesSlot = [](Node* slotValue, std::uint32_t currentRef, std::uint32_t initialRef) {
            if (slotValue == nullptr) Require(currentRef == initialRef - OneRef);
            else Require(currentRef == initialRef);
        };
        expectMatchesSlot(range->start.containerNode, elA->refCountAndParentBit, elARef);
        expectMatchesSlot(range->start.childBeforeBoundary, childA->refCountAndParentBit, childARef);
        expectMatchesSlot(range->end.containerNode, elB->refCountAndParentBit, elBRef);
        expectMatchesSlot(range->end.childBeforeBoundary, childB->refCountAndParentBit, childBRef);
        expectMatchesSlot(range->ownerDocument, doc->refCountAndParentBit, docRef);

        _ZN7WebCore5RangeD2Ev(range);
        Require(range->start.containerNode == nullptr);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->end.childBeforeBoundary == nullptr);
        Require(range->ownerDocument == nullptr);
        Require(doc->refCountAndParentBit == docRef - OneRef);
        Require(elA->refCountAndParentBit == elARef - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(elB->refCountAndParentBit == elBRef - OneRef);
        Require(childB->refCountAndParentBit == childBRef - OneRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(doc->refCountAndParentBit == docRef - OneRef);
        Require(elA->refCountAndParentBit == elARef - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(elB->refCountAndParentBit == elBRef - OneRef);
        Require(childB->refCountAndParentBit == childBRef - OneRef);

        _ZN3WTF8fastFreeEPv(range);
    }
}

void TestDestructionDuplicateNodePartialFailureAndRetry() {
    for (int failStep = 0;; ++failStep) {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc = dom.MakeDocument();

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc) == &range && range != nullptr);
        const std::uint32_t docRef = doc->refCountAndParentBit;

        ResetFaultInjection();
        failCopyOutAt = failStep;
        bool faulted = false;
        try {
            _ZN7WebCore5RangeD1Ev(range);
        } catch (const std::runtime_error&) {
            faulted = true;
        }
        ResetFaultInjection();

        if (!faulted) {
            Require(failStep == 6);
            Require(doc->refCountAndParentBit == docRef - 3 * OneRef);
            Require(range->start.containerNode == nullptr);
            Require(range->end.containerNode == nullptr);
            Require(range->ownerDocument == nullptr);
            _ZN3WTF8fastFreeEPv(range);
            break;
        }

        std::uint32_t cleared = 0;
        if (range->start.containerNode == nullptr) ++cleared;
        if (range->end.containerNode == nullptr) ++cleared;
        if (range->ownerDocument == nullptr) ++cleared;
        Require(doc->refCountAndParentBit == docRef - cleared * OneRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(doc->refCountAndParentBit == docRef - 3 * OneRef);
        Require(range->start.containerNode == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->ownerDocument == nullptr);

        _ZN3WTF8fastFreeEPv(range);
    }
}

void TestBoundaryEditResultWriteAndRangeRestoreBothFailKeepsConsistentOwnership() {
    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const Range snapshot = *range;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 88;

        bool failedResult = false;
        bool touchedRange = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &ex && bytes == sizeof(RangeExceptionOrVoid)) {
                failedResult = true;
                return true;
            }
            if (dst == range && bytes == sizeof(Range)) {
                touchedRange = true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(failedResult && !touchedRange);
        Require(!ex.hasValue && ex.exception.code == 88);
        Require(adoptedSlot == el2);
        Require(RangesBitEqual(*range, snapshot));
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const Range snapshot = *range;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 77;

        bool injectedPartialWrite = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (!injectedPartialWrite && dst == range && bytes == sizeof(Range)) {
                injectedPartialWrite = true;
                std::memset(dst, 0xCC, 16);
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(injectedPartialWrite);
        Require(RangesBitEqual(*range, snapshot));
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 77);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 88;

        int rangeWriteFailures = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteFailures;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteFailures == 2);
        Require(range->ownerDocument == doc1);
        Require(range->start.containerNode == el1);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == el1);
        Require(range->end.childBeforeBoundary == childA);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 88);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1) == &ex && ex.hasValue);
        Require(adoptedSlot == nullptr);
        Require(range->ownerDocument == doc2);
        Require(range->start.containerNode == el2);
        Require(range->start.childBeforeBoundary == childB);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 89;

        int rangeWriteCalls = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                if (rangeWriteCalls == 1) {
                    range->ownerDocument = doc2;
                }
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2);
        Require(range->ownerDocument == doc2);
        Require(range->start.containerNode == el1);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == el1);
        Require(range->end.childBeforeBoundary == childA);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 89);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref + OneRef);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        ExceptionOrInt16 cmpResult{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");
        StringImpl* textResult = nullptr;
        RequireGuestFault([&] {
            _ZNK7WebCore5Range8toStringEv(&textResult, range);
        }, "_ZNK7WebCore5Range8toStringEv");

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->ownerDocument == nullptr);
        Require(range->start.containerNode == nullptr);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->end.childBeforeBoundary == nullptr);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 91;

        int rangeWriteCalls = 0;
        int slotWriteCalls = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &adoptedSlot && bytes == sizeof(Node*)) {
                ++slotWriteCalls;
                return true;
            }
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                if (rangeWriteCalls == 1) {
                    range->ownerDocument = doc2;
                }
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2 && slotWriteCalls == 0);
        Require(range->ownerDocument == doc2);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 91);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref + OneRef);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 92;

        int rangeWriteCalls = 0;
        int el1RefWriteCalls = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &el1->refCountAndParentBit && bytes == sizeof(std::uint32_t)) {
                ++el1RefWriteCalls;
                return true;
            }
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                if (rangeWriteCalls == 1) {
                    range->ownerDocument = doc2;
                }
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2 && el1RefWriteCalls == 0);
        Require(range->ownerDocument == doc2);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 92);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref + OneRef);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        ExceptionOrInt16 cmpResult{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->ownerDocument == nullptr);
        Require(range->start.containerNode == nullptr);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->end.childBeforeBoundary == nullptr);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);

        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const Range snapshot = *range;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 96;

        int resultWriteCalls = 0;
        int rangeWriteCalls = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &ex && bytes == sizeof(RangeExceptionOrVoid)) {
                ++resultWriteCalls;
                return resultWriteCalls >= 2;
            }
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2);
        Require(resultWriteCalls == 1);
        Require(!ex.hasValue && ex.exception.code == 96);
        Require(RangesBitEqual(*range, snapshot));
        Require(adoptedSlot == el2);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;
        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 93;

        int rangeWriteCalls = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                return true;
            }
            return false;
        };
        shouldFailCopyIn = [&](const void* src, std::size_t bytes) {
            return rangeWriteCalls >= 2 && src == range && bytes == sizeof(Range);
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");

        ExceptionOrInt16 cmpWhileUnreadable{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpWhileUnreadable, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 93);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        ExceptionOrInt16 cmpResult{};
        Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA) == &cmpResult);
        Require(cmpResult.hasValue && cmpResult.value == 3);

        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1) == &ex);
        Require(ex.hasValue);
        Require(adoptedSlot == nullptr);
        Require(range->ownerDocument == doc2);
        Require(range->start.containerNode == el2 && range->start.childBeforeBoundary == childB);
        Require(range->end.containerNode == el2 && range->end.childBeforeBoundary == childB);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref + OneRef);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref + OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef + 2 * OneRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->ownerDocument == nullptr);
        Require(range->start.containerNode == nullptr);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->end.childBeforeBoundary == nullptr);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 94;

        int rangeWriteCalls = 0;
        bool failedChildBSub = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == range && bytes == sizeof(Range)) {
                ++rangeWriteCalls;
                if (rangeWriteCalls == 1) {
                    range->ownerDocument = doc2;
                }
                return true;
            }
            if (rangeWriteCalls >= 2 && dst == &childB->refCountAndParentBit) {
                failedChildBSub = true;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(rangeWriteCalls == 2 && failedChildBSub);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 94);
        Require(childB->refCountAndParentBit == childBRef + 2 * OneRef);

        ExceptionOrInt16 cmpResult{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->ownerDocument == nullptr);
        Require(range->start.containerNode == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(childB->refCountAndParentBit == childBRef);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 95;

        bool failedRangeWrite = false;
        bool failedSurplusSub = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == range && bytes == sizeof(Range) && !failedRangeWrite) {
                failedRangeWrite = true;
                return true;
            }
            if (failedRangeWrite && dst == &childB->refCountAndParentBit) {
                failedSurplusSub = true;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(failedRangeWrite && failedSurplusSub);
        Require(range->ownerDocument == doc1);
        Require(range->start.containerNode == el1);
        Require(range->end.containerNode == el1);
        Require(range->end.childBeforeBoundary == childA);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 95);
        Require(childB->refCountAndParentBit == childBRef + 2 * OneRef);

        ExceptionOrInt16 cmpResult{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");
        RangeExceptionOrVoid beforeResult{};
        RequireGuestFault([&] {
            _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&beforeResult, range, childA);
        }, "_ZN7WebCore5Range14setStartBeforeERNS_4NodeE");

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->ownerDocument == nullptr);
        Require(range->start.containerNode == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(doc1->refCountAndParentBit == doc1Ref - OneRef);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref - 2 * OneRef);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(childB->refCountAndParentBit == childBRef);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 90;

        int slotWrites = 0;
        bool failedRangeWrite = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &adoptedSlot && bytes == sizeof(Node*)) {
                ++slotWrites;
                return true;
            }
            if (dst == range && bytes == sizeof(Range) && !failedRangeWrite) {
                failedRangeWrite = true;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(failedRangeWrite && slotWrites == 0);
        Require(range->ownerDocument == doc1);
        Require(range->start.containerNode == el1);
        Require(range->end.containerNode == el1);
        Require(range->end.childBeforeBoundary == childA);
        Require(adoptedSlot == el2);
        Require(!ex.hasValue && ex.exception.code == 90);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1) == &ex);
        Require(ex.hasValue);
        Require(adoptedSlot == nullptr);
        Require(range->ownerDocument == doc2);
        Require(range->start.containerNode == el2 && range->start.childBeforeBoundary == childB);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc1 = dom.MakeDocument();
        Node* doc2 = dom.MakeDocument();
        Node* el1 = dom.MakeElement();
        Node* el2 = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc1, el1);
        DomFixture::Append(el1, childA);
        DomFixture::Append(doc2, el2);
        DomFixture::Append(el2, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc1) == &range && range != nullptr);
        RangeExceptionOrVoid setupEx{};
        Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&setupEx, range, childA) == &setupEx && setupEx.hasValue);

        el2->refCountAndParentBit += OneRef;
        Node* adoptedSlot = el2;
        const std::uint32_t doc1Ref = doc1->refCountAndParentBit;
        const std::uint32_t doc2Ref = doc2->refCountAndParentBit;
        const std::uint32_t el1Ref = el1->refCountAndParentBit;
        const std::uint32_t el2Ref = el2->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        RangeExceptionOrVoid ex{};
        ex.hasValue = false;
        ex.exception.code = 97;

        int slotWrites = 0;
        int resultWrites = 0;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &adoptedSlot && bytes == sizeof(Node*)) {
                ++slotWrites;
                return slotWrites >= 2;
            }
            if (dst == &ex && bytes == sizeof(RangeExceptionOrVoid)) {
                ++resultWrites;
                return resultWrites >= 2;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &adoptedSlot, 1);
        }, "_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj");
        ResetFaultInjection();

        Require(slotWrites == 2 && resultWrites >= 2);
        Require(range->ownerDocument == doc1);
        Require(range->start.containerNode == el1);
        Require(range->end.containerNode == el1);
        Require(range->end.childBeforeBoundary == childA);
        Require(adoptedSlot == nullptr);
        Require(!ex.hasValue && ex.exception.code == 97);
        Require(doc1->refCountAndParentBit == doc1Ref);
        Require(doc2->refCountAndParentBit == doc2Ref);
        Require(el1->refCountAndParentBit == el1Ref);
        Require(el2->refCountAndParentBit == el2Ref - OneRef);
        Require(childA->refCountAndParentBit == childARef);
        Require(childB->refCountAndParentBit == childBRef);

        _ZN7WebCore5RangeD1Ev(range);
        _ZN3WTF8fastFreeEPv(range);
    }
}

void TestDestructionSlotClearAndRefRestoreBothFailDoesNotDoubleDerefOnRetry() {
    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc = dom.MakeDocument();
        Node* elA = dom.MakeElement();
        Node* elB = dom.MakeElement();
        Node* childA = dom.MakeElement();
        Node* childB = dom.MakeElement();
        DomFixture::Append(doc, elA);
        DomFixture::Append(elA, childA);
        DomFixture::Append(doc, elB);
        DomFixture::Append(elB, childB);

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc) == &range && range != nullptr);

        RangeExceptionOrVoid ex{};
        elA->refCountAndParentBit += OneRef;
        Node* startRef = elA;
        Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &startRef, 1) == &ex && ex.hasValue);
        elB->refCountAndParentBit += OneRef;
        Node* endRef = elB;
        Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range, &endRef, 1) == &ex && ex.hasValue);

        const std::uint32_t docRef = doc->refCountAndParentBit;
        const std::uint32_t elARef = elA->refCountAndParentBit;
        const std::uint32_t childARef = childA->refCountAndParentBit;
        const std::uint32_t elBRef = elB->refCountAndParentBit;
        const std::uint32_t childBRef = childB->refCountAndParentBit;

        bool failedSlotClear = false;
        bool failedRefRestore = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t) {
            if (dst == &range->end.containerNode) {
                failedSlotClear = true;
                return true;
            }
            if (failedSlotClear && dst == &elB->refCountAndParentBit) {
                failedRefRestore = true;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5RangeD2Ev(range);
        }, "_ZN7WebCore5RangeD2Ev");
        ResetFaultInjection();

        Require(failedSlotClear && failedRefRestore);
        Require(range->start.containerNode == nullptr);
        Require(range->start.childBeforeBoundary == nullptr);
        Require(range->end.containerNode == elB);
        Require(range->end.childBeforeBoundary == childB);
        Require(range->ownerDocument == doc);
        Require(elA->refCountAndParentBit == elARef - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(elB->refCountAndParentBit == elBRef - OneRef);
        Require(childB->refCountAndParentBit == childBRef);
        Require(doc->refCountAndParentBit == docRef);

        ExceptionOrInt16 cmpResult{};
        RequireGuestFault([&] {
            _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmpResult, range, childA);
        }, "_ZNK7WebCore5Range11compareNodeERNS_4NodeE");
        StringImpl* textResult = nullptr;
        RequireGuestFault([&] {
            _ZNK7WebCore5Range8toStringEv(&textResult, range);
        }, "_ZNK7WebCore5Range8toStringEv");
        RangeExceptionOrVoid beforeResult{};
        RequireGuestFault([&] {
            _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&beforeResult, range, childA);
        }, "_ZN7WebCore5Range14setStartBeforeERNS_4NodeE");

        shouldFailCopyOut = [&](void* dst, std::size_t) {
            return dst == &range->end.containerNode;
        };
        RequireGuestFault([&] {
            _ZN7WebCore5RangeD2Ev(range);
        }, "_ZN7WebCore5RangeD2Ev");
        ResetFaultInjection();

        Require(range->end.containerNode == elB);
        Require(elB->refCountAndParentBit == elBRef - OneRef);

        _ZN7WebCore5RangeD2Ev(range);
        Require(range->end.containerNode == nullptr);
        Require(range->end.childBeforeBoundary == nullptr);
        Require(range->ownerDocument == nullptr);
        Require(elA->refCountAndParentBit == elARef - OneRef);
        Require(childA->refCountAndParentBit == childARef - OneRef);
        Require(elB->refCountAndParentBit == elBRef - OneRef);
        Require(childB->refCountAndParentBit == childBRef - OneRef);
        Require(doc->refCountAndParentBit == docRef - OneRef);
        _ZN3WTF8fastFreeEPv(range);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* doc = dom.MakeDocument();

        Range* range = nullptr;
        Require(_ZN7WebCore5Range6createERNS_8DocumentE(&range, doc) == &range && range != nullptr);
        const std::uint32_t docRef = doc->refCountAndParentBit;

        bool failedSlotClear = false;
        bool failedRefRestore = false;
        ResetFaultInjection();
        shouldFailCopyOut = [&](void* dst, std::size_t) {
            if (dst == &range->end.containerNode) {
                failedSlotClear = true;
                return true;
            }
            if (failedSlotClear && dst == &doc->refCountAndParentBit) {
                failedRefRestore = true;
                return true;
            }
            return false;
        };

        RequireGuestFault([&] {
            _ZN7WebCore5RangeD1Ev(range);
        }, "_ZN7WebCore5RangeD2Ev");
        ResetFaultInjection();

        Require(failedSlotClear && failedRefRestore);
        Require(range->start.containerNode == nullptr);
        Require(range->end.containerNode == doc);
        Require(range->ownerDocument == doc);
        Require(doc->refCountAndParentBit == docRef - 2 * OneRef);

        _ZN7WebCore5RangeD1Ev(range);
        Require(range->start.containerNode == nullptr);
        Require(range->end.containerNode == nullptr);
        Require(range->ownerDocument == nullptr);
        Require(doc->refCountAndParentBit == docRef - 3 * OneRef);
        _ZN3WTF8fastFreeEPv(range);
    }
}

void TestTreeWalkerSetCurrentNodeAndUnwindFaults() {
    {
        ResetFaultInjection();
        DomFixture dom;
        Node* root = dom.MakeElement();
        Node* target = dom.MakeElement();
        root->refCountAndParentBit = OneRef;
        const std::uint32_t targetRef = target->refCountAndParentBit;

        TreeWalker walker{};
        walker.refCount = 1;
        walker.root = root;
        walker.current = root;
        walker.whatToShow = 0xFFFFFFFFu;

        RequireNotImplemented([&] {
            _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, target);
        });
        Require(walker.current == root);
        Require(root->refCountAndParentBit == OneRef);
        Require(target->refCountAndParentBit == targetRef);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* root = dom.MakeElement();
        Node* target = dom.MakeElement();
        const std::uint32_t rootRef = root->refCountAndParentBit;
        const std::uint32_t targetRef = target->refCountAndParentBit;

        TreeWalker walker{};
        walker.refCount = 1;
        walker.root = root;
        walker.current = root;
        walker.whatToShow = 0xFFFFFFFFu;

        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            return dst == &target->refCountAndParentBit && bytes == sizeof(std::uint32_t);
        };
        RequireGuestFault([&] {
            _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, target);
        }, "_ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE");
        ResetFaultInjection();

        Require(walker.current == root);
        Require(root->refCountAndParentBit == rootRef);
        Require(target->refCountAndParentBit == targetRef);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* root = dom.MakeElement();
        Node* target = dom.MakeElement();
        Node* third = dom.MakeElement();
        const std::uint32_t rootRef = root->refCountAndParentBit;
        const std::uint32_t targetRef = target->refCountAndParentBit;
        const std::uint32_t thirdRef = third->refCountAndParentBit;

        TreeWalker walker{};
        walker.refCount = 1;
        walker.root = root;
        walker.current = root;
        walker.whatToShow = 0xFFFFFFFFu;

        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            return dst == &root->refCountAndParentBit && bytes == sizeof(std::uint32_t);
        };
        RequireGuestFault([&] {
            _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, target);
        }, "_ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE");
        ResetFaultInjection();

        Require(walker.current == target);
        Require(target->refCountAndParentBit == targetRef + OneRef);
        Require(root->refCountAndParentBit == rootRef);

        _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, third);
        Require(walker.current == third);
        Require(root->refCountAndParentBit == rootRef - OneRef);
        Require(target->refCountAndParentBit == targetRef);
        Require(third->refCountAndParentBit == thirdRef + OneRef);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* root = dom.MakeElement();
        Node* child = dom.MakeElement();
        DomFixture::Append(root, child);
        root->refCountAndParentBit = OneRef;
        const std::uint32_t childRef = child->refCountAndParentBit;

        TreeWalker walker{};
        walker.refCount = 1;
        walker.root = root;
        walker.current = root;
        walker.whatToShow = 0xFFFFFFFFu;

        int childWriteCalls = 0;
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &child->refCountAndParentBit && bytes == sizeof(std::uint32_t)) {
                ++childWriteCalls;
                return childWriteCalls >= 2;
            }
            return false;
        };

        ExceptionOrNode result{};
        RequireNotImplemented([&] {
            _ZN7WebCore10TreeWalker10firstChildEv(&result, &walker);
        });
        ResetFaultInjection();

        Require(childWriteCalls == 2);
        Require(walker.current == root);
        Require(root->refCountAndParentBit == OneRef);
        Require(child->refCountAndParentBit == childRef + OneRef);

        _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, root);
        Require(walker.current == root);
        Require(root->refCountAndParentBit == OneRef);
        Require(child->refCountAndParentBit == childRef);
    }

    {
        ResetFaultInjection();
        DomFixture dom;
        Node* root = dom.MakeElement();
        Node* child = dom.MakeElement();
        DomFixture::Append(root, child);
        const std::uint32_t rootRef = root->refCountAndParentBit;
        const std::uint32_t childRef = child->refCountAndParentBit;

        TreeWalker walker{};
        walker.refCount = 1;
        walker.root = root;
        walker.current = root;
        walker.whatToShow = 0xFFFFFFFFu;

        int childWriteCalls = 0;
        shouldFailCopyOut = [&](void* dst, std::size_t bytes) {
            if (dst == &root->refCountAndParentBit && bytes == sizeof(std::uint32_t)) {
                return true;
            }
            if (dst == &child->refCountAndParentBit && bytes == sizeof(std::uint32_t)) {
                ++childWriteCalls;
                return childWriteCalls >= 2;
            }
            return false;
        };

        ExceptionOrNode result{};
        RequireGuestFault([&] {
            _ZN7WebCore10TreeWalker10firstChildEv(&result, &walker);
        }, "DerefNode");
        ResetFaultInjection();

        Require(childWriteCalls == 2);
        Require(walker.current == root);
        Require(root->refCountAndParentBit == rootRef);
        Require(child->refCountAndParentBit == childRef + OneRef);

        Require(_ZN7WebCore10TreeWalker10firstChildEv(&result, &walker) == &result && result.hasValue && result.value == child);
        Require(walker.current == child);
        Require(root->refCountAndParentBit == rootRef - OneRef);
        Require(child->refCountAndParentBit == childRef + OneRef);
    }
}

}  // namespace

extern "C" {

[[noreturn]] void GuestFaultAt_nid_no_patch(const char* funcName, const char*, int) {
    throw std::runtime_error(std::string(funcName) + " called with an input the console module faults on");
}

bool GuestReadable_nid_no_patch(const void* source, std::size_t) {
    return source != nullptr;
}

bool GuestWritable_nid_no_patch(void* destination, std::size_t) {
    return destination != nullptr;
}

bool GuestExecutableAddress_nid_no_patch(std::uintptr_t address) {
    return address != 0;
}

bool GuestCopyIn_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    if (!destination || !source) return false;
    if (shouldFailCopyIn && shouldFailCopyIn(source, bytes)) return false;
    if (onCopyIn) onCopyIn(source, bytes);
    std::memcpy(destination, source, bytes);
    return true;
}

bool GuestCopyOut_nid_no_patch(void* destination, const void* source, std::size_t bytes) {
    if (!destination || !source) return false;
    if (shouldFailCopyOut && shouldFailCopyOut(destination, bytes)) return false;
    const int step = copyOutCalls++;
    if (failCopyOutAt >= 0 && step == failCopyOutAt) {
        failCopyOutAt = -1;
        return false;
    }
    std::memcpy(destination, source, bytes);
    if (onCopyOut) onCopyOut(destination, bytes);
    return true;
}

int APS5_VABI _ZN7WebCore4Node14removedLastRefEv() {
    throw std::runtime_error("_ZN7WebCore4Node14removedLastRefEv is not implemented");
}

void* APS5_VABI _ZN3WTF10fastMallocEm(std::size_t bytes) {
    return std::malloc(bytes);
}

void APS5_VABI _ZN3WTF8fastFreeEPv(void* ptr) {
    std::free(ptr);
}

String APS5_VABI _ZN3WTF10StringImpl6createEPKhj(const unsigned char*, unsigned) {
    return String{nullptr};
}

}  // extern "C"

namespace GuestArena {

extern "C" {

bool GuestArenaBeginHostWrite_nid_postfix(void* pointer, std::size_t) {
    return pointer != nullptr;
}

void GuestArenaEndHostWrite_nid_postfix(void*, std::size_t) {
}

}  // extern "C"

}  // namespace GuestArena

namespace NKWebKit::WtfAbi {

StringImpl* EmptyStringImpl() {
    return nullptr;
}

StringImpl* CreateUninitialized(unsigned, bool, void*& data) {
    data = nullptr;
    return nullptr;
}

void Release(StringImpl*) {
}

}  // namespace NKWebKit::WtfAbi

int main() {
    TestBoundaryEditSetStartCommitOrNothing();
    TestBoundaryEditSetEndCollapseAndSelectCommitOrNothing();
    TestBoundaryEditConcurrentLastRefRollback();
    TestBoundaryEditResultWriteAndRangeRestoreBothFailKeepsConsistentOwnership();
    TestDestructionRecordsCompletedReleasesAcrossRetries();
    TestDestructionDuplicateNodePartialFailureAndRetry();
    TestDestructionSlotClearAndRefRestoreBothFailDoesNotDoubleDerefOnRetry();
    TestTreeWalkerSetCurrentNodeAndUnwindFaults();
    return 0;
}
