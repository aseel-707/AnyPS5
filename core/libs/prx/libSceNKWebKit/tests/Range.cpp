#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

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
using NKWebKit::WebCoreAbi::NodeTypeDocumentType;
using NKWebKit::WebCoreAbi::NodeTypeElement;
using NKWebKit::WebCoreAbi::NodeTypeText;
using NKWebKit::WebCoreAbi::NodeVtable;
using NKWebKit::WebCoreAbi::Range;
using NKWebKit::WebCoreAbi::RangeCompareEndToEnd;
using NKWebKit::WebCoreAbi::RangeCompareEndToStart;
using NKWebKit::WebCoreAbi::RangeCompareNodeAfter;
using NKWebKit::WebCoreAbi::RangeCompareNodeBefore;
using NKWebKit::WebCoreAbi::RangeCompareNodeBeforeAndAfter;
using NKWebKit::WebCoreAbi::RangeCompareNodeInside;
using NKWebKit::WebCoreAbi::RangeCompareStartToEnd;
using NKWebKit::WebCoreAbi::RangeCompareStartToStart;
using NKWebKit::WtfAbi::CreateUninitialized;
using NKWebKit::WtfAbi::Release;
using NKWebKit::WtfAbi::StringImpl;

constexpr std::uint32_t OneRef = 2;
constexpr std::uint32_t ParentBit = 1;
constexpr std::uint32_t StringFlag8Bit = 1u << 2;

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "Range check failed at line %u\n", location.line());
        std::abort();
    }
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

class ReadOnlyPage {
    unsigned char* page{nullptr};
    std::size_t pageSize{0};

public:
    ReadOnlyPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        page = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(page != nullptr);
        std::memset(page, 0, pageSize);
        DWORD previous = 0;
        Require(VirtualProtect(page, pageSize, PAGE_READONLY, &previous) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
        void* mapped = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        Require(mapped != MAP_FAILED);
        page = static_cast<unsigned char*>(mapped);
        std::memset(page, 0, pageSize);
        Require(mprotect(page, pageSize, PROT_READ) == 0);
#endif
    }

    ~ReadOnlyPage() {
#ifdef _WIN32
        Require(VirtualFree(page, 0, MEM_RELEASE) != 0);
#else
        Require(munmap(page, pageSize) == 0);
#endif
    }

    ReadOnlyPage(const ReadOnlyPage&) = delete;
    ReadOnlyPage& operator=(const ReadOnlyPage&) = delete;

    unsigned char* Address() const { return page; }
};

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

StringImpl* MakeAsciiImpl(std::string_view text) {
    void* chars = nullptr;
    StringImpl* impl = CreateUninitialized(static_cast<unsigned>(text.size()), true, chars);
    if (!text.empty()) std::memcpy(chars, text.data(), text.size());
    return impl;
}

StringImpl* MakeUtf16Impl(std::u16string_view text) {
    void* chars = nullptr;
    StringImpl* impl = CreateUninitialized(static_cast<unsigned>(text.size()), false, chars);
    if (!text.empty()) std::memcpy(chars, text.data(), text.size() * sizeof(char16_t));
    return impl;
}

std::u16string ToU16(const StringImpl* impl) {
    if (!impl || impl->length == 0) return {};
    std::u16string out;
    out.reserve(impl->length);
    if (impl->hashAndFlags & StringFlag8Bit) {
        const auto* chars = static_cast<const unsigned char*>(impl->data);
        for (unsigned i = 0; i < impl->length; ++i) out.push_back(static_cast<char16_t>(chars[i]));
    } else {
        const auto* chars = static_cast<const char16_t*>(impl->data);
        out.assign(chars, chars + impl->length);
    }
    return out;
}

class DomFixture {
    std::deque<TestNode> nodes;
    std::vector<StringImpl*> strings;

public:
    ~DomFixture() {
        for (StringImpl* impl : strings) Release(impl);
    }

    Node* MakeDocument() {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.container.refCountAndParentBit = OneRef;
        created.container.nodeFlags = NodeFlagIsContainerNode | NodeFlagIsDocumentNode;
        created.type = NodeTypeDocument;
        return &created.container;
    }

    Node* MakeElement() {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.container.refCountAndParentBit = OneRef;
        created.container.nodeFlags = NodeFlagIsContainerNode | NodeFlagIsElementNode;
        created.type = NodeTypeElement;
        return &created.container;
    }

    Node* MakeText(std::string_view ascii) {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.characterData.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.characterData.refCountAndParentBit = OneRef;
        created.characterData.nodeFlags = NodeFlagIsCharacterData | NodeFlagIsTextNode;
        StringImpl* impl = MakeAsciiImpl(ascii);
        strings.push_back(impl);
        created.characterData.data = impl;
        created.type = NodeTypeText;
        return &created.characterData;
    }

    Node* MakeText16(std::u16string_view utf16) {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.characterData.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.characterData.refCountAndParentBit = OneRef;
        created.characterData.nodeFlags = NodeFlagIsCharacterData | NodeFlagIsTextNode;
        StringImpl* impl = MakeUtf16Impl(utf16);
        strings.push_back(impl);
        created.characterData.data = impl;
        created.type = NodeTypeText;
        return &created.characterData;
    }

    Node* MakeComment(std::string_view ascii) {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.characterData.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.characterData.refCountAndParentBit = OneRef;
        created.characterData.nodeFlags = NodeFlagIsCharacterData;
        StringImpl* impl = MakeAsciiImpl(ascii);
        strings.push_back(impl);
        created.characterData.data = impl;
        created.type = NodeTypeComment;
        return &created.characterData;
    }

    Node* MakeDocumentType() {
        TestNode& created = nodes.emplace_back();
        std::memset(&created, 0, sizeof(created));
        created.container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        created.container.refCountAndParentBit = OneRef;
        created.container.nodeFlags = 0;
        created.type = NodeTypeDocumentType;
        return &created.container;
    }

