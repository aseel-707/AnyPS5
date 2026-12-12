#include "prx/libc/include/General.hpp"
#include "prx/libSceNKWebKit/include/ScrollViewExports.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <type_traits>
#include <unordered_map>

namespace WebCore {

namespace {

static_assert(sizeof(IntPoint) == 8 && alignof(IntPoint) == 4);
static_assert(std::is_trivially_copyable_v<IntPoint> && std::is_trivially_destructible_v<IntPoint>);
static_assert(sizeof(IntSize) == 8 && alignof(IntSize) == 4);
static_assert(std::is_trivially_copyable_v<IntSize> && std::is_trivially_destructible_v<IntSize>);
static_assert(sizeof(IntRect) == 16 && alignof(IntRect) == 4);
static_assert(std::is_trivially_copyable_v<IntRect> && std::is_trivially_destructible_v<IntRect>);
static_assert(sizeof(FloatPoint) == 8 && alignof(FloatPoint) == 4);
static_assert(std::is_trivially_copyable_v<FloatPoint> && std::is_trivially_destructible_v<FloatPoint>);
static_assert(sizeof(FloatSize) == 8 && alignof(FloatSize) == 4);
static_assert(std::is_trivially_copyable_v<FloatSize> && std::is_trivially_destructible_v<FloatSize>);
static_assert(sizeof(FloatRect) == 16 && alignof(FloatRect) == 4);
static_assert(std::is_trivially_copyable_v<FloatRect> && std::is_trivially_destructible_v<FloatRect>);
static_assert(sizeof(ScrollbarMode) == 1);
static_assert(sizeof(VisibleContentRectIncludesScrollbars) == 4);

constexpr std::uintptr_t kScrollableAreaSubobjectOffset = 64;

struct ScrollViewState {
    IntPoint scrollOffset{};
    IntSize fixedLayoutSize{};
    FloatSize unobscuredContentSize{};
    FloatRect exposedContentRect{};
    ScrollbarMode horizontalScrollbarMode{ScrollbarMode::Auto};
    ScrollbarMode verticalScrollbarMode{ScrollbarMode::Auto};
    bool horizontalScrollbarLock{false};
    bool verticalScrollbarLock{false};
    bool useFixedLayout{false};
    bool delegatesScrolling{false};
    bool paintsEntireContents{false};
    bool scrollbarsSuppressed{false};
    bool hasExposedContentRect{false};
};

std::mutex& StateMutex() {
    static std::mutex* const mutex = new std::mutex();
    return *mutex;
}

std::unordered_map<const void*, ScrollViewState>& StateTable() {
    static std::unordered_map<const void*, ScrollViewState>* const table =
        new std::unordered_map<const void*, ScrollViewState>();
    return *table;
}

void RequireReadableSelf(const void* self, const char* func) {
    if (self == nullptr || !GuestReadable_nid_no_patch(self, 1)) {
        GuestFault_nid_no_patch(func);
    }
}

void RequireWritableSelf(void* self, const char* func) {
    if (self == nullptr || !GuestWritable_nid_no_patch(self, 1)) {
        GuestFault_nid_no_patch(func);
    }
}

template <typename T>
T ReadGuest(const T* ptr, const char* func) {
    if (ptr == nullptr) {
        GuestFault_nid_no_patch(func);
    }
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, ptr, sizeof(T))) {
        GuestFault_nid_no_patch(func);
    }
    return value;
}

