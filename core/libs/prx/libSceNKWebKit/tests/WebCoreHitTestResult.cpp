#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using NKWebKit::WebCoreAbi::ContainerNode;
using NKWebKit::WebCoreAbi::DocumentOffsetFrame;
using NKWebKit::WebCoreAbi::Frame;
using NKWebKit::WebCoreAbi::HitTestNodeSet;
using NKWebKit::WebCoreAbi::HitTestNodeSetNode;
using NKWebKit::WebCoreAbi::HitTestResult;
using NKWebKit::WebCoreAbi::LegacyHitTestLocation;
using NKWebKit::WebCoreAbi::Node;
using NKWebKit::WebCoreAbi::NodeFlagIsContainerNode;
using NKWebKit::WebCoreAbi::NodeFlagIsElementNode;
using NKWebKit::WebCoreAbi::TreeScope;
using NKWebKit::WebCoreAbi::WeakPtrImpl;

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "WebCoreHitTestResult check failed at line %u\n", location.line());
        std::fflush(stderr);
        std::_Exit(1);
    }
}

template <typename Fn>
void RequireInvalidArgument(Fn&& fn, std::string_view expectedSubstring, int testErrno, std::source_location location = std::source_location::current()) {
    errno = testErrno;
    bool caught = false;
    std::string message;
    try {
        fn();
    } catch (const std::invalid_argument& error) {
        caught = true;
        message = error.what();
    }
    Require(caught, location);
    Require(message.find(expectedSubstring) != std::string::npos, location);
    Require(errno == testErrno, location);
}

Node MakeNode(std::uint32_t flags, std::uint32_t refCount = 4u, ContainerNode* parent = nullptr, void* treeScope = nullptr) {
    Node node{};
    node.refCountAndParentBit = refCount;
    node.nodeFlags = flags;
    node.parentNode = parent;
    node.treeScope = treeScope;
    return node;
}

ContainerNode MakeContainer(std::uint32_t flags, std::uint32_t refCount = 4u, ContainerNode* parent = nullptr, void* treeScope = nullptr) {
    ContainerNode node{};
    node.refCountAndParentBit = refCount;
    node.nodeFlags = flags;
    node.parentNode = parent;
    node.treeScope = treeScope;
    return node;
}

void TestDefaultConstructors() {
    const auto ctors = {&_ZN7WebCore13HitTestResultC1Ev, &_ZN7WebCore13HitTestResultC2Ev};
    const auto dtors = {&_ZN7WebCore13HitTestResultD1Ev, &_ZN7WebCore13HitTestResultD2Ev};
    for (std::size_t i = 0; i < 2; ++i) {
        alignas(8) unsigned char bytes[sizeof(HitTestResult)];
        std::memset(bytes, 0xA5, sizeof(bytes));
        auto* result = reinterpret_cast<HitTestResult*>(bytes);
        ctors.begin()[i](result);
        Require(result->hitTestLocation.point.m_x.m_value == 0);
        Require(result->hitTestLocation.point.m_y.m_value == 0);
        Require(result->hitTestLocation.boundingBox.m_location.m_x == 0);
        Require(result->hitTestLocation.boundingBox.m_location.m_y == 0);
        Require(result->hitTestLocation.boundingBox.m_size.m_width == 0);
        Require(result->hitTestLocation.boundingBox.m_size.m_height == 0);
        Require(result->hitTestLocation.transformedPoint.m_x == 0.0f);
        Require(result->hitTestLocation.transformedPoint.m_y == 0.0f);
        Require(!result->hitTestLocation.isRectBased);
        Require(result->hitTestLocation.isRectilinear);
        Require(result->innerNode == nullptr);
        Require(result->innerNonSharedNode == nullptr);
        Require(result->pointInInnerNodeFrame.m_x.m_value == 0);
        Require(result->pointInInnerNodeFrame.m_y.m_value == 0);
        Require(result->localPoint.m_x.m_value == 0);
        Require(result->localPoint.m_y.m_value == 0);
        Require(result->innerURLElement == nullptr);
        Require(result->scrollbar == nullptr);
        Require(!result->isOverWidget);
        Require(result->listBasedTestResult == nullptr);
        dtors.begin()[i](result);
    }
}

