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

#include <cstdint>
#include <limits>
#include <mutex>
#include <type_traits>
#include <unordered_map>

namespace {

static_assert(sizeof(WebCore::IntPoint) == 8);
static_assert(std::is_trivially_copyable_v<WebCore::IntPoint>);
static_assert(std::is_trivially_destructible_v<WebCore::IntPoint>);
static_assert(sizeof(NKWebKit::WtfAbi::String) == 8);
static_assert(sizeof(NKWebKit::WtfAbi::String) == sizeof(NKWebKit::WtfAbi::StringImpl*));
static_assert(offsetof(NKWebKit::WtfAbi::String, impl) == 0);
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

void RequireWritableSize(void* pointer, std::size_t size, const char* functionName) {
    if (!pointer || !GuestWritable_nid_no_patch(pointer, size)) {
        GuestFault_nid_no_patch(functionName);
    }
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

NKWebKit::ScrollableAreaState ReadState(const void* self) {
    std::lock_guard<std::mutex> lock(RegistryMutex());
    const auto& map = RegistryMap();
    const auto it = map.find(self);
    if (it == map.end()) {
        return NKWebKit::ScrollableAreaState{};
    }
    return it->second;
}

NKWebKit::ScrollableAreaState& EnsureStateLocked(const void* self, const char* functionName) {
    auto& map = RegistryMap();
    auto it = map.find(self);
    if (it != map.end()) {
        return it->second;
    }
    if (map.size() >= kMaxTrackedScrollableAreas) {
        NotImplemented_nid_no_patch(functionName);
    }
    return map.emplace(self, NKWebKit::ScrollableAreaState{}).first->second;
}

NKWebKit::WtfAbi::String* WriteEmptyScrollbarState(
    NKWebKit::WtfAbi::String* result,
    const WebCore::ScrollableArea* self,
    const char* functionName) {
    RequireWritableSize(result, sizeof(NKWebKit::WtfAbi::String), functionName);
    RequireReadableObject(self, functionName);
    NKWebKit::WtfAbi::StringImpl* impl = NKWebKit::WtfAbi::EmptyStringImpl();
    if (!GuestCopyOut_nid_no_patch(result, &impl, sizeof(impl))) {
        NKWebKit::WtfAbi::Release(impl);
        GuestFault_nid_no_patch(functionName);
    }
    return result;
}

}

extern "C" {

void NKWebKitScrollableAreaConfigure_nid_no_patch(const void* self, const NKWebKit::ScrollableAreaState* state) {
    if (!self || !state) {
        return;
    }
    std::lock_guard<std::mutex> lock(RegistryMutex());
    EnsureStateLocked(self, __func__) = *state;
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
    RequireWritableSize(self, sizeof(void*), __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    EnsureStateLocked(self, __func__) = NKWebKit::ScrollableAreaState{};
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

void APS5_VABI _ZN7WebCore14ScrollableArea19willStartLiveResizeEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    if (state.inLiveResize) {
        return;
    }
    state.inLiveResize = true;
}

void APS5_VABI _ZN7WebCore14ScrollableArea17willEndLiveResizeEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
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
    auto& state = EnsureStateLocked(self, __func__);
    state.scrollbarOverlayStyle = overlayStyle;
}

void APS5_VABI _ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE(
    WebCore::ScrollableArea* self,
    WebCore::Scrollbar* scrollbar,
    WebCore::ScrollbarOrientation orientation) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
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
    auto& state = EnsureStateLocked(self, __func__);
    if (orientation == WebCore::ScrollbarOrientation::Vertical) {
        if (state.verticalScrollbar == scrollbar || scrollbar == nullptr) {
            state.verticalScrollbar = nullptr;
        }
    } else {
        if (state.horizontalScrollbar == scrollbar || scrollbar == nullptr) {
            state.horizontalScrollbar = nullptr;
        }
    }
}

void APS5_VABI _ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE(
    WebCore::ScrollableArea* self,
    WebCore::ScrollableArea::AvailableSizeChangeReason reason) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    state.lastAvailableSizeChangeReason = reason;
    ++state.availableContentSizeChangeCount;
}

void APS5_VABI _ZN7WebCore14ScrollableArea15contentsResizedEv(WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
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
    auto& state = EnsureStateLocked(self, __func__);
    ++state.contentAreaPaintCount;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    state.mouseInContentArea = true;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    state.mouseInContentArea = false;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    ++state.mouseMoveCount;
}

void APS5_VABI _ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE(
    const WebCore::ScrollableArea* self,
    WebCore::Scrollbar* scrollbar) {
    RequireReadableObject(self, __func__);
    std::lock_guard<std::mutex> lock(RegistryMutex());
    auto& state = EnsureStateLocked(self, __func__);
    state.hoveredScrollbar = scrollbar;
}

bool APS5_VABI _ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv(const WebCore::ScrollableArea* self) {
    RequireReadableObject(self, __func__);
    return true;
}

NKWebKit::WtfAbi::String* APS5_VABI _ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv(
    NKWebKit::WtfAbi::String* result,
    const WebCore::ScrollableArea* self) {
    return WriteEmptyScrollbarState(result, self, __func__);
}

NKWebKit::WtfAbi::String* APS5_VABI _ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv(
    NKWebKit::WtfAbi::String* result,
    const WebCore::ScrollableArea* self) {
    return WriteEmptyScrollbarState(result, self, __func__);
}

}