int WrappingAdd(int a, int b) {
    return static_cast<int>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

int WrappingSub(int a, int b) {
    return static_cast<int>(static_cast<std::uint32_t>(a) - static_cast<std::uint32_t>(b));
}

int TruncateFloatToInt(float value) {
    if (!std::isfinite(value)) {
        return 0;
    }
    if (value >= static_cast<float>(std::numeric_limits<int>::max())) {
        return std::numeric_limits<int>::max();
    }
    if (value <= static_cast<float>(std::numeric_limits<int>::min())) {
        return std::numeric_limits<int>::min();
    }
    return static_cast<int>(value);
}

ScrollViewState SnapshotState(const void* self) {
    std::lock_guard<std::mutex> lock(StateMutex());
    const auto it = StateTable().find(self);
    if (it == StateTable().end()) {
        return ScrollViewState{};
    }
    return it->second;
}

IntRect ComputeUnobscuredContentRect(const ScrollViewState& state, VisibleContentRectIncludesScrollbars) {
    return IntRect{
        state.scrollOffset,
        IntSize{
            TruncateFloatToInt(state.unobscuredContentSize.m_width),
            TruncateFloatToInt(state.unobscuredContentSize.m_height)
        }
    };
}

IntPoint ContentsToRootViewPoint(const ScrollViewState& state, const IntPoint& point) {
    if (state.delegatesScrolling) {
        return point;
    }
    return IntPoint{
        WrappingSub(point.m_x, state.scrollOffset.m_x),
        WrappingSub(point.m_y, state.scrollOffset.m_y)
    };
}

FloatPoint ContentsToRootViewFloatPoint(const ScrollViewState& state, const FloatPoint& point) {
    if (state.delegatesScrolling) {
        return point;
    }
    return FloatPoint{
        point.m_x - static_cast<float>(state.scrollOffset.m_x),
        point.m_y - static_cast<float>(state.scrollOffset.m_y)
    };
}

IntPoint RootViewToContentsPoint(const ScrollViewState& state, const IntPoint& point) {
    if (state.delegatesScrolling) {
        return point;
    }
    return IntPoint{
        WrappingAdd(point.m_x, state.scrollOffset.m_x),
        WrappingAdd(point.m_y, state.scrollOffset.m_y)
    };
}

FloatPoint RootViewToContentsFloatPoint(const ScrollViewState& state, const FloatPoint& point) {
    if (state.delegatesScrolling) {
        return point;
    }
    return FloatPoint{
        point.m_x + static_cast<float>(state.scrollOffset.m_x),
        point.m_y + static_cast<float>(state.scrollOffset.m_y)
    };
}

void ApplyScrollbarModes(ScrollViewState& state, ScrollbarMode horizontalMode, ScrollbarMode verticalMode, bool horizontalLock, bool verticalLock) {
    if (!state.horizontalScrollbarLock) {
        state.horizontalScrollbarMode = horizontalMode;
    }
    if (!state.verticalScrollbarLock) {
        state.verticalScrollbarMode = verticalMode;
    }
    if (horizontalLock) {
        state.horizontalScrollbarLock = true;
    }
    if (verticalLock) {
        state.verticalScrollbarLock = true;
    }
}

}  // namespace

}  // namespace WebCore