void TestPointAndPaddedConstructors() {
    const WebCore::LayoutPoint point{{672}, {-32}};  // (10.5, -0.5)
    for (const auto ctor : {&_ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE, &_ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointE}) {
        alignas(8) unsigned char bytes[sizeof(HitTestResult)];
        std::memset(bytes, 0x5A, sizeof(bytes));
        auto& result = *reinterpret_cast<HitTestResult*>(bytes);
        ctor(&result, &point);
        Require(result.hitTestLocation.point.m_x.m_value == 672);
        Require(result.hitTestLocation.point.m_y.m_value == -32);
        Require(result.hitTestLocation.boundingBox.m_location.m_x == 10);
        Require(result.hitTestLocation.boundingBox.m_location.m_y == -1);
        Require(result.hitTestLocation.boundingBox.m_size.m_width == 1);
        Require(result.hitTestLocation.boundingBox.m_size.m_height == 1);
        Require(result.hitTestLocation.transformedPoint.m_x == 10.5f);
        Require(result.hitTestLocation.transformedPoint.m_y == -0.5f);
        Require(result.hitTestLocation.transformedRect.m_p1.m_x == 10.0f);
        Require(result.hitTestLocation.transformedRect.m_p1.m_y == -1.0f);
        Require(result.hitTestLocation.transformedRect.m_p3.m_x == 11.0f);
        Require(result.hitTestLocation.transformedRect.m_p3.m_y == 0.0f);
        Require(!result.hitTestLocation.isRectBased);
        Require(result.hitTestLocation.isRectilinear);
        Require(result.pointInInnerNodeFrame.m_x.m_value == 672);
        Require(result.pointInInnerNodeFrame.m_y.m_value == -32);
        _ZN7WebCore13HitTestResultD1Ev(&result);
    }

    for (const auto ctor : {&_ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointEjjjj, &_ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointEjjjj}) {
        HitTestResult padded{};
        ctor(&padded, &point, 2u, 3u, 4u, 5u);
        Require(padded.hitTestLocation.point.m_x.m_value == 672);
        Require(padded.hitTestLocation.point.m_y.m_value == -32);
        Require(padded.hitTestLocation.boundingBox.m_location.m_x == 5);
        Require(padded.hitTestLocation.boundingBox.m_location.m_y == -3);
        Require(padded.hitTestLocation.boundingBox.m_size.m_width == 9);
        Require(padded.hitTestLocation.boundingBox.m_size.m_height == 7);
        Require(padded.hitTestLocation.isRectBased);
        Require(padded.hitTestLocation.isRectilinear);
        Require(padded.pointInInnerNodeFrame.m_x.m_value == 672);
        Require(padded.pointInInnerNodeFrame.m_y.m_value == -32);
        _ZN7WebCore13HitTestResultD2Ev(&padded);

        HitTestResult zeroPadded{};
        ctor(&zeroPadded, &point, 0u, 0u, 0u, 0u);
        Require(!zeroPadded.hitTestLocation.isRectBased);
        Require(zeroPadded.hitTestLocation.boundingBox.m_size.m_width == 1);
        Require(zeroPadded.hitTestLocation.boundingBox.m_size.m_height == 1);
        _ZN7WebCore13HitTestResultD1Ev(&zeroPadded);
    }
}

