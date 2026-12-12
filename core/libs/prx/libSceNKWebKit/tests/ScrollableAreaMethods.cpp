#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/LegacyExports.hpp"
#include "prx/libSceNKWebKit/include/ScrollableAreaExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/ScrollableAreaState.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

struct FakeScrollableArea {
    std::uint64_t storage[8]{};
};

struct FakeScrollbar {
    std::uint64_t storage[2]{};
};

WebCore::ScrollableArea* AsArea(FakeScrollableArea& fake) {
    return reinterpret_cast<WebCore::ScrollableArea*>(&fake);
}

WebCore::Scrollbar* AsScrollbar(FakeScrollbar& fake) {
    return reinterpret_cast<WebCore::Scrollbar*>(&fake);
}

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "ScrollableAreaMethods check failed at line %u\n", location.line());
        std::abort();
    }
}

template<typename Fn>
void RequireGuestFault(Fn&& fn, const char* expectedSymbol, std::source_location location = std::source_location::current()) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        const std::string expectedPrefix = std::string(expectedSymbol) + " called with an input the console module faults on";
        if (message.find(expectedPrefix) == std::string::npos) {
            std::fprintf(stderr, "Unexpected GuestFault message at line %u: %s (expected prefix: %s)\n",
                location.line(), message.c_str(), expectedPrefix.c_str());
            std::abort();
        }
        caught = true;
    }
    if (!caught) {
        std::fprintf(stderr, "Expected GuestFault for %s at line %u\n", expectedSymbol, location.line());
        std::abort();
    }
}

template<typename Fn>
void RequireNotImplemented(Fn&& fn, const char* expectedSymbol, std::source_location location = std::source_location::current()) {
    bool caught = false;
    try {
        fn();
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        if (message.find(expectedSymbol) == std::string::npos || message.find("not implemented") == std::string::npos) {
            std::fprintf(stderr, "Unexpected NotImplemented message at line %u: %s\n", location.line(), message.c_str());
            std::abort();
        }
        caught = true;
    }
    if (!caught) {
        std::fprintf(stderr, "Expected NotImplemented for %s at line %u\n", expectedSymbol, location.line());
        std::abort();
    }
}

void TestLifecycle() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);

    FakeScrollableArea stackArea{};
    WebCore::ScrollableArea* area = AsArea(stackArea);
    _ZN7WebCore14ScrollableAreaC2Ev(area);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 1);

    NKWebKit::ScrollableAreaState snapshot{};
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.scrollPosition.m_x == 0 && snapshot.scrollPosition.m_y == 0);
    Require(snapshot.scrollOrigin.m_x == 0 && snapshot.scrollOrigin.m_y == 0);
    Require(!snapshot.inLiveResize);
    Require(snapshot.scrollbarOverlayStyle == WebCore::ScrollbarOverlayStyleDefault);

    _ZN7WebCore14ScrollableAreaD2Ev(area);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);
    Require(!NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));

    _ZN7WebCore14ScrollableAreaC2Ev(area);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 1);
    _ZN7WebCore14ScrollableAreaD1Ev(area);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);

    void* heapStorage = _ZN3WTF10fastMallocEm(sizeof(FakeScrollableArea));
    Require(heapStorage != nullptr);
    auto* heapArea = static_cast<WebCore::ScrollableArea*>(heapStorage);
    _ZN7WebCore14ScrollableAreaC2Ev(heapArea);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 1);
    _ZN7WebCore14ScrollableAreaD0Ev(heapArea);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);
}

