#pragma once

#include "prx/libSceNKWebKit/src/FrameAbi.hpp"
#include "prx/libSceNKWebKit/src/HitTestLocationAbi.hpp"
#include "prx/libSceNKWebKit/src/NodeAbi.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace NKWebKit::WebCoreAbi {

struct HitTestNodeSetNode {
    Node* value;
    HitTestNodeSetNode* prev;
    HitTestNodeSetNode* next;
};

struct HitTestNodeSet {
    HitTestNodeSetNode** table;
    HitTestNodeSetNode* head;
    HitTestNodeSetNode* tail;
};

struct TreeScope {
    ContainerNode* rootNode;
    void* documentScope;
};

struct HitTestResult {
    LegacyHitTestLocation hitTestLocation;
    Node* innerNode;
    Node* innerNonSharedNode;
    WebCore::LayoutPoint pointInInnerNodeFrame;
    WebCore::LayoutPoint localPoint;
    Node* innerURLElement;
    void* scrollbar;
    bool isOverWidget;
    HitTestNodeSet* listBasedTestResult;
};

inline constexpr std::size_t DocumentOffsetFrame = 0x188;

static_assert(sizeof(HitTestNodeSetNode) == 24);
static_assert(alignof(HitTestNodeSetNode) == 8);
static_assert(offsetof(HitTestNodeSetNode, value) == 0);
static_assert(offsetof(HitTestNodeSetNode, prev) == 8);
static_assert(offsetof(HitTestNodeSetNode, next) == 16);
static_assert(std::is_trivially_copyable_v<HitTestNodeSetNode>);

static_assert(sizeof(HitTestNodeSet) == 24);
static_assert(alignof(HitTestNodeSet) == 8);
static_assert(offsetof(HitTestNodeSet, table) == 0);
static_assert(offsetof(HitTestNodeSet, head) == 8);
static_assert(offsetof(HitTestNodeSet, tail) == 16);
static_assert(std::is_trivially_copyable_v<HitTestNodeSet>);

static_assert(sizeof(TreeScope) == 16);
static_assert(alignof(TreeScope) == 8);
static_assert(offsetof(TreeScope, rootNode) == 0);
static_assert(offsetof(TreeScope, documentScope) == 8);
static_assert(std::is_trivially_copyable_v<TreeScope>);

static_assert(sizeof(HitTestResult) == 0x88);
static_assert(alignof(HitTestResult) == 8);
static_assert(offsetof(HitTestResult, hitTestLocation) == 0x00);
static_assert(offsetof(HitTestResult, innerNode) == 0x48);
static_assert(offsetof(HitTestResult, innerNonSharedNode) == 0x50);
static_assert(offsetof(HitTestResult, pointInInnerNodeFrame) == 0x58);
static_assert(offsetof(HitTestResult, localPoint) == 0x60);
static_assert(offsetof(HitTestResult, innerURLElement) == 0x68);
static_assert(offsetof(HitTestResult, scrollbar) == 0x70);
static_assert(offsetof(HitTestResult, isOverWidget) == 0x78);
static_assert(offsetof(HitTestResult, listBasedTestResult) == 0x80);
static_assert(std::is_trivially_copyable_v<HitTestResult>);

}  // namespace NKWebKit::WebCoreAbi
