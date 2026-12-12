#pragma once

#include "prx/libSceNKWebKit/include/ScrollableAreaExports.hpp"

#include <cstddef>
#include <cstdint>

namespace NKWebKit {

struct ScrollableAreaState {
    WebCore::IntPoint scrollPosition{0, 0};
    WebCore::IntPoint scrollOrigin{0, 0};
    WebCore::IntSize visibleSize{0, 0};
    WebCore::IntSize contentsSize{0, 0};
    int headerHeight{0};
    int footerHeight{0};

    WebCore::Scrollbar* horizontalScrollbar{nullptr};
    WebCore::Scrollbar* verticalScrollbar{nullptr};
    int horizontalScrollbarOccupiedHeight{0};
    int verticalScrollbarOccupiedWidth{0};

    WebCore::FloatPoint animatorPosition{0.0f, 0.0f};
    WebCore::IntSize lastScrollDelta{0, 0};

    WebCore::ScrollClamping scrollClamping{WebCore::ScrollClamping::Clamped};
    WebCore::ScrollbarOverlayStyle scrollbarOverlayStyle{WebCore::ScrollbarOverlayStyleDefault};
    WebCore::ScrollbarStyle scrollbarStyle{WebCore::ScrollbarStyle::Overlay};
    WebCore::ScrollAnimationStatus scrollAnimationStatus{WebCore::ScrollAnimationStatus::NotAnimating};
    WebCore::ScrollableArea::AvailableSizeChangeReason lastAvailableSizeChangeReason{WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged};

    bool inLiveResize{false};
    bool scrollOriginChanged{false};
    bool mouseInContentArea{false};
    WebCore::Scrollbar* hoveredScrollbar{nullptr};

    std::uint64_t contentsResizedCount{0};
    std::uint64_t availableContentSizeChangeCount{0};
    std::uint64_t contentAreaPaintCount{0};
    std::uint64_t mouseMoveCount{0};
};

}

extern "C" {

void NKWebKitScrollableAreaConfigure_nid_no_patch(const void* self, const NKWebKit::ScrollableAreaState* state);
bool NKWebKitScrollableAreaSnapshot_nid_no_patch(const void* self, NKWebKit::ScrollableAreaState* outState);
std::size_t NKWebKitScrollableAreaTrackedCount_nid_no_patch();
void NKWebKitScrollableAreaClearAll_nid_no_patch();

}