    static void Append(Node* parent, Node* child) {
        auto* container = static_cast<ContainerNode*>(parent);
        child->parentNode = container;
        child->refCountAndParentBit |= ParentBit;
        child->previous = container->lastChild;
        if (container->lastChild) container->lastChild->next = child;
        else container->firstChild = child;
        container->lastChild = child;
    }
};

struct ScopedRange {
    Range* ptr{nullptr};

    explicit ScopedRange(Node* doc) {
        Range** ret = _ZN7WebCore5Range6createERNS_8DocumentE(&ptr, doc);
        Require(ret == &ptr);
        Require(ptr != nullptr);
    }

    explicit ScopedRange(Range* existing) : ptr(existing) {}

    ~ScopedRange() {
        if (ptr) {
            _ZN7WebCore5RangeD1Ev(ptr);
            _ZN3WTF8fastFreeEPv(ptr);
        }
    }

    ScopedRange(const ScopedRange&) = delete;
    ScopedRange& operator=(const ScopedRange&) = delete;
};

void TestLifecycleAndClone() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* div = dom.MakeElement();
    Node* t1 = dom.MakeText("hello");
    DomFixture::Append(doc, div);
    DomFixture::Append(div, t1);

    const std::uint32_t initialDocRef = doc->refCountAndParentBit;
    {
        ScopedRange range(doc);
        Require(range.ptr->refCount == 1);
        Require(range.ptr->ownerDocument == doc);
        Require(range.ptr->start.containerNode == doc);
        Require(range.ptr->start.offsetInContainer.engaged);
        Require(range.ptr->start.offsetInContainer.value == 0);
        Require(range.ptr->end.containerNode == doc);
        Require(range.ptr->end.offsetInContainer.value == 0);
        Require(doc->refCountAndParentBit == initialDocRef + 3 * OneRef);

        _ZN7WebCore5Range6detachEv(range.ptr);

        RangeExceptionOrVoid ex{};
        Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, t1) == &ex);
        Require(ex.hasValue);

        Range* clonedPtr = nullptr;
        Require(_ZNK7WebCore5Range10cloneRangeEv(&clonedPtr, range.ptr) == &clonedPtr);
        Require(clonedPtr != nullptr && clonedPtr != range.ptr);
        Require(clonedPtr->refCount == 1);
        Require(clonedPtr->ownerDocument == doc);
        Require(clonedPtr->start.containerNode == t1);
        Require(clonedPtr->start.offsetInContainer.value == 0);
        Require(clonedPtr->end.containerNode == t1);
        Require(clonedPtr->end.offsetInContainer.value == 5);

        _ZN7WebCore5RangeD2Ev(clonedPtr);
        _ZN3WTF8fastFreeEPv(clonedPtr);
    }
    Require(doc->refCountAndParentBit == initialDocRef);
    Require((t1->refCountAndParentBit & ~ParentBit) == OneRef);
}

void TestSetStartEndCollapseAndSelection() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* div = dom.MakeElement();
    Node* t1 = dom.MakeText("abcd");
    Node* t2 = dom.MakeText("efgh");
    Node* doctype = dom.MakeDocumentType();
    Node* detached = dom.MakeElement();
    Node* otherDoc = dom.MakeDocument();
    Node* otherText = dom.MakeText("xyz");

    DomFixture::Append(doc, div);
    DomFixture::Append(div, t1);
    DomFixture::Append(div, t2);
    DomFixture::Append(otherDoc, otherText);

    ScopedRange range(doc);
    RangeExceptionOrVoid ex{};

    t1->refCountAndParentBit += OneRef;
    Node* refStart = t1;
    Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &refStart, 2) == &ex);
    Require(ex.hasValue);
    Require(refStart == nullptr);
    Require(range.ptr->start.containerNode == t1 && range.ptr->start.offsetInContainer.value == 2);
    Require(range.ptr->end.containerNode == t1 && range.ptr->end.offsetInContainer.value == 2);

    t2->refCountAndParentBit += OneRef;
    Node* refEnd = t2;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &refEnd, 3) == &ex);
    Require(ex.hasValue);
    Require(refEnd == nullptr);
    Require(range.ptr->start.containerNode == t1 && range.ptr->start.offsetInContainer.value == 2);
    Require(range.ptr->end.containerNode == t2 && range.ptr->end.offsetInContainer.value == 3);

    Node* badOffset = t1;
    Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &badOffset, 5) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeIndexSizeError);
    Require(badOffset == t1);

    Node* badDoctype = doctype;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &badDoctype, 0) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(badDoctype == doctype);

    const std::uint32_t docRefBeforeCrossDoc = doc->refCountAndParentBit;
    const std::uint32_t otherDocRefBeforeCrossDoc = otherDoc->refCountAndParentBit;
    otherText->refCountAndParentBit += OneRef;
    Node* otherRef = otherText;
    Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &otherRef, 1) == &ex);
    Require(ex.hasValue);
    Require(otherRef == nullptr);
    Require(range.ptr->ownerDocument == otherDoc);
    Require(doc->refCountAndParentBit == docRefBeforeCrossDoc - OneRef);
    Require(otherDoc->refCountAndParentBit == otherDocRefBeforeCrossDoc + OneRef);
    Require(range.ptr->start.containerNode == otherText && range.ptr->start.offsetInContainer.value == 1);
    Require(range.ptr->end.containerNode == otherText && range.ptr->end.offsetInContainer.value == 1);

    Require(_ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&ex, range.ptr, t1) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->ownerDocument == doc);
    Require(doc->refCountAndParentBit == docRefBeforeCrossDoc);
    Require(otherDoc->refCountAndParentBit == otherDocRefBeforeCrossDoc);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 0);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 0);

    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&ex, range.ptr, otherText) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->ownerDocument == otherDoc);

    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, div) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->ownerDocument == doc);

    otherText->refCountAndParentBit += OneRef;
    Node* otherEndRef = otherText;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &otherEndRef, 2) == &ex);
    Require(ex.hasValue);
    Require(otherEndRef == nullptr);
    Require(range.ptr->ownerDocument == otherDoc);

    Require(_ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&ex, range.ptr, t1) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->ownerDocument == doc);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 0);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 0);

    Require(_ZN7WebCore5Range11setEndAfterERNS_4NodeE(&ex, range.ptr, t2) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 0);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 2);

    Require(_ZN7WebCore5Range13setStartAfterERNS_4NodeE(&ex, range.ptr, t1) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 1);

    Require(_ZN7WebCore5Range12setEndBeforeERNS_4NodeE(&ex, range.ptr, t1) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 0);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 0);

    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&ex, range.ptr, t2) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 1);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 2);

    _ZN7WebCore5Range8collapseEb(range.ptr, true);
    Require(range.ptr->start.offsetInContainer.value == 1 && range.ptr->end.offsetInContainer.value == 1);

    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&ex, range.ptr, t2) == &ex);
    _ZN7WebCore5Range8collapseEb(range.ptr, false);
    Require(range.ptr->start.offsetInContainer.value == 2 && range.ptr->end.offsetInContainer.value == 2);

    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, div) == &ex);
    Require(ex.hasValue);
    Require(range.ptr->start.containerNode == div && range.ptr->start.offsetInContainer.value == 0);
    Require(range.ptr->end.containerNode == div && range.ptr->end.offsetInContainer.value == 2);

    Require(_ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&ex, range.ptr, detached) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range13setStartAfterERNS_4NodeE(&ex, range.ptr, detached) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range12setEndBeforeERNS_4NodeE(&ex, range.ptr, detached) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range11setEndAfterERNS_4NodeE(&ex, range.ptr, detached) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&ex, range.ptr, detached) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, doctype) == &ex);
    Require(!ex.hasValue && ex.exception.code == ExceptionCodeInvalidNodeTypeError);
}

