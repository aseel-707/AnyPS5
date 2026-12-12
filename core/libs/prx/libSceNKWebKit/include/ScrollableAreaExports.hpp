#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/include/WebCoreDumpExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"

#include <cstdint>
#include <type_traits>

namespace WebCore {

struct Scrollbar;

enum class ScrollbarOrientation : std::uint8_t {
    Horizontal,
    Vertical
};

enum class ScrollGranularity : std::uint8_t {
    Line,
    Page,
    Document,
    Pixel
};

enum class ScrollbarStyle : std::uint8_t {
    AlwaysVisible,
    Overlay
};

enum ScrollbarOverlayStyle : std::uint8_t {
    ScrollbarOverlayStyleDefault,
    ScrollbarOverlayStyleDark,
    ScrollbarOverlayStyleLight
};

enum class ScrollAnimationStatus : std::uint8_t {
    NotAnimating,
    Animating
};

struct ScrollableArea {
    enum class AvailableSizeChangeReason : int {
        ScrollbarsChanged,
        AreaSizeChanged
    };

    enum VisibleContentRectIncludesScrollbars : int {
        ExcludeScrollbars,
        IncludeScrollbars
    };

    enum VisibleContentRectBehavior : int {
        ContentsVisibleRect,
        LegacyIOSDocumentVisibleRect = ContentsVisibleRect
    };
};

static_assert(sizeof(ScrollbarOrientation) == 1);
static_assert(sizeof(ScrollGranularity) == 1);
static_assert(sizeof(ScrollbarStyle) == 1);
static_assert(sizeof(ScrollbarOverlayStyle) == 1);
static_assert(sizeof(ScrollClamping) == 1);
static_assert(sizeof(ScrollAnimationStatus) == 1);
static_assert(sizeof(ScrollableArea::AvailableSizeChangeReason) == 4);
static_assert(sizeof(ScrollableArea::VisibleContentRectIncludesScrollbars) == 4);
static_assert(sizeof(ScrollableArea::VisibleContentRectBehavior) == 4);
static_assert(static_cast<int>(ScrollableArea::ExcludeScrollbars) == 0);
static_assert(static_cast<int>(ScrollableArea::IncludeScrollbars) == 1);
static_assert(static_cast<int>(ScrollableArea::ContentsVisibleRect) == 0);
static_assert(static_cast<std::uint8_t>(ScrollbarOrientation::Horizontal) == 0);
static_assert(static_cast<std::uint8_t>(ScrollbarOrientation::Vertical) == 1);
static_assert(static_cast<std::uint8_t>(ScrollClamping::Unclamped) == 0);
static_assert(static_cast<std::uint8_t>(ScrollClamping::Clamped) == 1);

}

extern "C" {

void APS5_VABI _ZN7WebCore14ScrollableAreaC2Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD0Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD1Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD2Ev(WebCore::ScrollableArea* self);

WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea12scrollOffsetEv(const WebCore::ScrollableArea* self);
WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint position);
WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint offset);

bool APS5_VABI _ZNK7WebCore14ScrollableArea13scrolledToTopEv(const WebCore::ScrollableArea* self);
bool APS5_VABI _ZNK7WebCore14ScrollableArea14scrolledToLeftEv(const WebCore::ScrollableArea* self);
bool APS5_VABI _ZNK7WebCore14ScrollableArea15scrolledToRightEv(const WebCore::ScrollableArea* self);
bool APS5_VABI _ZNK7WebCore14ScrollableArea16scrolledToBottomEv(const WebCore::ScrollableArea* self);

WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(const WebCore::ScrollableArea* self);
WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv(const WebCore::ScrollableArea* self);
WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(const WebCore::ScrollableArea* self);

WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(const WebCore::ScrollableArea* self, WebCore::ScrollableArea::VisibleContentRectBehavior behavior);
WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE(const WebCore::ScrollableArea* self, WebCore::ScrollableArea::VisibleContentRectBehavior behavior);
WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(const WebCore::ScrollableArea* self, WebCore::ScrollableArea::VisibleContentRectIncludesScrollbars scrollbarInclusion, WebCore::ScrollableArea::VisibleContentRectBehavior behavior);

void APS5_VABI _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(WebCore::ScrollableArea* self, const WebCore::IntPoint* position);
void APS5_VABI _ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE(WebCore::ScrollableArea* self, const WebCore::IntPoint* offset);
void APS5_VABI _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(WebCore::ScrollableArea* self, const WebCore::FloatPoint* offset, WebCore::ScrollClamping clamping);

void APS5_VABI _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE(WebCore::ScrollableArea* self, WebCore::ScrollbarOverlayStyle overlayStyle);
void APS5_VABI _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar, WebCore::ScrollbarOrientation orientation);
void APS5_VABI _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar, WebCore::ScrollbarOrientation orientation);
void APS5_VABI _ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb(WebCore::ScrollableArea* self, WebCore::ScrollbarStyle newStyle, bool forceUpdate);
void APS5_VABI _ZN7WebCore14ScrollableArea15contentsResizedEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(WebCore::ScrollableArea* self, WebCore::ScrollableArea::AvailableSizeChangeReason reason);

float APS5_VABI _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(WebCore::ScrollableArea* self, float step, WebCore::ScrollbarOrientation orientation, WebCore::ScrollGranularity granularity);

void APS5_VABI _ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(const WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar);
bool APS5_VABI _ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(const WebCore::ScrollableArea* self);
NKWebKit::WtfAbi::String APS5_VABI _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(const WebCore::ScrollableArea* self);
NKWebKit::WtfAbi::String APS5_VABI _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(const WebCore::ScrollableArea* self);

}