void TestLocationAndRectConstructors() {
    LegacyHitTestLocation loc{};
    loc.point = {{192}, {320}};
    loc.boundingBox = {{3, 5}, {7, 9}};
    loc.transformedPoint = {3.0f, 5.0f};
    loc.transformedRect = {{3.0f, 5.0f}, {10.0f, 5.0f}, {10.0f, 14.0f}, {3.0f, 14.0f}};
    loc.isRectBased = true;
    loc.isRectilinear = false;

    for (const auto ctor : {&_ZN7WebCore13HitTestResultC1ERKNS_15HitTestLocationE, &_ZN7WebCore13HitTestResultC2ERKNS_15HitTestLocationE}) {
        HitTestResult result{};
        ctor(&result, &loc);
        Require(result.hitTestLocation.point.m_x.m_value == 192);
        Require(result.hitTestLocation.point.m_y.m_value == 320);
        Require(result.hitTestLocation.boundingBox.m_size.m_width == 7);
        Require(result.hitTestLocation.isRectBased);
        Require(!result.hitTestLocation.isRectilinear);
        Require(result.pointInInnerNodeFrame.m_x.m_value == 192);
        Require(result.pointInInnerNodeFrame.m_y.m_value == 320);
        _ZN7WebCore13HitTestResultD1Ev(&result);
    }

    const WebCore::LayoutRect rect{{{64}, {128}}, {{640}, {256}}};  // (1, 2, 10, 4) -> center (6, 4)
    for (const auto ctor : {&_ZN7WebCore13HitTestResultC1ERKNS_10LayoutRectE, &_ZN7WebCore13HitTestResultC2ERKNS_10LayoutRectE}) {
        HitTestResult result{};
        ctor(&result, &rect);
        Require(result.hitTestLocation.point.m_x.m_value == 384);
        Require(result.hitTestLocation.point.m_y.m_value == 256);
        Require(result.hitTestLocation.boundingBox.m_location.m_x == 1);
        Require(result.hitTestLocation.boundingBox.m_location.m_y == 2);
        Require(result.hitTestLocation.boundingBox.m_size.m_width == 10);
        Require(result.hitTestLocation.boundingBox.m_size.m_height == 4);
        Require(result.hitTestLocation.transformedPoint.m_x == 6.0f);
        Require(result.hitTestLocation.transformedPoint.m_y == 4.0f);
        Require(result.hitTestLocation.transformedRect.m_p1.m_x == 1.0f);
        Require(result.hitTestLocation.transformedRect.m_p1.m_y == 2.0f);
        Require(result.hitTestLocation.transformedRect.m_p3.m_x == 11.0f);
        Require(result.hitTestLocation.transformedRect.m_p3.m_y == 6.0f);
        Require(result.hitTestLocation.isRectBased);
        Require(result.hitTestLocation.isRectilinear);
        Require(result.pointInInnerNodeFrame.m_x.m_value == 384);
        Require(result.pointInInnerNodeFrame.m_y.m_value == 256);
        _ZN7WebCore13HitTestResultD2Ev(&result);
    }
}