void TestScrollMathAndBounds() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    FakeScrollableArea storage{};
    WebCore::ScrollableArea* area = AsArea(storage);
    _ZN7WebCore14ScrollableAreaC2Ev(area);

    NKWebKit::ScrollableAreaState config{};
    config.scrollPosition = {120, 240};
    config.scrollOrigin = {800, 0};
    config.visibleSize = {640, 480};
    config.contentsSize = {1600, 2000};
    config.headerHeight = 50;
    config.footerHeight = 70;
    NKWebKitScrollableAreaConfigure_nid_no_patch(area, &config);

    const WebCore::IntSize total = _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(area);
    Require(total.m_width == 1600 && total.m_height == 2120);
    const WebCore::IntSize reachable = _ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv(area);
    Require(reachable.m_width == 1600 && reachable.m_height == 2120);

    const WebCore::IntPoint offset = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(offset.m_x == 920 && offset.m_y == 240);

    const WebCore::IntPoint fromPos = _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(area, {-300, 150});
    Require(fromPos.m_x == 500 && fromPos.m_y == 150);

    const WebCore::IntPoint fromOff = _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(area, {500, 150});
    Require(fromOff.m_x == -300 && fromOff.m_y == 150);

    Require(!_ZNK7WebCore14ScrollableArea13scrolledToTopEv(area));
    Require(!_ZNK7WebCore14ScrollableArea16scrolledToBottomEv(area));
    Require(!_ZNK7WebCore14ScrollableArea14scrolledToLeftEv(area));
    Require(!_ZNK7WebCore14ScrollableArea15scrolledToRightEv(area));

    const WebCore::IntPoint topLeftPos{-800, 0};
    _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(area, &topLeftPos);
    Require(_ZNK7WebCore14ScrollableArea13scrolledToTopEv(area));
    Require(_ZNK7WebCore14ScrollableArea14scrolledToLeftEv(area));
    Require(!_ZNK7WebCore14ScrollableArea16scrolledToBottomEv(area));
    Require(!_ZNK7WebCore14ScrollableArea15scrolledToRightEv(area));
    const WebCore::IntPoint zeroOffset = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(zeroOffset.m_x == 0 && zeroOffset.m_y == 0);

    const WebCore::IntPoint bottomRightOffset{960, 1640};
    _ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE(area, &bottomRightOffset);
    Require(!_ZNK7WebCore14ScrollableArea13scrolledToTopEv(area));
    Require(!_ZNK7WebCore14ScrollableArea14scrolledToLeftEv(area));
    Require(_ZNK7WebCore14ScrollableArea16scrolledToBottomEv(area));
    Require(_ZNK7WebCore14ScrollableArea15scrolledToRightEv(area));
    const WebCore::IntPoint maxOffsetRead = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(maxOffsetRead.m_x == 960 && maxOffsetRead.m_y == 1640);

    const WebCore::FloatPoint overshotOffset{5000.6f, -40.4f};
    _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(
        area, &overshotOffset, WebCore::ScrollClamping::Clamped);
    const WebCore::IntPoint clampedOffset = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(clampedOffset.m_x == 960 && clampedOffset.m_y == 0);

    const WebCore::FloatPoint fractionalOffset{125.6f, 210.4f};
    _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(
        area, &fractionalOffset, WebCore::ScrollClamping::Clamped);
    const WebCore::IntPoint roundedOffset = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(roundedOffset.m_x == 126 && roundedOffset.m_y == 210);

    const WebCore::FloatPoint unclampedOffset{-50.2f, 3000.8f};
    _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(
        area, &unclampedOffset, WebCore::ScrollClamping::Unclamped);
    const WebCore::IntPoint unclampedRead = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(unclampedRead.m_x == -50 && unclampedRead.m_y == 3001);

    const WebCore::FloatPoint nanOffset{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
    _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(
        area, &nanOffset, WebCore::ScrollClamping::Clamped);
    const WebCore::IntPoint nanClamped = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
    Require(nanClamped.m_x == 0 && nanClamped.m_y == 0);

    _ZN7WebCore14ScrollableAreaD2Ev(area);
}

