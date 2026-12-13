#pragma once

#include "SceTypes.hpp"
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

enum ScrollbarOverlayStyle : std::uint8_t {
    ScrollbarOverlayStyleDefault,
    ScrollbarOverlayStyleDark,
    ScrollbarOverlayStyleLight
};

struct ScrollableArea {
    enum class AvailableSizeChangeReason : int {
        ScrollbarsChanged,
        AreaSizeChanged
    };
};

static_assert(sizeof(ScrollbarOrientation) == 1);
static_assert(sizeof(ScrollGranularity) == 1);
static_assert(sizeof(ScrollbarOverlayStyle) == 1);
static_assert(sizeof(ScrollableArea::AvailableSizeChangeReason) == 4);
static_assert(static_cast<std::uint8_t>(ScrollbarOrientation::Horizontal) == 0);
static_assert(static_cast<std::uint8_t>(ScrollbarOrientation::Vertical) == 1);

}

extern "C" {

void APS5_VABI _ZN7WebCore14ScrollableAreaC2Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD0Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD1Ev(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableAreaD2Ev(WebCore::ScrollableArea* self);

WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint position);
WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint offset);

void APS5_VABI _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE(WebCore::ScrollableArea* self, WebCore::ScrollbarOverlayStyle overlayStyle);
void APS5_VABI _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar, WebCore::ScrollbarOrientation orientation);
void APS5_VABI _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar, WebCore::ScrollbarOrientation orientation);
void APS5_VABI _ZN7WebCore14ScrollableArea15contentsResizedEv(WebCore::ScrollableArea* self);
void APS5_VABI _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(WebCore::ScrollableArea* self, WebCore::ScrollableArea::AvailableSizeChangeReason reason);

float APS5_VABI _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(WebCore::ScrollableArea* self, float step, WebCore::ScrollbarOrientation orientation, WebCore::ScrollGranularity granularity);

void APS5_VABI _ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(const WebCore::ScrollableArea* self);
void APS5_VABI _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(const WebCore::ScrollableArea* self, WebCore::Scrollbar* scrollbar);
bool APS5_VABI _ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(const WebCore::ScrollableArea* self);
NKWebKit::WtfAbi::String* APS5_VABI _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(NKWebKit::WtfAbi::String* result, const WebCore::ScrollableArea* self);
NKWebKit::WtfAbi::String* APS5_VABI _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(NKWebKit::WtfAbi::String* result, const WebCore::ScrollableArea* self);

}