void TestSetInnerNodeCopyAssignAndDestroy() {
    Node nodeA = MakeNode(NodeFlagIsElementNode, 4u);
    Node nodeB = MakeNode(NodeFlagIsElementNode, 6u);
    Node urlElem = MakeNode(NodeFlagIsElementNode, 8u);

    HitTestResult original{};
    _ZN7WebCore13HitTestResultC1Ev(&original);

    _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&original, &nodeA);
    Require(original.innerNode == &nodeA);
    Require(original.innerNonSharedNode == &nodeA);
    Require(nodeA.refCountAndParentBit == 8u);  // +2 for innerNode, +2 for innerNonSharedNode

    // Re-setting same node keeps refcount balanced.
    _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&original, &nodeA);
    Require(nodeA.refCountAndParentBit == 8u);

    // Switching to nodeB derefs nodeA and refs nodeB.
    _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&original, &nodeB);
    Require(original.innerNode == &nodeB);
    Require(original.innerNonSharedNode == &nodeB);
    Require(nodeA.refCountAndParentBit == 4u);
    Require(nodeB.refCountAndParentBit == 10u);

    original.innerURLElement = &urlElem;
    urlElem.refCountAndParentBit += 2u;
    original.localPoint = {{12}, {34}};
    original.isOverWidget = true;

    // Lazy listBasedTestResult allocation.
    const HitTestNodeSet* set1 = _ZNK7WebCore13HitTestResult19listBasedTestResultEv(&original);
    Require(set1 != nullptr);
    Require(set1->table == nullptr && set1->head == nullptr && set1->tail == nullptr);
    const HitTestNodeSet* set2 = _ZNK7WebCore13HitTestResult19listBasedTestResultEv(&original);
    Require(set2 == set1);

    // Copy constructor (C1 and C2) deep-copies NodeSet and refs nodes.
    HitTestResult copy1{};
    _ZN7WebCore13HitTestResultC1ERKS0_(&copy1, &original);
    Require(copy1.innerNode == &nodeB);
    Require(copy1.innerNonSharedNode == &nodeB);
    Require(copy1.innerURLElement == &urlElem);
    Require(copy1.localPoint.m_x.m_value == 12 && copy1.localPoint.m_y.m_value == 34);
    Require(copy1.isOverWidget);
    Require(copy1.listBasedTestResult != nullptr && copy1.listBasedTestResult != original.listBasedTestResult);
    Require(nodeB.refCountAndParentBit == 14u);
    Require(urlElem.refCountAndParentBit == 12u);

    // Self-assignment is a no-op.
    Require(_ZN7WebCore13HitTestResultaSERKS0_(&copy1, &copy1) == &copy1);
    Require(nodeB.refCountAndParentBit == 14u);
    Require(urlElem.refCountAndParentBit == 12u);

    // Assignment over an existing result with different node.
    HitTestResult target{};
    _ZN7WebCore13HitTestResultC2Ev(&target);
    _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&target, &nodeA);
    Require(nodeA.refCountAndParentBit == 8u);

    Require(_ZN7WebCore13HitTestResultaSERKS0_(&target, &copy1) == &target);
    Require(nodeA.refCountAndParentBit == 4u);
    Require(nodeB.refCountAndParentBit == 18u);
    Require(urlElem.refCountAndParentBit == 14u);
    Require(target.listBasedTestResult != nullptr && target.listBasedTestResult != copy1.listBasedTestResult);

    // Clear inner node to null.
    _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&target, nullptr);
    Require(target.innerNode == nullptr && target.innerNonSharedNode == nullptr);
    Require(nodeB.refCountAndParentBit == 14u);

    _ZN7WebCore13HitTestResultD1Ev(&target);
    _ZN7WebCore13HitTestResultD2Ev(&copy1);
    _ZN7WebCore13HitTestResultD1Ev(&original);
    Require(nodeA.refCountAndParentBit == 4u);
    Require(nodeB.refCountAndParentBit == 6u);
    Require(urlElem.refCountAndParentBit == 8u);
}

void TestPopulatedNodeSetCloneAndDestroy() {
    Node n1 = MakeNode(NodeFlagIsElementNode, 4u);
    Node n2 = MakeNode(NodeFlagIsElementNode, 6u);

    HitTestResult source{};
    _ZN7WebCore13HitTestResultC1Ev(&source);
    auto* set = const_cast<HitTestNodeSet*>(_ZNK7WebCore13HitTestResult19listBasedTestResultEv(&source));
    auto* e1 = static_cast<HitTestNodeSetNode*>(_ZN3WTF16fastZeroedMallocEm(sizeof(HitTestNodeSetNode)));
    auto* e2 = static_cast<HitTestNodeSetNode*>(_ZN3WTF16fastZeroedMallocEm(sizeof(HitTestNodeSetNode)));
    e1->value = &n1;
    e1->next = e2;
    n1.refCountAndParentBit += 2u;
    e2->value = &n2;
    e2->prev = e1;
    n2.refCountAndParentBit += 2u;
    set->head = e1;
    set->tail = e2;

    HitTestResult cloned{};
    _ZN7WebCore13HitTestResultC2ERKS0_(&cloned, &source);
    Require(cloned.listBasedTestResult != nullptr);
    Require(cloned.listBasedTestResult != source.listBasedTestResult);
    Require(cloned.listBasedTestResult->table != nullptr);
    Require(cloned.listBasedTestResult->head != nullptr);
    Require(cloned.listBasedTestResult->tail != nullptr);
    Require(cloned.listBasedTestResult->head->value == &n1);
    Require(cloned.listBasedTestResult->tail->value == &n2);
    Require(cloned.listBasedTestResult->head->next == cloned.listBasedTestResult->tail);
    Require(cloned.listBasedTestResult->tail->prev == cloned.listBasedTestResult->head);
    Require(n1.refCountAndParentBit == 8u);
    Require(n2.refCountAndParentBit == 10u);

    _ZN7WebCore13HitTestResultD1Ev(&cloned);
    Require(n1.refCountAndParentBit == 6u);
    Require(n2.refCountAndParentBit == 8u);
    _ZN7WebCore13HitTestResultD2Ev(&source);
    Require(n1.refCountAndParentBit == 4u);
    Require(n2.refCountAndParentBit == 6u);
}