void TestComparisonsAndPredicates() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* root = dom.MakeElement();
    Node* left = dom.MakeElement();
    Node* mid = dom.MakeElement();
    Node* right = dom.MakeElement();
    Node* tLeft = dom.MakeText("left");
    Node* tMid = dom.MakeText("mid");
    Node* tRight = dom.MakeText("right");
    Node* doctype = dom.MakeDocumentType();
    Node* otherDoc = dom.MakeDocument();
    Node* otherEl = dom.MakeElement();

    DomFixture::Append(doc, root);
    DomFixture::Append(root, left);
    DomFixture::Append(root, mid);
    DomFixture::Append(root, right);
    DomFixture::Append(left, tLeft);
    DomFixture::Append(mid, tMid);
    DomFixture::Append(right, tRight);
    DomFixture::Append(otherDoc, otherEl);

    ScopedRange rOuter(doc);
    ScopedRange rInner(doc);
    ScopedRange rOther(otherDoc);

    RangeExceptionOrVoid voidEx{};
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&voidEx, rOuter.ptr, root) == &voidEx && voidEx.hasValue);
    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&voidEx, rInner.ptr, mid) == &voidEx && voidEx.hasValue);
    Require(_ZN7WebCore5Range10selectNodeERNS_4NodeE(&voidEx, rOther.ptr, otherEl) == &voidEx && voidEx.hasValue);

    Require(_ZNK7WebCore5Range19boundaryPointsValidEv(rOuter.ptr));
    Require(_ZNK7WebCore5Range9firstNodeEv(rOuter.ptr) == left);
    Require(_ZNK7WebCore5Range9firstNodeEv(rInner.ptr) == mid);

    Require(_ZNK7WebCore5Range8containsERKS0_(rOuter.ptr, rInner.ptr));
    Require(_ZNK7WebCore5Range8containsERKS0_(rInner.ptr, rInner.ptr));
    Require(!_ZNK7WebCore5Range8containsERKS0_(rInner.ptr, rOuter.ptr));
    Require(!_ZNK7WebCore5Range8containsERKS0_(rOuter.ptr, rOther.ptr));

    ExceptionOrInt16 cmp{};
    Require(_ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(&cmp, rOuter.ptr, RangeCompareStartToStart, rInner.ptr) == &cmp);
    Require(cmp.hasValue && cmp.value == -1);
    Require(_ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(&cmp, rOuter.ptr, RangeCompareEndToEnd, rInner.ptr) == &cmp);
    Require(cmp.hasValue && cmp.value == 1);
    Require(_ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(&cmp, rOuter.ptr, RangeCompareStartToEnd, rInner.ptr) == &cmp);
    Require(cmp.hasValue && cmp.value == 1);
    Require(_ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(&cmp, rOuter.ptr, RangeCompareEndToStart, rInner.ptr) == &cmp);
    Require(cmp.hasValue && cmp.value == -1);
    Require(_ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(&cmp, rOuter.ptr, RangeCompareStartToStart, rOther.ptr) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeWrongDocumentError);

    Require(_ZNK7WebCore5Range32compareBoundaryPointsForBindingsEtRKS0_(&cmp, rOuter.ptr, 0, rInner.ptr) == &cmp);
    Require(cmp.hasValue && cmp.value == -1);
    Require(_ZNK7WebCore5Range32compareBoundaryPointsForBindingsEtRKS0_(&cmp, rOuter.ptr, 4, rInner.ptr) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeNotSupportedError);

    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, tLeft, 2) == &cmp);
    Require(cmp.hasValue && cmp.value == -1);
    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, tMid, 1) == &cmp);
    Require(cmp.hasValue && cmp.value == 0);
    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, tRight, 0) == &cmp);
    Require(cmp.hasValue && cmp.value == 1);
    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, otherEl, 0) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeWrongDocumentError);
    DomFixture::Append(doc, doctype);
    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, doctype, 0) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZNK7WebCore5Range12comparePointERNS_4NodeEj(&cmp, rInner.ptr, tMid, 99) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeIndexSizeError);

    ExceptionOrBool inRange{};
    Require(_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(&inRange, rInner.ptr, tLeft, 2) == &inRange);
    Require(inRange.hasValue && !inRange.value);
    Require(_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(&inRange, rInner.ptr, tMid, 1) == &inRange);
    Require(inRange.hasValue && inRange.value);
    Require(_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(&inRange, rInner.ptr, otherEl, 0) == &inRange);
    Require(inRange.hasValue && !inRange.value);
    Require(_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(&inRange, rInner.ptr, doctype, 0) == &inRange);
    Require(!inRange.hasValue && inRange.exception.code == ExceptionCodeInvalidNodeTypeError);
    Require(_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(&inRange, rInner.ptr, tMid, 99) == &inRange);
    Require(!inRange.hasValue && inRange.exception.code == ExceptionCodeIndexSizeError);

    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, left) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeBefore);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, right) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeAfter);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, mid) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeInside);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, root) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeBeforeAndAfter);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, doc) == &cmp);
    Require(!cmp.hasValue && cmp.exception.code == ExceptionCodeNotFoundError);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, otherEl) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeBefore);
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, otherDoc) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeBefore);
    Node* detachedEl = dom.MakeElement();
    Require(_ZNK7WebCore5Range11compareNodeERNS_4NodeE(&cmp, rInner.ptr, detachedEl) == &cmp);
    Require(cmp.hasValue && cmp.value == RangeCompareNodeBefore);

    ExceptionOrBool intersects{};
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, left) == &intersects);
    Require(intersects.hasValue && !intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, mid) == &intersects);
    Require(intersects.hasValue && intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, tMid) == &intersects);
    Require(intersects.hasValue && intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, root) == &intersects);
    Require(intersects.hasValue && intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, doc) == &intersects);
    Require(intersects.hasValue && intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, right) == &intersects);
    Require(intersects.hasValue && !intersects.value);
    Require(_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&intersects, rInner.ptr, otherEl) == &intersects);
    Require(intersects.hasValue && !intersects.value);

    Range inverted{};
    inverted.start.containerNode = root;
    inverted.start.offsetInContainer = {true, 2};
    inverted.end.containerNode = root;
    inverted.end.offsetInContainer = {true, 1};
    Require(!_ZNK7WebCore5Range19boundaryPointsValidEv(&inverted));

    Range disconnected{};
    disconnected.start.containerNode = root;
    disconnected.start.offsetInContainer = {true, 0};
    disconnected.end.containerNode = otherEl;
    disconnected.end.offsetInContainer = {true, 0};
    Require(!_ZNK7WebCore5Range19boundaryPointsValidEv(&disconnected));
}