void TestVisibleContentRectAndScrollbars() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    FakeScrollableArea storage{};
    FakeScrollbar hBar{};
    FakeScrollbar vBar{};
    WebCore::ScrollableArea* area = AsArea(storage);
    _ZN7WebCore14ScrollableAreaC2Ev(area);

    NKWebKit::ScrollableAreaState config{};
    config.scrollPosition = {10, 20};
    config.visibleSize = {800, 600};
    config.horizontalScrollbarOccupiedHeight = 15;
    config.verticalScrollbarOccupiedWidth = 17;
    NKWebKitScrollableAreaConfigure_nid_no_patch(area, &config);

    const WebCore::IntSize noBarIntrusion = _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(area);
    Require(noBarIntrusion.m_width == 0 && noBarIntrusion.m_height == 0);

    _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(hBar), WebCore::ScrollbarOrientation::Horizontal);
    _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(vBar), WebCore::ScrollbarOrientation::Vertical);

    const WebCore::IntSize withBarIntrusion = _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(area);
    Require(withBarIntrusion.m_width == 17 && withBarIntrusion.m_height == 15);

    const WebCore::IntRect excl = _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(
        area, WebCore::ScrollableArea::ContentsVisibleRect);
    Require(excl.m_location.m_x == 10 && excl.m_location.m_y == 20);
    Require(excl.m_size.m_width == 800 && excl.m_size.m_height == 600);

    const WebCore::IntRect incl = _ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE(
        area, WebCore::ScrollableArea::ContentsVisibleRect);
    Require(incl.m_location.m_x == 10 && incl.m_location.m_y == 20);
    Require(incl.m_size.m_width == 817 && incl.m_size.m_height == 615);

    const WebCore::IntRect internalIncl = _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(
        area, WebCore::ScrollableArea::IncludeScrollbars, WebCore::ScrollableArea::ContentsVisibleRect);
    Require(internalIncl.m_size.m_width == 817 && internalIncl.m_size.m_height == 615);

    _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(vBar), WebCore::ScrollbarOrientation::Vertical);
    const WebCore::IntSize afterRemoveV = _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(area);
    Require(afterRemoveV.m_width == 0 && afterRemoveV.m_height == 15);

    _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(hBar), WebCore::ScrollbarOrientation::Horizontal);
    const WebCore::IntSize afterRemoveH = _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(area);
    Require(afterRemoveH.m_width == 0 && afterRemoveH.m_height == 0);

    config.visibleSize = {-50, -30};
    NKWebKitScrollableAreaConfigure_nid_no_patch(area, &config);
    const WebCore::IntRect negativeClamped = _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(
        area, WebCore::ScrollableArea::ContentsVisibleRect);
    Require(negativeClamped.m_size.m_width == 0 && negativeClamped.m_size.m_height == 0);

    _ZN7WebCore14ScrollableAreaD2Ev(area);
}

void TestStateNotificationsAndControllerDelegation() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    FakeScrollableArea storage{};
    FakeScrollbar bar{};
    WebCore::ScrollableArea* area = AsArea(storage);
    _ZN7WebCore14ScrollableAreaC2Ev(area);

    NKWebKit::ScrollableAreaState snapshot{};

    _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(area);
    _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.inLiveResize);

    _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(area);
    _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(!snapshot.inLiveResize);

    _ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE(
        area, WebCore::ScrollbarOverlayStyleLight);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.scrollbarOverlayStyle == WebCore::ScrollbarOverlayStyleLight);

    _ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb(
        area, WebCore::ScrollbarStyle::AlwaysVisible, true);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.scrollbarStyle == WebCore::ScrollbarStyle::AlwaysVisible);
    Require(snapshot.availableContentSizeChangeCount == 1);
    Require(snapshot.lastAvailableSizeChangeReason == WebCore::ScrollableArea::AvailableSizeChangeReason::ScrollbarsChanged);

    _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(
        area, WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged);
    _ZN7WebCore14ScrollableArea15contentsResizedEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.availableContentSizeChangeCount == 2);
    Require(snapshot.lastAvailableSizeChangeReason == WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged);
    Require(snapshot.contentsResizedCount == 1);

    const float adjusted = _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(
        area, 42.5f, WebCore::ScrollbarOrientation::Vertical, WebCore::ScrollGranularity::Page);
    Require(adjusted == 42.5f);

    Require(_ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(area));

    _ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv(area);
    _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(area);
    _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(area);
    _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(area, AsScrollbar(bar));
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.contentAreaPaintCount == 1);
    Require(snapshot.mouseInContentArea);
    Require(snapshot.mouseMoveCount == 1);
    Require(snapshot.hoveredScrollbar == AsScrollbar(bar));

    _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(!snapshot.mouseInContentArea);

    {
        const NKWebKit::WtfAbi::String hState = _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(area);
        Require(hState.impl != nullptr && hState.impl->length == 0);
        const NKWebKit::WtfAbi::String vState = _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(area);
        Require(vState.impl != nullptr && vState.impl->length == 0);
    }

    _ZN7WebCore14ScrollableAreaD2Ev(area);
}