void TestElementAndFrameAccessors() {
    Frame frameA{};
    Frame frameB{};
    WeakPtrImpl weakA{1u, 0u, &frameA};
    WeakPtrImpl weakB{1u, 0u, &frameB};

    alignas(16) std::array<unsigned char, 0x200> docA{};
    alignas(16) std::array<unsigned char, 0x200> docB{};
    WeakPtrImpl* weakAPtr = &weakA;
    WeakPtrImpl* weakBPtr = &weakB;
    std::memcpy(docA.data() + DocumentOffsetFrame, &weakAPtr, sizeof(weakAPtr));
    std::memcpy(docB.data() + DocumentOffsetFrame, &weakBPtr, sizeof(weakBPtr));

    ContainerNode rootElement = MakeContainer(NodeFlagIsContainerNode | NodeFlagIsElementNode, 4u);
    TreeScope scopeA{&rootElement, docA.data()};
    TreeScope scopeB{&rootElement, docB.data()};
    rootElement.treeScope = &scopeA;

    ContainerNode nonElementParent = MakeContainer(NodeFlagIsContainerNode, 4u, &rootElement, &scopeA);
    Node textChild = MakeNode(0u, 4u, &nonElementParent, &scopeA);
    Node directTextUnderElement = MakeNode(0u, 4u, &rootElement, &scopeB);

    HitTestResult result{};
    _ZN7WebCore13HitTestResultC1Ev(&result);

    // Null nodes -> null element and null frame.
    Require(_ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&result) == nullptr);
    Require(_ZNK7WebCore13HitTestResult13targetElementEv(&result) == nullptr);
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == nullptr);

    // Text under non-element parent under rootElement:
    // innerNonSharedElement checks only immediate parent -> nullptr;
    // targetElement walks ancestors -> rootElement.
    result.innerNonSharedNode = &textChild;
    result.innerNode = &textChild;
    Require(_ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&result) == nullptr);
    Require(_ZNK7WebCore13HitTestResult13targetElementEv(&result) == &rootElement);
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == &frameA);

    // Text directly under rootElement -> both return rootElement.
    result.innerNonSharedNode = &directTextUnderElement;
    result.innerNode = &textChild;
    Require(_ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&result) == &rootElement);
    // innerNodeFrame prefers innerNonSharedNode (scopeB -> frameB) over innerNode (scopeA -> frameA).
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == &frameB);

    // Fallback to innerNode when innerNonSharedNode is null.
    result.innerNonSharedNode = nullptr;
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == &frameA);

    // Direct element node.
    result.innerNonSharedNode = &rootElement;
    result.innerNode = &rootElement;
    Require(_ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&result) == &rootElement);
    Require(_ZNK7WebCore13HitTestResult13targetElementEv(&result) == &rootElement);

    // Null treeScope / null documentScope / null weak / cleared weak -> nullptr.
    Node detached = MakeNode(0u, 4u, nullptr, nullptr);
    result.innerNonSharedNode = &detached;
    result.innerNode = &detached;
    Require(_ZNK7WebCore13HitTestResult13targetElementEv(&result) == nullptr);
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == nullptr);

    TreeScope nullDocScope{&rootElement, nullptr};
    detached.treeScope = &nullDocScope;
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == nullptr);

    weakA.pointer = nullptr;
    detached.treeScope = &scopeA;
    Require(_ZNK7WebCore13HitTestResult14innerNodeFrameEv(&result) == nullptr);

    // Avoid derefing manually assigned stack pointers in destructor.
    result.innerNonSharedNode = nullptr;
    result.innerNode = nullptr;
    _ZN7WebCore13HitTestResultD1Ev(&result);
}