void TestToString() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* root = dom.MakeElement();
    Node* t1 = dom.MakeText("Hello ");
    Node* comment = dom.MakeComment("ignored");
    Node* span = dom.MakeElement();
    Node* t2 = dom.MakeText16(u"\u3042World!");

    DomFixture::Append(doc, root);
    DomFixture::Append(root, t1);
    DomFixture::Append(root, comment);
    DomFixture::Append(root, span);
    DomFixture::Append(span, t2);

    ScopedRange range(doc);
    StringImpl* str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str);
    Require(str != nullptr && str->length == 0);
    Release(str);

    RangeExceptionOrVoid ex{};
    t1->refCountAndParentBit += OneRef;
    Node* s = t1;
    Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &s, 1) == &ex && ex.hasValue);
    t1->refCountAndParentBit += OneRef;
    Node* e = t1;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &e, 5) == &ex && ex.hasValue);
    str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str);
    Require(ToU16(str) == u"ello");
    Require((str->hashAndFlags & StringFlag8Bit) != 0);
    Release(str);

    t2->refCountAndParentBit += OneRef;
    Node* e2 = t2;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &e2, 6) == &ex && ex.hasValue);
    str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str);
    Require(ToU16(str) == u"ello \u3042World");
    Require((str->hashAndFlags & StringFlag8Bit) == 0);
    Release(str);

    Node* fallbackDoc = dom.MakeDocument();
    Node* fallbackRoot = dom.MakeElement();
    Node* fallbackText = dom.MakeText("keep");
    Node* fallbackComment = dom.MakeComment("skip");
    fallbackDoc->vtable = nullptr;
    fallbackRoot->vtable = nullptr;
    fallbackText->vtable = nullptr;
    fallbackComment->vtable = nullptr;
    DomFixture::Append(fallbackDoc, fallbackRoot);
    DomFixture::Append(fallbackRoot, fallbackText);
    DomFixture::Append(fallbackRoot, fallbackComment);

    ScopedRange fallbackRange(fallbackDoc);
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, fallbackRange.ptr, fallbackRoot) == &ex && ex.hasValue);
    str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, fallbackRange.ptr) == &str);
    Require(ToU16(str) == u"keep");
    Release(str);

    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, fallbackRange.ptr, fallbackComment) == &ex && ex.hasValue);
    Require(fallbackRange.ptr->end.offsetInContainer.value == 4);

    constexpr std::size_t LargeTextLength = 4u * 1024u * 1024u + 1u;
    std::string largeAscii(LargeTextLength, 'a');
    largeAscii.front() = 'X';
    largeAscii.back() = 'Z';
    Node* largeText = dom.MakeText(largeAscii);
    DomFixture::Append(doc, largeText);
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, largeText) == &ex && ex.hasValue);
    str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str);
    Require(str != nullptr && str->length == LargeTextLength);
    Require((str->hashAndFlags & StringFlag8Bit) != 0);
    const auto* largeBytes = static_cast<const unsigned char*>(str->data);
    Require(largeBytes[0] == 'X' && largeBytes[LargeTextLength - 1] == 'Z');
    Release(str);

    Node* manyParent = dom.MakeElement();
    DomFixture::Append(doc, manyParent);
    constexpr std::size_t ManyTextNodes = 4096;
    for (std::size_t i = 0; i < ManyTextNodes; ++i) {
        DomFixture::Append(manyParent, dom.MakeText("ab"));
    }
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, manyParent) == &ex && ex.hasValue);
    str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str);
    Require(str != nullptr && str->length == ManyTextNodes * 2);
    Require((str->hashAndFlags & StringFlag8Bit) != 0);
    const auto* manyBytes = static_cast<const unsigned char*>(str->data);
    Require(manyBytes[0] == 'a' && manyBytes[1] == 'b' && manyBytes[ManyTextNodes * 2 - 2] == 'a' && manyBytes[ManyTextNodes * 2 - 1] == 'b');
    Release(str);
}