void TestConcurrency() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    constexpr int kThreads = 4;
    constexpr int kIterations = 200;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    std::atomic<int> completed{0};

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t, &completed]() {
            FakeScrollableArea storage{};
            WebCore::ScrollableArea* area = AsArea(storage);
            _ZN7WebCore14ScrollableAreaC2Ev(area);
            for (int i = 0; i < kIterations; ++i) {
                const WebCore::IntPoint pos{t * 100 + i, i * 2};
                _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(area, &pos);
                const WebCore::IntPoint off = _ZNK7WebCore14ScrollableArea12scrollOffsetEv(area);
                Require(off.m_x == pos.m_x && off.m_y == pos.m_y);
            }
            _ZN7WebCore14ScrollableAreaD2Ev(area);
            completed.fetch_add(1, std::memory_order_relaxed);
        });
    }

    for (auto& thread : threads) {
        thread.join();
    }
    Require(completed.load(std::memory_order_relaxed) == kThreads);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);
}

void TestGuestFaultPathsAndUnimplementedStubs() {
    auto* const invalidArea = reinterpret_cast<WebCore::ScrollableArea*>(static_cast<std::uintptr_t>(0x1000));
    auto* const invalidPoint = reinterpret_cast<const WebCore::IntPoint*>(static_cast<std::uintptr_t>(0x1000));
    auto* const invalidFloatPoint = reinterpret_cast<const WebCore::FloatPoint*>(static_cast<std::uintptr_t>(0x1000));

    FakeScrollableArea validStorage{};
    WebCore::ScrollableArea* validArea = AsArea(validStorage);
    _ZN7WebCore14ScrollableAreaC2Ev(validArea);

    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaC2Ev(nullptr); }, "_ZN7WebCore14ScrollableAreaC2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaC2Ev(invalidArea); }, "_ZN7WebCore14ScrollableAreaC2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaD2Ev(nullptr); }, "_ZN7WebCore14ScrollableAreaD2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaD1Ev(invalidArea); }, "_ZN7WebCore14ScrollableAreaD2Ev");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea12scrollOffsetEv(nullptr); }, "_ZNK7WebCore14ScrollableArea12scrollOffsetEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea12scrollOffsetEv(invalidArea); }, "_ZNK7WebCore14ScrollableArea12scrollOffsetEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea13scrolledToTopEv(nullptr); }, "_ZNK7WebCore14ScrollableArea13scrolledToTopEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea16scrolledToBottomEv(nullptr); }, "_ZNK7WebCore14ScrollableArea16scrolledToBottomEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea14scrolledToLeftEv(nullptr); }, "_ZNK7WebCore14ScrollableArea14scrolledToLeftEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea15scrolledToRightEv(nullptr); }, "_ZNK7WebCore14ScrollableArea15scrolledToRightEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(nullptr); }, "_ZNK7WebCore14ScrollableArea17totalContentsSizeEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(nullptr); }, "_ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(nullptr, WebCore::ScrollableArea::ContentsVisibleRect); },
        "_ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(validArea, nullptr); },
        "_ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(validArea, invalidPoint); },
        "_ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE(validArea, invalidPoint); },
        "_ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(validArea, invalidFloatPoint, WebCore::ScrollClamping::Clamped); },
        "_ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(nullptr); },
        "_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(invalidArea); },
        "_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv");

    _ZN7WebCore14ScrollableAreaD2Ev(validArea);

    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea14scrollAnimatorEv(); }, "_ZNK7WebCore14ScrollableArea14scrollAnimatorEv");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea16handleWheelEventERKNS_18PlatformWheelEventE(); }, "_ZN7WebCore14ScrollableArea16handleWheelEventERKNS_18PlatformWheelEventE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea27scrollToOffsetWithAnimationERKNS_10FloatPointENS_14ScrollClampingE(); }, "_ZN7WebCore14ScrollableArea27scrollToOffsetWithAnimationERKNS_10FloatPointENS_14ScrollClampingE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea6scrollENS_15ScrollDirectionENS_17ScrollGranularityEf(); }, "_ZN7WebCore14ScrollableArea6scrollENS_15ScrollDirectionENS_17ScrollGranularityEf");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea19invalidateScrollbarERNS_9ScrollbarERKNS_7IntRectE(); }, "_ZN7WebCore14ScrollableArea19invalidateScrollbarERNS_9ScrollbarERKNS_7IntRectE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea22invalidateScrollCornerERKNS_7IntRectE(); }, "_ZN7WebCore14ScrollableArea22invalidateScrollCornerERKNS_7IntRectE");
}

}

int main() {
    TestLifecycle();
    TestScrollMathAndBounds();
    TestVisibleContentRectAndScrollbars();
    TestStateNotificationsAndControllerDelegation();
    TestConcurrency();
    TestGuestFaultPathsAndUnimplementedStubs();
    return 0;
}