void TestGuestPointerFaults() {
    auto* unmappedResult = reinterpret_cast<HitTestResult*>(std::uintptr_t{0x1});
    auto* unmappedPoint = reinterpret_cast<const WebCore::LayoutPoint*>(std::uintptr_t{0x1});
    auto* unmappedRect = reinterpret_cast<const WebCore::LayoutRect*>(std::uintptr_t{0x1});
    auto* unmappedLocation = reinterpret_cast<const LegacyHitTestLocation*>(std::uintptr_t{0x1});
    auto* unmappedNode = reinterpret_cast<Node*>(std::uintptr_t{0x1});

    HitTestResult valid{};
    _ZN7WebCore13HitTestResultC1Ev(&valid);
    const WebCore::LayoutPoint pt{{64}, {64}};
    const WebCore::LayoutRect rect{{{0}, {0}}, {{64}, {64}}};
    const LegacyHitTestLocation loc{};

    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1Ev(nullptr); }, "null WebCore::HitTestResult", EAGAIN);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC2Ev(unmappedResult); }, "unwritable WebCore::HitTestResult", EINVAL);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE(&valid, nullptr); }, "null WebCore::LayoutPoint", ENOMEM);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointE(&valid, unmappedPoint); }, "unreadable WebCore::LayoutPoint", EFAULT);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointEjjjj(&valid, unmappedPoint, 1, 1, 1, 1); }, "unreadable WebCore::LayoutPoint", EAGAIN);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1ERKNS_15HitTestLocationE(&valid, nullptr); }, "null WebCore::HitTestLocation", EINVAL);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC2ERKNS_15HitTestLocationE(&valid, unmappedLocation); }, "unreadable WebCore::HitTestLocation", ENOMEM);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1ERKNS_10LayoutRectE(&valid, nullptr); }, "null WebCore::LayoutRect", EFAULT);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC2ERKNS_10LayoutRectE(&valid, unmappedRect); }, "unreadable WebCore::LayoutRect", EAGAIN);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC1ERKS0_(&valid, nullptr); }, "null WebCore::HitTestResult", EINVAL);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultC2ERKS0_(&valid, unmappedResult); }, "unreadable WebCore::HitTestResult", ENOMEM);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultD1Ev(nullptr); }, "null WebCore::HitTestResult", EFAULT);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultD2Ev(unmappedResult); }, "unreadable WebCore::HitTestResult", EAGAIN);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultaSERKS0_(nullptr, &valid); }, "null WebCore::HitTestResult", EINVAL);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResultaSERKS0_(&valid, unmappedResult); }, "unreadable WebCore::HitTestResult", ENOMEM);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(nullptr, nullptr); }, "null WebCore::HitTestResult", EFAULT);
    RequireInvalidArgument([&] { _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&valid, unmappedNode); }, "unreadable WebCore::Node", EAGAIN);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult19listBasedTestResultEv(nullptr); }, "null WebCore::HitTestResult", EINVAL);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult19listBasedTestResultEv(unmappedResult); }, "unreadable WebCore::HitTestResult", ENOMEM);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult21innerNonSharedElementEv(unmappedResult); }, "unreadable WebCore::HitTestResult", EFAULT);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult13targetElementEv(unmappedResult); }, "unreadable WebCore::HitTestResult", EAGAIN);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult14innerNodeFrameEv(unmappedResult); }, "unreadable WebCore::HitTestResult", EINVAL);

    // Unreadable node inside HitTestResult.
    HitTestResult badNode{};
    _ZN7WebCore13HitTestResultC1Ev(&badNode);
    badNode.innerNonSharedNode = unmappedNode;
    badNode.innerNode = unmappedNode;
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&badNode); }, "unreadable WebCore::Node", EAGAIN);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult13targetElementEv(&badNode); }, "unreadable WebCore::Node", EINVAL);
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult14innerNodeFrameEv(&badNode); }, "unreadable WebCore::Node", ENOMEM);
    badNode.innerNonSharedNode = nullptr;
    badNode.innerNode = nullptr;
    _ZN7WebCore13HitTestResultD1Ev(&badNode);

    // Unreadable TreeScope / Document / WeakPtrImpl.
    Node badScopeNode = MakeNode(0u, 4u, nullptr, reinterpret_cast<void*>(std::uintptr_t{0x1}));
    valid.innerNonSharedNode = &badScopeNode;
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult14innerNodeFrameEv(&valid); }, "unreadable WebCore::TreeScope", EFAULT);

    TreeScope badDocScope{nullptr, reinterpret_cast<void*>(std::uintptr_t{0x1})};
    badScopeNode.treeScope = &badDocScope;
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult14innerNodeFrameEv(&valid); }, "unreadable WebCore::Document", EAGAIN);

    alignas(16) std::array<unsigned char, 0x200> docWithBadWeak{};
    auto* badWeak = reinterpret_cast<WeakPtrImpl*>(std::uintptr_t{0x1});
    std::memcpy(docWithBadWeak.data() + DocumentOffsetFrame, &badWeak, sizeof(badWeak));
    TreeScope badWeakScope{nullptr, docWithBadWeak.data()};
    badScopeNode.treeScope = &badWeakScope;
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult14innerNodeFrameEv(&valid); }, "unreadable WTF::WeakPtrImpl", EINVAL);

    // Self-cyclic parentNode chain triggers cycle bound.
    ContainerNode cyclic = MakeContainer(NodeFlagIsContainerNode, 4u);
    cyclic.parentNode = &cyclic;
    valid.innerNonSharedNode = nullptr;
    valid.innerNode = &cyclic;
    RequireInvalidArgument([&] { _ZNK7WebCore13HitTestResult13targetElementEv(&valid); }, "cyclic or overly deep WebCore::Node chain", ENOMEM);

    valid.innerNode = nullptr;
    _ZN7WebCore13HitTestResultD1Ev(&valid);
    (void)pt;
    (void)rect;
    (void)loc;
}