void TestLargeChildListValidation() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* parent = dom.MakeElement();
    DomFixture::Append(doc, parent);
    constexpr std::size_t ChildCount = 65537;
    std::vector<TestNode> children(ChildCount);
    for (std::size_t i = 0; i < ChildCount; ++i) {
        std::memset(&children[i], 0, sizeof(TestNode));
        children[i].container.vtable = const_cast<NodeVtable*>(&testNodeVtable);
        children[i].container.refCountAndParentBit = OneRef;
        children[i].container.nodeFlags = NodeFlagIsContainerNode | NodeFlagIsElementNode;
        children[i].type = NodeTypeElement;
        DomFixture::Append(parent, &children[i].container);
    }

    ScopedRange range(doc);
    RangeExceptionOrVoid ex{};
    parent->refCountAndParentBit += OneRef;
    Node* startRef = parent;
    Require(_ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &startRef, 0) == &ex);
    Require(ex.hasValue && startRef == nullptr);
    Require(range.ptr->start.containerNode == parent && range.ptr->start.offsetInContainer.value == 0);

    parent->refCountAndParentBit += OneRef;
    Node* endRef = parent;
    Require(_ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&ex, range.ptr, &endRef, 2) == &ex);
    Require(ex.hasValue && endRef == nullptr);
    Require(range.ptr->end.containerNode == parent && range.ptr->end.offsetInContainer.value == 2);
}

