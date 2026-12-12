// Derived from neonmodder123/PS5-WebKit-11.x/Source/WebCore/platform/ScrollableArea.cpp@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
// Derived from neonmodder123/PS5-WebKit-11.x/Source/WebCore/platform/ScrollbarsController.h@80f77e94c63ee7202eec3d4b5b1a021dd89011ba
// Derived from WebKit/WebKit/Source/WebCore/platform/ScrollableArea.cpp@c55364d53f971f63a709976f168d932d558b8909
/*
 * Copyright (c) 2010, Google Inc. All rights reserved.
 * Copyright (C) 2008, 2011, 2014-2016 Apple Inc. All Rights Reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *     * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *     * Neither the name of Google Inc. nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */
/*
 * Copyright (C) 2021 Apple Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. AND ITS CONTRIBUTORS ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL APPLE INC. OR ITS CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "prx/libc/include/General.hpp"
#include "prx/libSceNKWebKit/include/ScrollableAreaExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/ScrollableAreaState.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <mutex>
#include <type_traits>
#include <unordered_map>

namespace {

static_assert(sizeof(WebCore::IntPoint) == 8);
static_assert(std::is_trivially_copyable_v<WebCore::IntPoint>);
static_assert(std::is_trivially_destructible_v<WebCore::IntPoint>);
static_assert(sizeof(WebCore::IntSize) == 8);
static_assert(std::is_trivially_copyable_v<WebCore::IntSize>);
static_assert(std::is_trivially_destructible_v<WebCore::IntSize>);
static_assert(sizeof(WebCore::IntRect) == 16);
static_assert(std::is_trivially_copyable_v<WebCore::IntRect>);
static_assert(std::is_trivially_destructible_v<WebCore::IntRect>);
static_assert(sizeof(WebCore::FloatPoint) == 8);
static_assert(std::is_trivially_copyable_v<WebCore::FloatPoint>);
static_assert(std::is_trivially_destructible_v<WebCore::FloatPoint>);
static_assert(sizeof(NKWebKit::WtfAbi::String) == 8);
static_assert(!std::is_trivially_copyable_v<NKWebKit::WtfAbi::String>);
static_assert(!std::is_trivially_destructible_v<NKWebKit::WtfAbi::String>);

constexpr std::size_t kMaxTrackedScrollableAreas = 65536;

std::mutex& RegistryMutex() {
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<const void*, NKWebKit::ScrollableAreaState>& RegistryMap() {
    static std::unordered_map<const void*, NKWebKit::ScrollableAreaState> map;
    return map;
}

void RequireReadableObject(const void* pointer, const char* functionName) {
    if (!pointer || !GuestReadable_nid_no_patch(pointer, sizeof(void*))) {
        GuestFault_nid_no_patch(functionName);
    }
}

void RequireWritableObject(void* pointer, const char* functionName) {
    if (!pointer || !GuestWritable_nid_no_patch(pointer, sizeof(void*))) {
        GuestFault_nid_no_patch(functionName);
    }
}

template<typename T>
T ReadGuestValue(const T* pointer, const char* functionName) {
    T value{};
    if (!pointer || !GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T))) {
        GuestFault_nid_no_patch(functionName);
    }
    return value;
}

int ClampInt64ToInt(std::int64_t value) {
    if (value > std::numeric_limits<int>::max()) {
        return std::numeric_limits<int>::max();
    }
    if (value < std::numeric_limits<int>::min()) {
        return std::numeric_limits<int>::min();
    }
    return static_cast<int>(value);
}

int AddInt(int a, int b) {
    return ClampInt64ToInt(static_cast<std::int64_t>(a) + static_cast<std::int64_t>(b));
}

int SubInt(int a, int b) {
    return ClampInt64ToInt(static_cast<std::int64_t>(a) - static_cast<std::int64_t>(b));
}

int RoundedInt(float value) {
    if (std::isnan(value)) {
        return 0;
    }
    if (value >= static_cast<float>(std::numeric_limits<int>::max())) {
        return std::numeric_limits<int>::max();
    }
    if (value <= static_cast<float>(std::numeric_limits<int>::min())) {
        return std::numeric_limits<int>::min();
    }
    return static_cast<int>(std::lround(value));
}

NKWebKit::ScrollableAreaState ReadState(const void* self) {
    std::lock_guard<std::mutex> lock(RegistryMutex());
    const auto& map = RegistryMap();
    const auto it = map.find(self);
    if (it == map.end()) {
        return NKWebKit::ScrollableAreaState{};
    }
    return it->second;
}

NKWebKit::ScrollableAreaState& EnsureStateLocked(const void* self) {
    auto& map = RegistryMap();
    auto it = map.find(self);
    if (it != map.end()) {
        return it->second;
    }
    if (map.size() >= kMaxTrackedScrollableAreas) {
        map.erase(map.begin());
    }
    return map.emplace(self, NKWebKit::ScrollableAreaState{}).first->second;
}

WebCore::IntSize ComputeTotalContentsSize(const NKWebKit::ScrollableAreaState& state) {
    const int heightWithHeader = AddInt(state.contentsSize.m_height, state.headerHeight);
    return WebCore::IntSize{
        state.contentsSize.m_width,
        AddInt(heightWithHeader, state.footerHeight)
    };
}

WebCore::IntPoint ComputeMinimumScrollPosition(const NKWebKit::ScrollableAreaState& state) {
    return WebCore::IntPoint{
        SubInt(0, state.scrollOrigin.m_x),
        SubInt(0, state.scrollOrigin.m_y)
    };
}

WebCore::IntPoint ComputeMaximumScrollPosition(const NKWebKit::ScrollableAreaState& state) {
    const WebCore::IntSize total = ComputeTotalContentsSize(state);
    const WebCore::IntPoint maxOffset{
        SubInt(total.m_width, state.visibleSize.m_width),
        SubInt(total.m_height, state.visibleSize.m_height)
    };
    return WebCore::IntPoint{
        SubInt(maxOffset.m_x, state.scrollOrigin.m_x),
        SubInt(maxOffset.m_y, state.scrollOrigin.m_y)
    };
}

float ClampFloatAxis(float value, float minValue, float maxValue) {
    if (std::isnan(value)) {
        return minValue;
    }
    return std::max(minValue, std::min(maxValue, value));
}

void ApplyScrollPositionLocked(NKWebKit::ScrollableAreaState& state, WebCore::IntPoint newPosition, WebCore::FloatPoint animatorPosition) {
    state.lastScrollDelta = WebCore::IntSize{
        SubInt(newPosition.m_x, state.scrollPosition.m_x),
        SubInt(newPosition.m_y, state.scrollPosition.m_y)
    };
    state.scrollPosition = newPosition;
    state.animatorPosition = animatorPosition;
}

}

extern "C" {

void NKWebKitScrollableAreaConfigure_nid_no_patch(const void* self, const NKWebKit::ScrollableAreaState* state) {
    if (!self || !state) {
        return;
    }
    std::lock_guard<std::mutex> lock(RegistryMutex());
    EnsureStateLocked(self) = *state;
}

bool NKWebKitScrollableAreaSnapshot_nid_no_patch(const void* self, NKWebKit::ScrollableAreaState* outState) {
    if (!self || !outState) {
        return false;
    }
    std::lock_guard<std::mutex> lock(RegistryMutex());
    const auto& map = RegistryMap();
    const auto it = map.find(self);
    if (it == map.end()) {
        return false;
    }
    *outState = it->second;
    return true;
}

std::size_t NKWebKitScrollableAreaTrackedCount_nid_no_patch() {
    std::lock_guard<std::mutex> lock(RegistryMutex());
    return RegistryMap().size();
}

void NKWebKitScrollableAreaClearAll_nid_no_patch() {
    std::lock_guard<std::mutex> lock(RegistryMutex());
    RegistryMap().clear();
}

void APS5_VABI _ZN7WebCore14ScrollableAreaC2Ev(WebCore::ScrollableArea* self) {
    RequireWritableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    EnsureStateLocked(self) = NKWebKit::ScrollableAreaState{};
}

void APS5_VABI _ZN7WebCore14ScrollableAreaD2Ev(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    RegistryMap().erase(self);
}

void APS5_VABI _ZN7WebCore14ScrollableAreaD1Ev(WebCore::ScrollableArea* self) {
    _ZN7WebCore14ScrollableAreaD2Ev(self);
}

void APS5_VABI _ZN7WebCore14ScrollableAreaD0Ev(WebCore::ScrollableArea* self) {
    _ZN7WebCore14ScrollableAreaD1Ev(self);
    _ZN3WTF8fastFreeEPv(self);
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint offset) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return WebCore::IntPoint{
        SubInt(offset.m_x, state.scrollOrigin.m_x),
        SubInt(offset.m_y, state.scrollOrigin.m_y)
    };
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE(const WebCore::ScrollableArea* self, WebCore::IntPoint position) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return WebCore::IntPoint{
        AddInt(position.m_x, state.scrollOrigin.m_x),
        AddInt(position.m_y, state.scrollOrigin.m_y)
    };
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore14ScrollableArea12scrollOffsetEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return WebCore::IntPoint{
        AddInt(state.scrollPosition.m_x, state.scrollOrigin.m_x),
        AddInt(state.scrollPosition.m_y, state.scrollOrigin.m_y)
    };
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea13scrolledToTopEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return state.scrollPosition.m_y <= ComputeMinimumScrollPosition(state).m_y;
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea16scrolledToBottomEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return state.scrollPosition.m_y >= ComputeMaximumScrollPosition(state).m_y;
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea14scrolledToLeftEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return state.scrollPosition.m_x <= ComputeMinimumScrollPosition(state).m_x;
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea15scrolledToRightEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return state.scrollPosition.m_x >= ComputeMaximumScrollPosition(state).m_x;
}

WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    return ComputeTotalContentsSize(ReadState(self));
}

WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv(const WebCore::ScrollableArea* self) {
    return _ZNK7WebCore14ScrollableArea17totalContentsSizeEv(self);
}

WebCore::IntSize APS5_VABI _ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    return WebCore::IntSize{
        state.verticalScrollbar ? state.verticalScrollbarOccupiedWidth : 0,
        state.horizontalScrollbar ? state.horizontalScrollbarOccupiedHeight : 0
    };
}

WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(
    const WebCore::ScrollableArea* self,
    WebCore::ScrollableArea::VisibleContentRectIncludesScrollbars scrollbarInclusion,
    WebCore::ScrollableArea::VisibleContentRectBehavior) {
    RequireReadableObject(self, __func__);
    const auto state = ReadState(self);
    int verticalScrollbarWidth = 0;
    int horizontalScrollbarHeight = 0;
    if (scrollbarInclusion == WebCore::ScrollableArea::IncludeScrollbars) {
        if (state.verticalScrollbar) {
            verticalScrollbarWidth = state.verticalScrollbarOccupiedWidth;
        }
        if (state.horizontalScrollbar) {
            horizontalScrollbarHeight = state.horizontalScrollbarOccupiedHeight;
        }
    }
    return WebCore::IntRect{
        state.scrollPosition,
        WebCore::IntSize{
            std::max(0, AddInt(state.visibleSize.m_width, verticalScrollbarWidth)),
            std::max(0, AddInt(state.visibleSize.m_height, horizontalScrollbarHeight))
        }
    };
}

WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE(
    const WebCore::ScrollableArea* self,
    WebCore::ScrollableArea::VisibleContentRectBehavior behavior) {
    return _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(
        self, WebCore::ScrollableArea::ExcludeScrollbars, behavior);
}

WebCore::IntRect APS5_VABI _ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE(
    const WebCore::ScrollableArea* self,
    WebCore::ScrollableArea::VisibleContentRectBehavior behavior) {
    return _ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE(
        self, WebCore::ScrollableArea::IncludeScrollbars, behavior);
}

void APS5_VABI _ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE(WebCore::ScrollableArea* self, const WebCore::IntPoint* position) {
    RequireReadableObject(self, __func__);
    const WebCore::IntPoint target = ReadGuestValue(position, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    ApplyScrollPositionLocked(
        state,
        target,
        WebCore::FloatPoint{static_cast<float>(target.m_x), static_cast<float>(target.m_y)});
}

void APS5_VABI _ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE(WebCore::ScrollableArea* self, const WebCore::IntPoint* offset) {
    RequireReadableObject(self, __func__);
    const WebCore::IntPoint targetOffset = ReadGuestValue(offset, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    const WebCore::IntPoint position{
        SubInt(targetOffset.m_x, state.scrollOrigin.m_x),
        SubInt(targetOffset.m_y, state.scrollOrigin.m_y)
    };
    ApplyScrollPositionLocked(
        state,
        position,
        WebCore::FloatPoint{static_cast<float>(position.m_x), static_cast<float>(position.m_y)});
}

void APS5_VABI _ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE(
    WebCore::ScrollableArea* self,
    const WebCore::FloatPoint* offset,
    WebCore::ScrollClamping clamping) {
    RequireReadableObject(self, __func__);
    const WebCore::FloatPoint targetOffset = ReadGuestValue(offset, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    WebCore::FloatPoint position{
        targetOffset.m_x - static_cast<float>(state.scrollOrigin.m_x),
        targetOffset.m_y - static_cast<float>(state.scrollOrigin.m_y)
    };
    if (clamping == WebCore::ScrollClamping::Clamped) {
        const WebCore::IntPoint minPos = ComputeMinimumScrollPosition(state);
        const WebCore::IntPoint maxPos = ComputeMaximumScrollPosition(state);
        position.m_x = ClampFloatAxis(position.m_x, static_cast<float>(minPos.m_x), static_cast<float>(maxPos.m_x));
        position.m_y = ClampFloatAxis(position.m_y, static_cast<float>(minPos.m_y), static_cast<float>(maxPos.m_y));
    }
    const WebCore::IntPoint rounded{RoundedInt(position.m_x), RoundedInt(position.m_y)};
    state.scrollClamping = clamping;
    state.scrollAnimationStatus = WebCore::ScrollAnimationStatus::NotAnimating;
    ApplyScrollPositionLocked(state, rounded, position);
}

void APS5_VABI _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    if (state.inLiveResize) {
        return;
    }
    state.inLiveResize = true;
}

void APS5_VABI _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    if (!state.inLiveResize) {
        return;
    }
    state.inLiveResize = false;
}

void APS5_VABI _ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE(
    WebCore::ScrollableArea* self,
    WebCore::ScrollbarOverlayStyle overlayStyle) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    state.scrollbarOverlayStyle = overlayStyle;
}

void APS5_VABI _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
    WebCore::ScrollableArea* self,
    WebCore::Scrollbar* scrollbar,
    WebCore::ScrollbarOrientation orientation) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    if (orientation == WebCore::ScrollbarOrientation::Vertical) {
        state.verticalScrollbar = scrollbar;
    } else {
        state.horizontalScrollbar = scrollbar;
    }
}

void APS5_VABI _ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
    WebCore::ScrollableArea* self,
    WebCore::Scrollbar* scrollbar,
    WebCore::ScrollbarOrientation orientation) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    if (orientation == WebCore::ScrollbarOrientation::Vertical) {
        if (state.verticalScrollbar == scrollbar || scrollbar == nullptr) {
            state.verticalScrollbar = nullptr;
            state.verticalScrollbarOccupiedWidth = 0;
        }
    } else {
        if (state.horizontalScrollbar == scrollbar || scrollbar == nullptr) {
            state.horizontalScrollbar = nullptr;
            state.horizontalScrollbarOccupiedHeight = 0;
        }
    }
}

void APS5_VABI _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(
    WebCore::ScrollableArea* self,
    WebCore::ScrollableArea::AvailableSizeChangeReason reason) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    state.lastAvailableSizeChangeReason = reason;
    ++state.availableContentSizeChangeCount;
}

void APS5_VABI _ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb(
    WebCore::ScrollableArea* self,
    WebCore::ScrollbarStyle newStyle,
    bool) {
    RequireReadableObject(self, __func__);
    {
        std::lock_guard<std::mutex> lock(RegistryMutex());
        auto& state = EnsureStateLocked(self);
        state.scrollbarStyle = newStyle;
    }
    _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(
        self, WebCore::ScrollableArea::AvailableSizeChangeReason::ScrollbarsChanged);
}

void APS5_VABI _ZN7WebCore14ScrollableArea15contentsResizedEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    ++state.contentsResizedCount;
}

float APS5_VABI _ZN7WebCore14ScrollableArea31adjustScrollStepForFixedContentEfNS_20ScrollbarOrientationENS_17ScrollGranularityE(
    WebCore::ScrollableArea* self,
    float step,
    WebCore::ScrollbarOrientation,
    WebCore::ScrollGranularity) {
    RequireReadableObject(self, __func__);
    return step;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    ++state.contentAreaPaintCount;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    state.mouseInContentArea = true;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    state.mouseInContentArea = false;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    ++state.mouseMoveCount;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(
    const WebCore::ScrollableArea* self,
    WebCore::Scrollbar* scrollbar) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self);
    state.hoveredScrollbar = scrollbar;
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    return true;
}

NKWebKit::WtfAbi::String APS5_VABI _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    return NKWebKit::WtfAbi::String(NKWebKit::WtfAbi::EmptyStringImpl());
}

NKWebKit::WtfAbi::String APS5_VABI _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    return NKWebKit::WtfAbi::String(NKWebKit::WtfAbi::EmptyStringImpl());
}

}