extern "C" {

void APS5_VABI _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(void* self, const WebCore::IntPoint* offset) {
    WebCore::RequireWritableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(offset, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].scrollOffset = value;
}

void APS5_VABI _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(void* self, const WebCore::IntPoint* offset) {
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(self);
    if (self == nullptr || address < WebCore::kScrollableAreaSubobjectOffset) {
        GuestFault_nid_no_patch(__func__);
    }
    void* const scrollViewSelf = reinterpret_cast<void*>(address - WebCore::kScrollableAreaSubobjectOffset);
    WebCore::RequireWritableSelf(scrollViewSelf, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(offset, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[scrollViewSelf].scrollOffset = value;
}

void APS5_VABI _ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb(void* self, WebCore::ScrollbarMode horizontalMode, WebCore::ScrollbarMode verticalMode, bool horizontalLock, bool verticalLock) {
    WebCore::RequireWritableSelf(self, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::ApplyScrollbarModes(WebCore::StateTable()[self], horizontalMode, verticalMode, horizontalLock, verticalLock);
}

void APS5_VABI _ZN7WebCore10ScrollView17setUseFixedLayoutEb(void* self, bool enable) {
    WebCore::RequireWritableSelf(self, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].useFixedLayout = enable;
}

void APS5_VABI _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(void* self, const WebCore::IntSize* newSize) {
    WebCore::RequireWritableSelf(self, __func__);
    const WebCore::IntSize value = WebCore::ReadGuest(newSize, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].fixedLayoutSize = value;
}

void APS5_VABI _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(void* self, bool flag) {
    WebCore::RequireWritableSelf(self, __func__);
    const WebCore::ScrollbarMode mode = flag ? WebCore::ScrollbarMode::Auto : WebCore::ScrollbarMode::AlwaysOff;
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::ApplyScrollbarModes(WebCore::StateTable()[self], mode, mode, false, false);
}

void APS5_VABI _ZN7WebCore10ScrollView21setDelegatesScrollingEb(void* self, bool delegatesScrolling) {
    WebCore::RequireWritableSelf(self, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].delegatesScrolling = delegatesScrolling;
}

void APS5_VABI _ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE(void* self, const WebCore::FloatRect* rect) {
    WebCore::RequireWritableSelf(self, __func__);
    const WebCore::FloatRect value = WebCore::ReadGuest(rect, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    auto& state = WebCore::StateTable()[self];
    state.exposedContentRect = value;
    state.hasExposedContentRect = true;
}

void APS5_VABI _ZN7WebCore10ScrollView23setPaintsEntireContentsEb(void* self, bool paintsEntireContents) {
    WebCore::RequireWritableSelf(self, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].paintsEntireContents = paintsEntireContents;
}

void APS5_VABI _ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb(void* self, bool suppressed, bool) {
    WebCore::RequireWritableSelf(self, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].scrollbarsSuppressed = suppressed;
}

void APS5_VABI _ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE(void* self, const WebCore::FloatSize* size) {
    WebCore::RequireWritableSelf(self, __func__);
    const WebCore::FloatSize value = WebCore::ReadGuest(size, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].unobscuredContentSize = value;
}

void APS5_VABI _ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_(void* self, const WebCore::IntPoint* oldOffset, const WebCore::IntPoint* newOffset) {
    WebCore::RequireWritableSelf(self, __func__);
    static_cast<void>(WebCore::ReadGuest(oldOffset, __func__));
    const WebCore::IntPoint updated = WebCore::ReadGuest(newOffset, __func__);
    std::lock_guard<std::mutex> lock(WebCore::StateMutex());
    WebCore::StateTable()[self].scrollOffset = updated;
}

WebCore::IntSize APS5_VABI _ZNK7WebCore10ScrollView10layoutSizeEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    if (state.useFixedLayout && state.fixedLayoutSize.m_width > 0 && state.fixedLayoutSize.m_height > 0) {
        return state.fixedLayoutSize;
    }
    return WebCore::ComputeUnobscuredContentRect(state, WebCore::ExcludeScrollbars).m_size;
}

void APS5_VABI _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(const void* self, WebCore::ScrollbarMode* horizontalMode, WebCore::ScrollbarMode* verticalMode) {
    WebCore::RequireReadableSelf(self, __func__);
    if (horizontalMode == nullptr || verticalMode == nullptr ||
        !GuestWritable_nid_no_patch(horizontalMode, sizeof(*horizontalMode)) ||
        !GuestWritable_nid_no_patch(verticalMode, sizeof(*verticalMode))) {
        GuestFault_nid_no_patch(__func__);
    }
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    if (!GuestCopyOut_nid_no_patch(horizontalMode, &state.horizontalScrollbarMode, sizeof(state.horizontalScrollbarMode)) ||
        !GuestCopyOut_nid_no_patch(verticalMode, &state.verticalScrollbarMode, sizeof(state.verticalScrollbarMode))) {
        GuestFault_nid_no_patch(__func__);
    }
}

bool APS5_VABI _ZNK7WebCore10ScrollView14useFixedLayoutEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    return WebCore::SnapshotState(self).useFixedLayout;
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::IntRect{WebCore::ContentsToRootViewPoint(state, value.m_location), value.m_size};
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::ContentsToRootViewPoint(state, value);
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::IntRect{WebCore::RootViewToContentsPoint(state, value.m_location), value.m_size};
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::RootViewToContentsPoint(state, value);
}

WebCore::FloatPoint APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE(const void* self, const WebCore::FloatPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::FloatPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::ContentsToRootViewFloatPoint(state, value);
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::IntRect{WebCore::ContentsToRootViewPoint(state, value.m_location), value.m_size};
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::ContentsToRootViewPoint(state, value);
}

WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE(const void* self, const WebCore::FloatRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::FloatRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::FloatRect{WebCore::ContentsToRootViewFloatPoint(state, value.m_location), value.m_size};
}

WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18exposedContentRectEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    if (state.hasExposedContentRect) {
        return state.exposedContentRect;
    }
    const WebCore::IntRect unobscured = WebCore::ComputeUnobscuredContentRect(state, WebCore::ExcludeScrollbars);
    return WebCore::FloatRect{
        WebCore::FloatPoint{static_cast<float>(unobscured.m_location.m_x), static_cast<float>(unobscured.m_location.m_y)},
        WebCore::FloatSize{static_cast<float>(unobscured.m_size.m_width), static_cast<float>(unobscured.m_size.m_height)}
    };
}

WebCore::FloatPoint APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE(const void* self, const WebCore::FloatPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::FloatPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::RootViewToContentsFloatPoint(state, value);
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE(const void* self, const WebCore::IntRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::IntRect{WebCore::RootViewToContentsPoint(state, value.m_location), value.m_size};
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::RootViewToContentsPoint(state, value);
}

WebCore::FloatRect APS5_VABI _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE(const void* self, const WebCore::FloatRect* rect) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::FloatRect value = WebCore::ReadGuest(rect, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::FloatRect{WebCore::RootViewToContentsFloatPoint(state, value.m_location), value.m_size};
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(const void* self, WebCore::VisibleContentRectIncludesScrollbars scrollbarInclusion) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::ComputeUnobscuredContentRect(state, scrollbarInclusion);
}

WebCore::FloatSize APS5_VABI _ZNK7WebCore10ScrollView21unobscuredContentSizeEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    return WebCore::SnapshotState(self).unobscuredContentSize;
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView22contentsScrollPositionEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    return WebCore::SnapshotState(self).scrollOffset;
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE(const void* self, const WebCore::IntPoint* point) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::IntPoint value = WebCore::ReadGuest(point, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::RootViewToContentsPoint(state, value);
}

WebCore::IntRect APS5_VABI _ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(const void* self, WebCore::VisibleContentRectIncludesScrollbars scrollbarInclusion) {
    WebCore::RequireReadableSelf(self, __func__);
    const WebCore::ScrollViewState state = WebCore::SnapshotState(self);
    return WebCore::ComputeUnobscuredContentRect(state, scrollbarInclusion);
}

WebCore::IntPoint APS5_VABI _ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv(const void* self) {
    WebCore::RequireReadableSelf(self, __func__);
    return WebCore::SnapshotState(self).scrollOffset;
}

}