void TestConcurrency() {
    std::atomic<bool> failed{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&failed] {
            try {
                DomFixture dom;
                Node* doc = dom.MakeDocument();
                Node* div = dom.MakeElement();
                Node* txt = dom.MakeText("concurrent");
                DomFixture::Append(doc, div);
                DomFixture::Append(div, txt);
                for (int i = 0; i < 50; ++i) {
                    ScopedRange r(doc);
                    StringImpl* emptyStr = nullptr;
                    _ZNK7WebCore5Range8toStringEv(&emptyStr, r.ptr);
                    if (!emptyStr || emptyStr->length != 0) failed.store(true);
                    Release(emptyStr);
                    RangeExceptionOrVoid ex{};
                    _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, r.ptr, txt);
                    if (!ex.hasValue) failed.store(true);
                    StringImpl* str = nullptr;
                    _ZNK7WebCore5Range8toStringEv(&str, r.ptr);
                    if (ToU16(str) != u"concurrent") failed.store(true);
                    Release(str);
                }
            } catch (...) {
                failed.store(true);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    Require(!failed.load());
}

void TestGuestFaultsAndUnimplementedStubs() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* txt = dom.MakeText("abc");
    DomFixture::Append(doc, txt);
    ScopedRange range(doc);

    auto* unmappedRange = reinterpret_cast<Range*>(std::uintptr_t{0x10});
    auto* unmappedNode = reinterpret_cast<Node*>(std::uintptr_t{0x20});
    ReadOnlyPage roPage;
    auto* roRangePtr = reinterpret_cast<Range**>(roPage.Address());
    auto* roVoidEx = reinterpret_cast<RangeExceptionOrVoid*>(roPage.Address());
    auto* roIntEx = reinterpret_cast<ExceptionOrInt16*>(roPage.Address());
    auto* roBoolEx = reinterpret_cast<ExceptionOrBool*>(roPage.Address());
    auto* roStr = reinterpret_cast<StringImpl**>(roPage.Address());

    Range* outRange = nullptr;
    RangeExceptionOrVoid voidEx{};
    ExceptionOrInt16 intEx{};
    ExceptionOrBool boolEx{};
    StringImpl* strOut = nullptr;

    RequireGuestFault([&] { _ZN7WebCore5Range6createERNS_8DocumentE(nullptr, doc); }, "_ZN7WebCore5Range6createERNS_8DocumentE");
    RequireGuestFault([&] { _ZN7WebCore5Range6createERNS_8DocumentE(roRangePtr, doc); }, "_ZN7WebCore5Range6createERNS_8DocumentE");
    RequireGuestFault([&] { _ZN7WebCore5Range6createERNS_8DocumentE(&outRange, nullptr); }, "_ZN7WebCore5Range6createERNS_8DocumentE");
    RequireGuestFault([&] { _ZN7WebCore5Range6createERNS_8DocumentE(&outRange, unmappedNode); }, "_ZN7WebCore5Range6createERNS_8DocumentE");

    RequireGuestFault([&] { _ZN7WebCore5RangeD1Ev(nullptr); }, "_ZN7WebCore5RangeD2Ev");
    RequireGuestFault([&] { _ZN7WebCore5RangeD2Ev(unmappedRange); }, "_ZN7WebCore5RangeD2Ev");
    auto* roRange = reinterpret_cast<Range*>(roPage.Address());
    RequireGuestFault([&] { _ZN7WebCore5RangeD2Ev(roRange); }, "_ZN7WebCore5RangeD2Ev");

    Range* idempotentRange = nullptr;
    const std::uint32_t docRefBeforeIdempotent = doc->refCountAndParentBit;
    Require(_ZN7WebCore5Range6createERNS_8DocumentE(&idempotentRange, doc) == &idempotentRange && idempotentRange != nullptr);
    Require(doc->refCountAndParentBit == docRefBeforeIdempotent + 3 * OneRef);
    _ZN7WebCore5RangeD2Ev(idempotentRange);
    Require(idempotentRange->ownerDocument == nullptr);
    Require(idempotentRange->start.containerNode == nullptr);
    Require(idempotentRange->end.containerNode == nullptr);
    Require(doc->refCountAndParentBit == docRefBeforeIdempotent);
    _ZN7WebCore5RangeD2Ev(idempotentRange);
    Require(doc->refCountAndParentBit == docRefBeforeIdempotent);
    _ZN3WTF8fastFreeEPv(idempotentRange);

    Node* nullNode = nullptr;
    Node* validNode = txt;
    RequireGuestFault([&] { _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(roVoidEx, range.ptr, &validNode, 0); }, "setStart");
    RequireGuestFault([&] { _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&voidEx, range.ptr, &nullNode, 0); }, "setStart");
    RequireGuestFault([&] { _ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(&voidEx, unmappedRange, &validNode, 0); }, "setEnd");
    RequireGuestFault([&] { _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(roVoidEx, range.ptr, txt); }, "setStartBefore");
    RequireGuestFault([&] { _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(&voidEx, roRange, doc); }, "setStartBefore");
    RequireGuestFault([&] { _ZN7WebCore5Range13setStartAfterERNS_4NodeE(&voidEx, range.ptr, unmappedNode); }, "setStartAfter");
    RequireGuestFault([&] { _ZN7WebCore5Range13setStartAfterERNS_4NodeE(&voidEx, roRange, doc); }, "setStartAfter");
    RequireGuestFault([&] { _ZN7WebCore5Range12setEndBeforeERNS_4NodeE(&voidEx, nullptr, txt); }, "setEndBefore");
    RequireGuestFault([&] { _ZN7WebCore5Range12setEndBeforeERNS_4NodeE(&voidEx, roRange, doc); }, "setEndBefore");
    RequireGuestFault([&] { _ZN7WebCore5Range11setEndAfterERNS_4NodeE(&voidEx, range.ptr, nullptr); }, "setEndAfter");
    RequireGuestFault([&] { _ZN7WebCore5Range11setEndAfterERNS_4NodeE(&voidEx, roRange, doc); }, "setEndAfter");
    RequireGuestFault([&] { _ZN7WebCore5Range8collapseEb(nullptr, true); }, "collapse");
    RequireGuestFault([&] { _ZN7WebCore5Range10selectNodeERNS_4NodeE(&voidEx, range.ptr, unmappedNode); }, "selectNode");
    RequireGuestFault([&] { _ZN7WebCore5Range10selectNodeERNS_4NodeE(&voidEx, roRange, doc); }, "selectNode");
    RequireGuestFault([&] { _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(roVoidEx, range.ptr, txt); }, "selectNodeContents");
    Node* roDoctype = dom.MakeDocumentType();
    RequireGuestFault([&] { _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&voidEx, roRange, roDoctype); }, "selectNodeContents");
    RequireGuestFault([&] { _ZN7WebCore5Range6detachEv(nullptr); }, "detach");
    RequireGuestFault([&] { _ZN7WebCore5Range6detachEv(unmappedRange); }, "detach");
    RequireGuestFault([&] { _ZNK7WebCore5Range10cloneRangeEv(roRangePtr, range.ptr); }, "cloneRange");
    RequireGuestFault([&] { _ZNK7WebCore5Range19boundaryPointsValidEv(nullptr); }, "boundaryPointsValid");
    RequireGuestFault([&] { _ZNK7WebCore5Range9firstNodeEv(unmappedRange); }, "firstNode");
    RequireGuestFault([&] { _ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(roIntEx, range.ptr, 0, range.ptr); }, "compareBoundaryPoints");
    RequireGuestFault([&] { _ZNK7WebCore5Range32compareBoundaryPointsForBindingsEtRKS0_(&intEx, range.ptr, 0, unmappedRange); }, "compareBoundaryPointsForBindings");
    RequireGuestFault([&] { _ZNK7WebCore5Range12comparePointERNS_4NodeEj(&intEx, range.ptr, nullptr, 0); }, "comparePoint");
    RequireGuestFault([&] { _ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(roBoolEx, range.ptr, txt, 0); }, "isPointInRange");
    RequireGuestFault([&] { _ZNK7WebCore5Range11compareNodeERNS_4NodeE(&intEx, nullptr, txt); }, "compareNode");
    RequireGuestFault([&] { _ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(&boolEx, range.ptr, unmappedNode); }, "intersectsNode");
    RequireGuestFault([&] { _ZNK7WebCore5Range8containsERKS0_(range.ptr, nullptr); }, "contains");
    RequireGuestFault([&] { _ZNK7WebCore5Range8toStringEv(roStr, range.ptr); }, "toString");
    RequireGuestFault([&] { _ZNK7WebCore5Range8toStringEv(&strOut, unmappedRange); }, "toString");

    NodeVtable nonExecVtable{};
    nonExecVtable.nodeType = reinterpret_cast<std::int32_t(APS5_VABI*)(const Node*)>(roPage.Address());
    Node* badExecNode = dom.MakeElement();
    badExecNode->vtable = &nonExecVtable;
    RequireGuestFault([&] { _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&voidEx, range.ptr, badExecNode); }, "selectNodeContents");

    Node* overflowDoc = dom.MakeDocument();
    overflowDoc->refCountAndParentBit = 0xFFFFFFFAu;
    const std::uint32_t docRefBeforeOverflow = doc->refCountAndParentBit;
    RequireGuestFault([&] { _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&voidEx, range.ptr, overflowDoc); }, "selectNodeContents");
    Require(overflowDoc->refCountAndParentBit == 0xFFFFFFFAu);
    Require(doc->refCountAndParentBit == docRefBeforeOverflow);
    Require(range.ptr->ownerDocument == doc);

    outRange = nullptr;
    RequireGuestFault([&] { _ZN7WebCore5Range6createERNS_8DocumentE(&outRange, overflowDoc); }, "_ZN7WebCore5Range6createERNS_8DocumentE");
    Require(overflowDoc->refCountAndParentBit == 0xFFFFFFFAu);
    Require(outRange == nullptr);

    const std::uint32_t savedDocRef = doc->refCountAndParentBit;
    doc->refCountAndParentBit = 0xFFFFFFFAu;
    outRange = nullptr;
    RequireGuestFault([&] { _ZNK7WebCore5Range10cloneRangeEv(&outRange, range.ptr); }, "cloneRange");
    Require(doc->refCountAndParentBit == 0xFFFFFFFAu);
    Require(outRange == nullptr);
    doc->refCountAndParentBit = savedDocRef;

    RequireNotImplemented([] { _ZN7WebCore5Range14deleteContentsEv(); });
    RequireNotImplemented([] { _ZN7WebCore5Range15extractContentsEv(); });
    RequireNotImplemented([] { _ZN7WebCore5Range13cloneContentsEv(); });
    RequireNotImplemented([] { _ZN7WebCore5Range10insertNodeEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEE(); });
    RequireNotImplemented([] { _ZN7WebCore5Range16surroundContentsERNS_4NodeE(); });
    RequireNotImplemented([] { _ZN7WebCore5Range24createContextualFragmentERKN3WTF6StringE(); });
    RequireNotImplemented([] { _ZN7WebCore5Range6expandERKN3WTF6StringE(); });
    RequireNotImplemented([] { _ZNK7WebCore5Range4textEv(); });
    RequireNotImplemented([] { _ZNK7WebCore5Range17absoluteTextRectsERN3WTF6VectorINS_7IntRectELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEEbNS1_9OptionSetINS0_20BoundingRectBehaviorEEE(); });
    RequireNotImplemented([] { _ZNK7WebCore5Range19absoluteBoundingBoxEN3WTF9OptionSetINS0_20BoundingRectBehaviorEEE(); });
    RequireNotImplemented([] { _ZNK7WebCore5Range20absoluteBoundingRectEN3WTF9OptionSetINS0_20BoundingRectBehaviorEEE(); });
}

