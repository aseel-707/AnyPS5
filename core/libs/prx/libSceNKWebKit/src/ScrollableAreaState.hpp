#pragma once

#include "prx/libSceNKWebKit/include/ScrollableAreaExports.hpp"

#include <cstddef>
#include <cstdint>

namespace NKWebKit {

struct ScrollableAreaState {
    WebCore::IntPoint scrollOrigin{0, 0};

    WebCore::Scrollbar* horizontalScrollbar{nullptr};
    WebCore::Scrollbar* verticalScrollbar{nullptr};

    WebCore::ScrollbarOverlayStyle scrollbarOverlayStyle{WebCore::ScrollbarOverlayStyleDefault};
    WebCore::ScrollableArea::AvailableSizeChangeReason lastAvailableSizeChangeReason{WebCore::ScrollableArea::AvailableSizeChangeReason::AreaSizeChanged};

    bool inLiveResize{false};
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
