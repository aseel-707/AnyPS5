#include "prx/libSceNKWebKit/include/InventoryExports.hpp"
#include "prx/libSceNKWebKit/include/LegacyExports.hpp"
#include "prx/libSceNKWebKit/include/ScrollableAreaExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/ScrollableAreaState.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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

void TestScrollOriginConversions() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    FakeScrollableArea storage{};
    WebCore::ScrollableArea* area = AsArea(storage);
    _ZN7WebCore14ScrollableAreaC2Ev(area);

    const WebCore::IntPoint defaultFromPos = _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(area, {40, -25});
    Require(defaultFromPos.m_x == 40 && defaultFromPos.m_y == -25);
    const WebCore::IntPoint defaultFromOff = _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(area, {40, -25});
    Require(defaultFromOff.m_x == 40 && defaultFromOff.m_y == -25);

    NKWebKit::ScrollableAreaState config{};
    config.scrollOrigin = {800, -120};
    NKWebKitScrollableAreaConfigure_nid_no_patch(area, &config);

    const WebCore::IntPoint fromPos = _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(area, {-300, 150});
    Require(fromPos.m_x == 500 && fromPos.m_y == 30);

    const WebCore::IntPoint fromOff = _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(area, {500, 30});
    Require(fromOff.m_x == -300 && fromOff.m_y == 150);

    _ZN7WebCore14ScrollableAreaD2Ev(area);
}

void TestStateNotificationsAndControllerDelegation() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    FakeScrollableArea storage{};
    FakeScrollbar hBar{};
    FakeScrollbar vBar{};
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

    _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(hBar), WebCore::ScrollbarOrientation::Horizontal);
    _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(vBar), WebCore::ScrollbarOrientation::Vertical);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.horizontalScrollbar == AsScrollbar(hBar));
    Require(snapshot.verticalScrollbar == AsScrollbar(vBar));

    _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(vBar), WebCore::ScrollbarOrientation::Vertical);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.horizontalScrollbar == AsScrollbar(hBar));
    Require(snapshot.verticalScrollbar == nullptr);

    _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
        area, AsScrollbar(hBar), WebCore::ScrollbarOrientation::Horizontal);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.horizontalScrollbar == nullptr);

    _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(
        area, WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged);
    _ZN7WebCore14ScrollableArea15contentsResizedEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.availableContentSizeChangeCount == 1);
    Require(snapshot.lastAvailableSizeChangeReason == WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged);
    Require(snapshot.contentsResizedCount == 1);

    const float adjusted = _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(
        area, 42.5f, WebCore::ScrollbarOrientation::Vertical, WebCore::ScrollGranularity::Page);
    Require(adjusted == 42.5f);

    Require(_ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(area));

    _ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv(area);
    _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(area);
    _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(area);
    _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(area, AsScrollbar(vBar));
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(snapshot.contentAreaPaintCount == 1);
    Require(snapshot.mouseInContentArea);
    Require(snapshot.mouseMoveCount == 1);
    Require(snapshot.hoveredScrollbar == AsScrollbar(vBar));

    _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(area);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
    Require(!snapshot.mouseInContentArea);

    {
        NKWebKit::WtfAbi::String hState;
        NKWebKit::WtfAbi::String* hRet = _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(&hState, area);
        Require(hRet == &hState);
        Require(hState.impl != nullptr && hState.impl->length == 0);

        NKWebKit::WtfAbi::String vState;
        NKWebKit::WtfAbi::String* vRet = _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(&vState, area);
        Require(vRet == &vState);
        Require(vState.impl != nullptr && vState.impl->length == 0);

        using ByValStringFn = NKWebKit::WtfAbi::String(APS5_VABI*)(const WebCore::ScrollableArea*);
        const auto hByVal = reinterpret_cast<ByValStringFn>(&_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv);
        const auto vByVal = reinterpret_cast<ByValStringFn>(&_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv);
        const NKWebKit::WtfAbi::String hAbi = hByVal(area);
        const NKWebKit::WtfAbi::String vAbi = vByVal(area);
        Require(hAbi.impl != nullptr && hAbi.impl->length == 0);
        Require(vAbi.impl != nullptr && vAbi.impl->length == 0);
    }

    _ZN7WebCore14ScrollableAreaD2Ev(area);
}

void TestRegistryCapacityDoesNotEvictLiveEntries() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    constexpr std::size_t kCapacity = 65536;
    std::vector<FakeScrollableArea> areas(kCapacity + 1);

    for (std::size_t i = 0; i < kCapacity; ++i) {
        _ZN7WebCore14ScrollableAreaC2Ev(AsArea(areas[i]));
    }
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == kCapacity);

    WebCore::ScrollableArea* first = AsArea(areas[0]);
    _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(first);
    _ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE(
        first, WebCore::ScrollbarOverlayStyleLight);
    _ZN7WebCore14ScrollableArea15contentsResizedEv(first);

    WebCore::ScrollableArea* overflow = AsArea(areas[kCapacity]);
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableAreaC2Ev(overflow); },
        "_ZN7WebCore14ScrollableAreaC2Ev");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(overflow); },
        "_ZN7WebCore14ScrollableArea19willStartLiveResizeEv");

    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == kCapacity);

    NKWebKit::ScrollableAreaState firstSnapshot{};
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(first, &firstSnapshot));
    Require(firstSnapshot.inLiveResize);
    Require(firstSnapshot.scrollbarOverlayStyle == WebCore::ScrollbarOverlayStyleLight);
    Require(firstSnapshot.contentsResizedCount == 1);

    _ZN7WebCore14ScrollableArea15contentsResizedEv(first);
    Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(first, &firstSnapshot));
    Require(firstSnapshot.contentsResizedCount == 2);

    _ZN7WebCore14ScrollableAreaD2Ev(AsArea(areas[1]));
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == kCapacity - 1);

    _ZN7WebCore14ScrollableAreaC2Ev(overflow);
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == kCapacity);

    NKWebKitScrollableAreaClearAll_nid_no_patch();
    Require(NKWebKitScrollableAreaTrackedCount_nid_no_patch() == 0);
}