void TestThreadSafety() {
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([t]() {
            for (int iter = 0; iter < 50; ++iter) {
                Node node = MakeNode(NodeFlagIsElementNode, 4u);
                const WebCore::LayoutPoint pt{{(t + 1) * 64 + iter}, {iter * 64}};
                HitTestResult a{};
                _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE(&a, &pt);
                _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(&a, &node);
                Require(_ZNK7WebCore13HitTestResult21innerNonSharedElementEv(&a) == &node);
                Require(_ZNK7WebCore13HitTestResult13targetElementEv(&a) == &node);
                Require(_ZNK7WebCore13HitTestResult19listBasedTestResultEv(&a) != nullptr);

                HitTestResult b{};
                _ZN7WebCore13HitTestResultC1ERKS0_(&b, &a);
                Require(node.refCountAndParentBit == 12u);
                _ZN7WebCore13HitTestResultD1Ev(&b);
                _ZN7WebCore13HitTestResultD1Ev(&a);
                Require(node.refCountAndParentBit == 4u);
            }
        });
    }
    for (auto& thread : threads) thread.join();
}

}  // namespace

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    const auto before = NotImplementedCalls_nid_no_patch();
    TestDefaultConstructors();
    TestPointAndPaddedConstructors();
    TestLocationAndRectConstructors();
    TestSetInnerNodeCopyAssignAndDestroy();
    TestPopulatedNodeSetCloneAndDestroy();
    TestElementAndFrameAccessors();
    TestGuestPointerFaults();
    TestThreadSafety();
    Require(NotImplementedCalls_nid_no_patch() == before);
    std::puts("libSceNKWebKit WebCore::HitTestResult tests passed");
    return 0;
}