struct ReentrantCallbackState {
    Range* otherRange{nullptr};
    Range* sameRange{nullptr};
    Node* targetNode{nullptr};
    int calls{0};
};

ReentrantCallbackState gReentrantState{};

std::int32_t APS5_VABI ReentrantNodeType(const Node*) {
    if (gReentrantState.calls == 0) {
        ++gReentrantState.calls;
        RangeExceptionOrVoid innerEx{};
        if (gReentrantState.otherRange && gReentrantState.targetNode) {
            Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&innerEx, gReentrantState.otherRange, gReentrantState.targetNode) == &innerEx);
            Require(innerEx.hasValue);
        }
        if (gReentrantState.sameRange && gReentrantState.targetNode) {
            Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&innerEx, gReentrantState.sameRange, gReentrantState.targetNode) == &innerEx);
            Require(innerEx.hasValue);
        }
    }
    return NodeTypeElement;
}

void TestReentrantNodeTypeCallback() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* el1 = dom.MakeElement();
    Node* el2 = dom.MakeElement();
    DomFixture::Append(doc, el1);
    DomFixture::Append(doc, el2);

    NodeVtable reentrantVtable{};
    reentrantVtable.nodeType = ReentrantNodeType;
    el1->vtable = &reentrantVtable;

    ScopedRange rangeA(doc);
    ScopedRange rangeB(doc);

    gReentrantState = ReentrantCallbackState{rangeB.ptr, rangeA.ptr, el2, 0};
    RangeExceptionOrVoid ex{};
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, rangeA.ptr, el1) == &ex && ex.hasValue);
    Require(gReentrantState.calls == 1);
    Require(rangeB.ptr->start.containerNode == el2 && rangeB.ptr->end.containerNode == el2);
    Require(rangeA.ptr->start.containerNode == el1 && rangeA.ptr->end.containerNode == el1);
    gReentrantState = ReentrantCallbackState{};
}

void TestConcurrentRangeAndTreeWalkerRefCounts() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* shared = dom.MakeElement();
    Node* other = dom.MakeElement();
    DomFixture::Append(doc, shared);
    DomFixture::Append(doc, other);

    const std::uint32_t initialSharedRef = shared->refCountAndParentBit;
    const std::uint32_t initialOtherRef = other->refCountAndParentBit;

    ScopedRange range(doc);

    NKWebKit::WebCoreAbi::TreeWalker walker{};
    walker.refCount = 1;
    walker.root = doc;
    walker.whatToShow = 0xFFFFFFFFu;
    walker.current = other;
    other->refCountAndParentBit += OneRef;

    std::atomic<bool> failed{false};
    std::thread rangeThread([&] {
        for (int i = 0; i < 400; ++i) {
            RangeExceptionOrVoid ex{};
            Node* target = (i % 2 == 0) ? shared : other;
            if (_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, target) != &ex || !ex.hasValue) {
                failed.store(true);
                return;
            }
        }
    });
    std::thread walkerThread([&] {
        for (int i = 0; i < 400; ++i) {
            Node* target = (i % 2 == 0) ? shared : other;
            _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, target);
        }
    });
    rangeThread.join();
    walkerThread.join();
    Require(!failed.load());

    _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, doc);
    RangeExceptionOrVoid resetEx{};
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&resetEx, range.ptr, doc) == &resetEx && resetEx.hasValue);
    _ZN7WebCore5Range8collapseEb(range.ptr, true);
    Require(shared->refCountAndParentBit == initialSharedRef);
    Require(other->refCountAndParentBit == initialOtherRef);
}

void TestTreeWalkerFailedLastRefDoesNotPublishReplacement() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* doomed = dom.MakeElement();
    Node* replacement = dom.MakeElement();
    DomFixture::Append(doc, doomed);
    DomFixture::Append(doc, replacement);

    doomed->refCountAndParentBit = OneRef;
    const std::uint32_t replacementRef = replacement->refCountAndParentBit;

    NKWebKit::WebCoreAbi::TreeWalker walker{};
    walker.refCount = 1;
    walker.root = doc;
    walker.whatToShow = 0xFFFFFFFFu;
    walker.current = doomed;

    RequireNotImplemented([&] {
        _ZN7WebCore10TreeWalker14setCurrentNodeERNS_4NodeE(&walker, replacement);
    });
    Require(walker.current == doomed);
    Require(doomed->refCountAndParentBit == OneRef);
    Require(replacement->refCountAndParentBit == replacementRef);
}