void TestConcurrency() {
    NKWebKitScrollableAreaClearAll_nid_no_patch();
    constexpr int kThreads = 4;
    constexpr int kIterations = 200;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    std::atomic<int> completed{0};

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&completed]() {
            FakeScrollableArea storage{};
            WebCore::ScrollableArea* area = AsArea(storage);
            _ZN7WebCore14ScrollableAreaC2Ev(area);
            for (int i = 0; i < kIterations; ++i) {
                _ZN7WebCore14ScrollableArea15contentsResizedEv(area);
                _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(area);
            }
            NKWebKit::ScrollableAreaState snapshot{};
            Require(NKWebKitScrollableAreaSnapshot_nid_no_patch(area, &snapshot));
            Require(snapshot.contentsResizedCount == static_cast<std::uint64_t>(kIterations));
            Require(snapshot.mouseMoveCount == static_cast<std::uint64_t>(kIterations));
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
    auto* const invalidResult = reinterpret_cast<NKWebKit::WtfAbi::String*>(static_cast<std::uintptr_t>(0x1000));

    FakeScrollableArea validStorage{};
    WebCore::ScrollableArea* validArea = AsArea(validStorage);
    _ZN7WebCore14ScrollableAreaC2Ev(validArea);

    NKWebKit::WtfAbi::String validResult;

    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaC2Ev(nullptr); }, "_ZN7WebCore14ScrollableAreaC2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaC2Ev(invalidArea); }, "_ZN7WebCore14ScrollableAreaC2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaD2Ev(nullptr); }, "_ZN7WebCore14ScrollableAreaD2Ev");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableAreaD1Ev(invalidArea); }, "_ZN7WebCore14ScrollableAreaD2Ev");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(nullptr, {1, 2}); },
        "_ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(invalidArea, {1, 2}); },
        "_ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(nullptr); },
        "_ZN7WebCore14ScrollableArea19willStartLiveResizeEv");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(invalidArea); },
        "_ZN7WebCore14ScrollableArea17willEndLiveResizeEv");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea15contentsResizedEv(nullptr); },
        "_ZN7WebCore14ScrollableArea15contentsResizedEv");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(nullptr, WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged); },
        "_ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE");
    RequireGuestFault([&]() { _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(nullptr, 1.0f, WebCore::ScrollbarOrientation::Vertical, WebCore::ScrollGranularity::Line); },
        "_ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(nullptr); },
        "_ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv");

    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(nullptr, validArea); },
        "_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(invalidResult, validArea); },
        "_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(&validResult, nullptr); },
        "_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(nullptr, validArea); },
        "_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(invalidResult, validArea); },
        "_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv");
    RequireGuestFault([&]() { _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(&validResult, invalidArea); },
        "_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv");

    _ZN7WebCore14ScrollableAreaD2Ev(validArea);

    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea14scrollAnimatorEv(); }, "_ZNK7WebCore14ScrollableArea14scrollAnimatorEv");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea16handleWheelEventERKNS_18PlatformWheelEventE(); }, "_ZN7WebCore14ScrollableArea16handleWheelEventERKNS_18PlatformWheelEventE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea27scrollToOffsetWithAnimationERKNS_10FloatPointENS_14ScrollClampingE(); }, "_ZN7WebCore14ScrollableArea27scrollToOffsetWithAnimationERKNS_10FloatPointENS_14ScrollClampingE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea6scrollENS_15ScrollDirectionENS_17ScrollGranularityEf(); }, "_ZN7WebCore14ScrollableArea6scrollENS_15ScrollDirectionENS_17ScrollGranularityEf");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea19invalidateScrollbarERNS_9ScrollbarERKNS_7IntRectE(); }, "_ZN7WebCore14ScrollableArea19invalidateScrollbarERNS_9ScrollbarERKNS_7IntRectE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea22invalidateScrollCornerERKNS_7IntRectE(); }, "_ZN7WebCore14ScrollableArea22invalidateScrollCornerERKNS_7IntRectE");

    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb(); }, "_ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(); }, "_ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE(); }, "_ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE");
    RequireNotImplemented([&]() { _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(); }, "_ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea12scrollOffsetEv(); }, "_ZNK7WebCore14ScrollableArea12scrollOffsetEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea13scrolledToTopEv(); }, "_ZNK7WebCore14ScrollableArea13scrolledToTopEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea14scrolledToLeftEv(); }, "_ZNK7WebCore14ScrollableArea14scrolledToLeftEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea15scrolledToRightEv(); }, "_ZNK7WebCore14ScrollableArea15scrolledToRightEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea16scrolledToBottomEv(); }, "_ZNK7WebCore14ScrollableArea16scrolledToBottomEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(); }, "_ZNK7WebCore14ScrollableArea17totalContentsSizeEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(); }, "_ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(); }, "_ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv(); }, "_ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(); }, "_ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE");
    RequireNotImplemented([&]() { _ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE(); }, "_ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE");
}

}

int main() {
    TestLifecycle();
    TestScrollOriginConversions();
    TestStateNotificationsAndControllerDelegation();
    TestRegistryCapacityDoesNotEvictLiveEntries();
    TestConcurrency();
    TestGuestFaultPathsAndUnimplementedStubs();
    return 0;
}
