#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/WebCoreDumpExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"

#include <cstdint>

namespace WebCore {

enum VisibleContentRectIncludesScrollbars : std::int32_t {
    ExcludeScrollbars = 0,
    IncludeScrollbars = 1
};

}  // namespace WebCore

extern "C" {

void APS5_VABI _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(void* self, const WebCore::IntPoint* offset);
void APS5_VABI _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(void* self, const WebCore::IntPoint* offset);
void APS5_VABI _ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb(void* self, WebCore::ScrollbarMode horizontalMode, WebCore::ScrollbarMode verticalMode, bool horizontalLock, bool verticalLock);
void APS5_VABI _ZN7WebCore10ScrollView17setUseFixedLayoutEb(void* self, bool enable);
void APS5_VABI _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(void* self, const WebCore::IntSize* newSize);
void APS5_VABI _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(void* self, bool flag);
void APS5_VABI _ZN7WebCore10ScrollView21setDelegatesScrollingEb(void* self, bool delegatesScrolling);
void APS5_VABI _ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE(void* self, const WebCore::FloatRect* rect);
void APS5_VABI _ZN7WebCore10ScrollView23setPaintsEntireContentsEb(void* self, bool paintsEntireContents);
void APS5_VABI _ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb(void* self, bool suppressed, bool repaintOnUnsuppress);
void APS5_VABI _ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE(void* self, const WebCore::FloatSize* size);
void APS5_VABI _ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_(void* self, const WebCore::IntPoint* oldOffset, const WebCore::IntPoint* newOffset);
WebCore::IntSize APS5_VABI _ZNK7WebCore10ScrollView10layoutSizeEv(const void* self);
void APS5_VABI _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(const void* self, WebCore::ScrollbarMode* horizontalMode, WebCore::ScrollbarMode* verticalMode);
bool APS5_VABI _ZNK7WebCore10ScrollView14useFixedLayoutEv(const void* self);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point);
WebCore::FloatPoint APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE(const void* self, const WebCore::FloatPoint* point);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point);
WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE(const void* self, const WebCore::FloatRect* rect);
WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18exposedContentRectEv(const void* self);
WebCore::FloatPoint APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE(const void* self, const WebCore::FloatPoint* point);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point);
WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE(const void* self, const WebCore::FloatRect* rect);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(const void* self, WebCore::VisibleContentRectIncludesScrollbars scrollbarInclusion);
WebCore::FloatSize APS5_VABI _ZNK7WebCore10ScrollView21unobscuredContentSizeEv(const void* self);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView22contentsScrollPositionEv(const void* self);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point);
WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(const void* self, WebCore::VisibleContentRectIncludesScrollbars scrollbarInclusion);
WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv(const void* self);

}