void TestConcurrentRangeToStringAndStorageMapRetain() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* text = dom.MakeText("shared-range-string");
    DomFixture::Append(doc, text);

    ScopedRange range(doc);
    RangeExceptionOrVoid ex{};
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, text) == &ex && ex.hasValue);

    StringImpl* str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str && str != nullptr);
    const unsigned initialRef = str->refCount;

    {
        NKWebKit::WebCoreAbi::StorageMap storage{};
        storage.impl = NKWebKit::WebCoreAbi::CreateStorageMapImpl();
        storage.quotaSize = NKWebKit::WebCoreAbi::StorageMapNoQuota;
        std::atomic_ref<unsigned>(str->refCount).fetch_add(4U, std::memory_order_relaxed);
        NKWebKit::WtfAbi::String key{str};
        NKWebKit::WtfAbi::String val{str};
        NKWebKit::WtfAbi::String oldVal{nullptr};
        bool quotaExceeded = false;
        _ZN7WebCore10StorageMap7setItemERKN3WTF6StringES4_RS2_Rb(&storage, &key, &val, &oldVal, &quotaExceeded);
        Require(!quotaExceeded);

        std::atomic<bool> failed{false};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < 500; ++i) {
                    if ((t & 1) == 0) {
                        NKWebKit::WtfAbi::String got = _ZNK7WebCore10StorageMap7getItemERKN3WTF6StringE(&storage, &key);
                        if (got.impl != str) {
                            failed.store(true);
                            return;
                        }
                    } else {
                        NKWebKit::WtfAbi::String replaced = _ZN3WTF10StringImpl7replaceEDsDs(str, u'Z', u'Q');
                        if (replaced.impl != str) {
                            failed.store(true);
                            return;
                        }
                    }
                }
            });
        }
        for (auto& thread : threads) thread.join();
        Require(!failed.load());

        NKWebKit::WtfAbi::String removed{nullptr};
        _ZN7WebCore10StorageMap10removeItemERKN3WTF6StringERS2_(&storage, &key, &removed);
        if (storage.impl) {
            NKWebKit::WebCoreAbi::DerefStorageMapImpl(storage.impl);
            storage.impl = nullptr;
        }
    }
    Require(str->refCount == initialRef);
    NKWebKit::WtfAbi::Release(str);
}

void TestConcurrentRangeToStringJsonAndIcuRetain() {
    DomFixture dom;
    Node* doc = dom.MakeDocument();
    Node* text = dom.MakeText("concurrent-json-icu-string");
    DomFixture::Append(doc, text);

    ScopedRange range(doc);
    RangeExceptionOrVoid ex{};
    Require(_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(&ex, range.ptr, text) == &ex && ex.hasValue);

    StringImpl* str = nullptr;
    Require(_ZNK7WebCore5Range8toStringEv(&str, range.ptr) == &str && str != nullptr);
    const unsigned initialRef = str->refCount;

    {
        auto obj = _ZN3WTF8JSONImpl6Object6createEv();
        std::atomic_ref<unsigned>(str->refCount).fetch_add(2U, std::memory_order_relaxed);
        NKWebKit::WtfAbi::String shared{str};
        auto val = _ZN3WTF8JSONImpl5Value6createERKNS_6StringE(shared);

        constexpr unsigned tableSize = 8U;
        auto* storage = static_cast<unsigned char*>(
            _ZN3WTF16fastZeroedMallocEm(16U + std::size_t(tableSize) * sizeof(NKWebKit::JsonAbi::StringValuePair)));
        auto* table = reinterpret_cast<NKWebKit::JsonAbi::StringValuePair*>(storage + 16U);
        auto* meta = reinterpret_cast<unsigned*>(table);
        meta[-1] = tableSize;
        meta[-2] = tableSize - 1U;
        meta[-3] = 1U;
        meta[-4] = 0U;
        unsigned hash = str->hashAndFlags >> 8U;
        if (!hash) hash = _ZNK3WTF10StringImpl12hashSlowCaseEv(str);
        const unsigned slot = hash & (tableSize - 1U);
        std::atomic_ref<unsigned>(str->refCount).fetch_add(2U, std::memory_order_relaxed);
        table[slot].key.impl = str;
        table[slot].value.ptr = val.Leak();
        obj.Get()->map.table = table;

        std::atomic<bool> failed{false};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < 500; ++i) {
                    const int mode = t & 3;
                    if (mode == 0) {
                        auto constructed = _ZN3WTF8JSONImpl5Value6createERKNS_6StringE(shared);
                        if (!constructed.Get() || constructed.Get()->data.string != str) {
                            failed.store(true);
                            return;
                        }
                    } else if (mode == 1) {
                        NKWebKit::WtfAbi::String out{nullptr};
                        if (!_ZNK3WTF8JSONImpl10ObjectBase9getStringERKNS_6StringERS2_(obj.Get(), shared, out)
                            || out.impl != str) {
                            failed.store(true);
                            return;
                        }
                    } else if (mode == 2) {
                        NKWebKit::WtfAbi::String normalized = _ZN3WTF13normalizedNFCERKNS_6StringE(&shared);
                        if (normalized.impl != str) {
                            failed.store(true);
                            return;
                        }
                    } else {
                        NKWebKit::WtfAbi::String replaced = _ZN3WTF10StringImpl7replaceEDsDs(str, u'Z', u'Q');
                        if (replaced.impl != str) {
                            failed.store(true);
                            return;
                        }
                    }
                }
            });
        }
        for (auto& thread : threads) thread.join();
        Require(!failed.load());
    }
    Require(str->refCount == initialRef);
    NKWebKit::WtfAbi::Release(str);
}

}  // namespace

int main() {
    TestLifecycleAndClone();
    TestSetStartEndCollapseAndSelection();
    TestComparisonsAndPredicates();
    TestToString();
    TestLargeChildListValidation();
    TestConcurrency();
    TestReentrantNodeTypeCallback();
    TestConcurrentRangeAndTreeWalkerRefCounts();
    TestTreeWalkerFailedLastRefDoesNotPublishReplacement();
    TestConcurrentRangeToStringAndStorageMapRetain();
    TestConcurrentRangeToStringJsonAndIcuRetain();
    TestGuestFaultsAndUnimplementedStubs();
    return 0;
}
