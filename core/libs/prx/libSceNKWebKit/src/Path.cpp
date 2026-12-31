#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libcairo/include/Context.hpp"
#include "prx/libcairo/include/Path.hpp"
#include "prx/libcairo/include/Surface.hpp"
#include "prx/libSceNKWebKit/include/PathExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/PathAbi.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

constexpr int CairoFormatArgb32 = 0;
constexpr int CairoStatusSuccess = 0;
constexpr int CairoPathMoveTo = 0;
constexpr int CairoPathLineTo = 1;
constexpr int CairoPathCurveTo = 2;
constexpr int CairoPathClosePath = 3;
constexpr float CircleControlPoint = 0.448f;
constexpr std::size_t CairoPathHandleSize = 16;

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() noexcept { errno = savedErrno; }
};

struct GuestWriteScope {
    ErrnoGuard savedErrno;
    GuestArena::HostWrite guard;
    bool ok = false;

    GuestWriteScope(void* address, std::size_t bytes) : guard(address, bytes) {
        ok = address != nullptr && guard.Open() && GuestWritable_nid_no_patch(address, bytes);
    }
};

bool ValidSpan(const void* pointer, std::size_t bytes) {
    if (bytes == 0) return true;
    if (!pointer) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return bytes - 1 <= std::numeric_limits<std::uintptr_t>::max() - address;
}

template<typename T>
bool CopyIn(const void* source, T& out) {
    if (!ValidSpan(source, sizeof(T))) return false;
    const ErrnoGuard guard;
    GuestArena::GuestArenaPrepareHostRead_nid_no_patch(source, sizeof(T));
    return GuestReadable_nid_no_patch(source, sizeof(T)) &&
        GuestCopyIn_nid_no_patch(&out, source, sizeof(T));
}

template<typename T>
bool CopyOut(void* destination, const T& value) {
    if (!ValidSpan(destination, sizeof(T))) return false;
    const GuestWriteScope scope(destination, sizeof(T));
    return scope.ok && GuestCopyOut_nid_no_patch(destination, &value, sizeof(T));
}

template<typename T>
bool WritableObject(void* destination) {
    if (!ValidSpan(destination, sizeof(T))) return false;
    const GuestWriteScope scope(destination, sizeof(T));
    return scope.ok;
}

struct CairoPathState {
    CairoSurface* surface{nullptr};
    CairoContext* context{nullptr};

    CairoPathState() {
        surface = CairoImageSurfaceCreate_nid_no_patch(CairoFormatArgb32, 1, 1);
        if (surface) {
            context = CairoCreate_nid_no_patch(surface);
        }
    }

    ~CairoPathState() {
        if (context) {
            CairoDestroy_nid_no_patch(context);
        }
        if (surface) {
            CairoSurfaceDestroy_nid_no_patch(surface);
        }
    }

    CairoPathState(const CairoPathState&) = delete;
    CairoPathState& operator=(const CairoPathState&) = delete;
};

struct CairoPathDeleter {
    void operator()(CairoPath* path) const {
        if (path) {
            CairoPathDestroy_nid_no_patch(path);
        }
    }
};

using ScopedCairoPath = std::unique_ptr<CairoPath, CairoPathDeleter>;

struct FastMallocDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr) {
            _ZN3WTF8fastFreeEPv(ptr);
        }
    }
};

using ScopedFastMalloc = std::unique_ptr<void, FastMallocDeleter>;

struct PathRegistry {
    std::mutex mutex;
    std::unordered_map<std::uintptr_t, std::unique_ptr<CairoPathState>> entries;
};

PathRegistry& Registry() {
    static PathRegistry instance;
    return instance;
}

CairoPathState* LookupLocked(PathRegistry& registry, WebCore::CairoPath* handle) {
    if (!handle) return nullptr;
    auto it = registry.entries.find(reinterpret_cast<std::uintptr_t>(handle));
    if (it == registry.entries.end()) return nullptr;
    return it->second.get();
}

bool IsRegisteredHandle(WebCore::CairoPath* handle) {
    if (!handle) return false;
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    return LookupLocked(registry, handle) != nullptr;
}

void ReleaseRegisteredHandleNoThrow(WebCore::CairoPath* handle) noexcept {
    if (!handle) return;
    const auto key = reinterpret_cast<std::uintptr_t>(handle);
    std::unique_ptr<CairoPathState> owned;
    bool found = false;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        auto it = registry.entries.find(key);
        if (it != registry.entries.end()) {
            owned = std::move(it->second);
            registry.entries.erase(it);
            found = true;
        }
    }
    owned.reset();
    if (found) {
        _ZN3WTF8fastFreeEPv(handle);
    }
}

struct ScopedPathHandle {
    WebCore::CairoPath* handle{nullptr};

    ScopedPathHandle() = default;
    explicit ScopedPathHandle(WebCore::CairoPath* ptr) : handle(ptr) {}
    ScopedPathHandle(ScopedPathHandle&& other) noexcept : handle(other.release()) {}
    ScopedPathHandle& operator=(ScopedPathHandle&& other) noexcept {
        if (this != &other) {
            reset();
            handle = other.release();
        }
        return *this;
    }
    ScopedPathHandle(const ScopedPathHandle&) = delete;
    ScopedPathHandle& operator=(const ScopedPathHandle&) = delete;
    ~ScopedPathHandle() { reset(); }

    WebCore::CairoPath* get() const noexcept { return handle; }
    WebCore::CairoPath* release() noexcept {
        WebCore::CairoPath* ptr = handle;
        handle = nullptr;
        return ptr;
    }
    void reset() noexcept {
        if (!handle) return;
        ReleaseRegisteredHandleNoThrow(handle);
        handle = nullptr;
    }
};

struct PathRollbackGuard {
    WebCore::Path* target{nullptr};
    WebCore::Path previous{nullptr};
    bool active{false};

    ~PathRollbackGuard() noexcept {
        if (!active || !target) return;
        try {
            CopyOut(target, previous);
        } catch (...) {
        }
    }
};

ScopedPathHandle AllocatePathHandle(const char* func) {
    auto state = std::make_unique<CairoPathState>();
    if (!state->surface || CairoSurfaceStatus_nid_no_patch(state->surface) != CairoStatusSuccess ||
        !state->context || CairoStatus_nid_no_patch(state->context) != CairoStatusSuccess) {
        GuestFault_nid_no_patch(func);
    }
    ScopedFastMalloc guestHandle(_ZN3WTF10fastMallocEm(CairoPathHandleSize));
    if (!guestHandle) {
        GuestFault_nid_no_patch(func);
    }
    const auto key = reinterpret_cast<std::uintptr_t>(guestHandle.get());
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        const auto [it, inserted] = registry.entries.emplace(key, std::move(state));
        if (!inserted) {
            GuestFault_nid_no_patch(func);
        }
    }
    return ScopedPathHandle(static_cast<WebCore::CairoPath*>(guestHandle.release()));
}

void ReleasePathHandle(WebCore::CairoPath* handle, const char* func) {
    if (!handle) return;
    const auto key = reinterpret_cast<std::uintptr_t>(handle);
    std::unique_ptr<CairoPathState> owned;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        auto it = registry.entries.find(key);
        if (it == registry.entries.end()) {
            GuestFault_nid_no_patch(func);
        }
        owned = std::move(it->second);
        registry.entries.erase(it);
    }
    owned.reset();
    _ZN3WTF8fastFreeEPv(handle);
}

ScopedPathHandle ClonePathHandle(WebCore::CairoPath* sourceHandle, const char* func) {
    if (!sourceHandle) return {};
    ScopedCairoPath copiedPath;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CairoPathState* sourceState = LookupLocked(registry, sourceHandle);
        if (!sourceState) {
            GuestFault_nid_no_patch(func);
        }
        copiedPath.reset(CairoCopyPath_nid_no_patch(sourceState->context));
    }
    if (!copiedPath || copiedPath->status != CairoStatusSuccess) {
        GuestFault_nid_no_patch(func);
    }
    ScopedPathHandle newHandle = AllocatePathHandle(func);
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CairoPathState* newState = LookupLocked(registry, newHandle.get());
        if (!newState) {
            GuestFault_nid_no_patch(func);
        }
        CairoAppendPath_nid_no_patch(newState->context, copiedPath.get());
        if (CairoStatus_nid_no_patch(newState->context) != CairoStatusSuccess) {
            GuestFault_nid_no_patch(func);
        }
    }
    return newHandle;
}

WebCore::CairoPath* EnsureHandle(WebCore::Path* self, WebCore::Path& selfCopy, const char* func) {
    if (selfCopy.m_path) {
        return selfCopy.m_path;
    }
    if (!WritableObject<WebCore::Path>(self)) {
        GuestFault_nid_no_patch(func);
    }
    ScopedPathHandle handle = AllocatePathHandle(func);
    const WebCore::Path updated{handle.get()};
    if (!CopyOut(self, updated)) {
        GuestFault_nid_no_patch(func);
    }
    WebCore::CairoPath* published = handle.release();
    selfCopy.m_path = published;
    return published;
}

bool IsRectEmpty(const WebCore::FloatRect& rect) {
    return !(rect.m_size.m_width > 0.0f && rect.m_size.m_height > 0.0f);
}

bool IsRoundedRectRenderable(const WebCore::FloatRoundedRect& roundedRect) {
    const auto& rect = roundedRect.m_rect;
    const auto& radii = roundedRect.m_radii;
    return radii.m_topLeft.m_width >= 0.0f && radii.m_topLeft.m_height >= 0.0f
        && radii.m_bottomLeft.m_width >= 0.0f && radii.m_bottomLeft.m_height >= 0.0f
        && radii.m_topRight.m_width >= 0.0f && radii.m_topRight.m_height >= 0.0f
        && radii.m_bottomRight.m_width >= 0.0f && radii.m_bottomRight.m_height >= 0.0f
        && radii.m_topLeft.m_width + radii.m_topRight.m_width <= rect.m_size.m_width
        && radii.m_bottomLeft.m_width + radii.m_bottomRight.m_width <= rect.m_size.m_width
        && radii.m_topLeft.m_height + radii.m_bottomLeft.m_height <= rect.m_size.m_height
        && radii.m_topRight.m_height + radii.m_bottomRight.m_height <= rect.m_size.m_height;
}

void AddBeziersForRoundedRect(CairoContext* cr, const WebCore::FloatRect& rect,
                              const WebCore::FloatSize& topLeft,
                              const WebCore::FloatSize& topRight,
                              const WebCore::FloatSize& bottomLeft,
                              const WebCore::FloatSize& bottomRight) {
    const double x = rect.m_location.m_x;
    const double y = rect.m_location.m_y;
    const double maxX = static_cast<double>(rect.m_location.m_x) + static_cast<double>(rect.m_size.m_width);
    const double maxY = static_cast<double>(rect.m_location.m_y) + static_cast<double>(rect.m_size.m_height);

    CairoMoveTo_nid_no_patch(cr, x + topLeft.m_width, y);
    CairoLineTo_nid_no_patch(cr, maxX - topRight.m_width, y);
    if (topRight.m_width > 0.0f || topRight.m_height > 0.0f) {
        CairoCurveTo_nid_no_patch(cr,
            maxX - topRight.m_width * CircleControlPoint, y,
            maxX, y + topRight.m_height * CircleControlPoint,
            maxX, y + topRight.m_height);
    }

    CairoLineTo_nid_no_patch(cr, maxX, maxY - bottomRight.m_height);
    if (bottomRight.m_width > 0.0f || bottomRight.m_height > 0.0f) {
        CairoCurveTo_nid_no_patch(cr,
            maxX, maxY - bottomRight.m_height * CircleControlPoint,
            maxX - bottomRight.m_width * CircleControlPoint, maxY,
            maxX - bottomRight.m_width, maxY);
    }

    CairoLineTo_nid_no_patch(cr, x + bottomLeft.m_width, maxY);
    if (bottomLeft.m_width > 0.0f || bottomLeft.m_height > 0.0f) {
        CairoCurveTo_nid_no_patch(cr,
            x + bottomLeft.m_width * CircleControlPoint, maxY,
            x, maxY - bottomLeft.m_height * CircleControlPoint,
            x, maxY - bottomLeft.m_height);
    }

    CairoLineTo_nid_no_patch(cr, x, y + topLeft.m_height);
    if (topLeft.m_width > 0.0f || topLeft.m_height > 0.0f) {
        CairoCurveTo_nid_no_patch(cr,
            x, y + topLeft.m_height * CircleControlPoint,
            x + topLeft.m_width * CircleControlPoint, y,
            x + topLeft.m_width, y);
    }

    CairoClosePath_nid_no_patch(cr);
}

void ConstructDefault(WebCore::Path* self, const char* func) {
    const WebCore::Path empty{nullptr};
    if (!CopyOut(self, empty)) {
        GuestFault_nid_no_patch(func);
    }
}

void ConstructCopy(WebCore::Path* self, const WebCore::Path* other, const char* func) {
    WebCore::Path otherCopy{};
    if (!CopyIn(other, otherCopy)) {
        GuestFault_nid_no_patch(func);
    }
    if (!WritableObject<WebCore::Path>(self)) {
        GuestFault_nid_no_patch(func);
    }
    ScopedPathHandle cloned = ClonePathHandle(otherCopy.m_path, func);
    const WebCore::Path result{cloned.get()};
    if (!CopyOut(self, result)) {
        GuestFault_nid_no_patch(func);
    }
    cloned.release();
}

void ConstructMove(WebCore::Path* self, WebCore::Path* other, const char* func) {
    WebCore::Path otherCopy{};
    if (!CopyIn(other, otherCopy)) {
        GuestFault_nid_no_patch(func);
    }
    if (self == other) {
        if (!WritableObject<WebCore::Path>(self)) {
            GuestFault_nid_no_patch(func);
        }
        return;
    }
    if (!WritableObject<WebCore::Path>(self) || !WritableObject<WebCore::Path>(other)) {
        GuestFault_nid_no_patch(func);
    }
    if (otherCopy.m_path && !IsRegisteredHandle(otherCopy.m_path)) {
        GuestFault_nid_no_patch(func);
    }
    const WebCore::Path empty{nullptr};
    if (!CopyOut(self, otherCopy)) {
        GuestFault_nid_no_patch(func);
    }
    PathRollbackGuard rollback{self, empty, true};
    if (!CopyOut(other, empty)) {
        GuestFault_nid_no_patch(func);
    }
    rollback.active = false;
}

void DestructPath(WebCore::Path* self, const char* func) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(func);
    }
    if (selfCopy.m_path && !IsRegisteredHandle(selfCopy.m_path)) {
        GuestFault_nid_no_patch(func);
    }
    const WebCore::Path empty{nullptr};
    if (!CopyOut(self, empty)) {
        GuestFault_nid_no_patch(func);
    }
    if (selfCopy.m_path) {
        ReleasePathHandle(selfCopy.m_path, func);
    }
}

}  // namespace

extern "C" {

void APS5_VABI _ZN7WebCore4PathC1Ev(WebCore::Path* self) {
    ConstructDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore4PathC2Ev(WebCore::Path* self) {
    ConstructDefault(self, __func__);
}

void APS5_VABI _ZN7WebCore4PathC1ERKS0_(WebCore::Path* self, const WebCore::Path* other) {
    ConstructCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore4PathC2ERKS0_(WebCore::Path* self, const WebCore::Path* other) {
    ConstructCopy(self, other, __func__);
}

void APS5_VABI _ZN7WebCore4PathC1EOS0_(WebCore::Path* self, WebCore::Path* other) {
    ConstructMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore4PathC2EOS0_(WebCore::Path* self, WebCore::Path* other) {
    ConstructMove(self, other, __func__);
}

void APS5_VABI _ZN7WebCore4PathD1Ev(WebCore::Path* self) {
    DestructPath(self, __func__);
}

void APS5_VABI _ZN7WebCore4PathD2Ev(WebCore::Path* self) {
    DestructPath(self, __func__);
}

WebCore::Path* APS5_VABI _ZN7WebCore4PathaSERKS0_(WebCore::Path* self, const WebCore::Path* other) {
    WebCore::Path selfCopy{};
    WebCore::Path otherCopy{};
    if (!CopyIn(self, selfCopy) || !CopyIn(other, otherCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (self == other) {
        return self;
    }
    if (!WritableObject<WebCore::Path>(self)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (selfCopy.m_path && !IsRegisteredHandle(selfCopy.m_path)) {
        GuestFault_nid_no_patch(__func__);
    }
    ScopedPathHandle cloned = ClonePathHandle(otherCopy.m_path, __func__);
    const WebCore::Path updated{cloned.get()};
    if (!CopyOut(self, updated)) {
        GuestFault_nid_no_patch(__func__);
    }
    cloned.release();
    if (selfCopy.m_path) {
        ReleasePathHandle(selfCopy.m_path, __func__);
    }
    return self;
}

WebCore::Path* APS5_VABI _ZN7WebCore4PathaSEOS0_(WebCore::Path* self, WebCore::Path* other) {
    WebCore::Path selfCopy{};
    WebCore::Path otherCopy{};
    if (!CopyIn(self, selfCopy) || !CopyIn(other, otherCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (self == other) {
        return self;
    }
    if (!WritableObject<WebCore::Path>(self) || !WritableObject<WebCore::Path>(other)) {
        GuestFault_nid_no_patch(__func__);
    }
    if ((selfCopy.m_path && !IsRegisteredHandle(selfCopy.m_path)) ||
        (otherCopy.m_path && !IsRegisteredHandle(otherCopy.m_path))) {
        GuestFault_nid_no_patch(__func__);
    }
    const WebCore::Path empty{nullptr};
    if (!CopyOut(self, otherCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    PathRollbackGuard rollback{self, selfCopy, true};
    if (!CopyOut(other, empty)) {
        GuestFault_nid_no_patch(__func__);
    }
    rollback.active = false;
    if (selfCopy.m_path && selfCopy.m_path != otherCopy.m_path) {
        ReleasePathHandle(selfCopy.m_path, __func__);
    }
    return self;
}

void APS5_VABI _ZN7WebCore4Path5clearEv(WebCore::Path* self) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!selfCopy.m_path) {
        return;
    }
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, selfCopy.m_path);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    CairoNewPath_nid_no_patch(state->context);
}

void APS5_VABI _ZN7WebCore4Path6moveToERKNS_10FloatPointE(WebCore::Path* self, const WebCore::FloatPoint* point) {
    WebCore::Path selfCopy{};
    WebCore::FloatPoint pt{};
    if (!CopyIn(self, selfCopy) || !CopyIn(point, pt)) {
        GuestFault_nid_no_patch(__func__);
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    CairoMoveTo_nid_no_patch(state->context, pt.m_x, pt.m_y);
}

void APS5_VABI _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(WebCore::Path* self, const WebCore::FloatPoint* point) {
    WebCore::Path selfCopy{};
    WebCore::FloatPoint pt{};
    if (!CopyIn(self, selfCopy) || !CopyIn(point, pt)) {
        GuestFault_nid_no_patch(__func__);
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    CairoLineTo_nid_no_patch(state->context, pt.m_x, pt.m_y);
}

void APS5_VABI _ZN7WebCore4Path14addQuadCurveToERKNS_10FloatPointES3_(WebCore::Path* self, const WebCore::FloatPoint* controlPoint, const WebCore::FloatPoint* endPoint) {
    WebCore::Path selfCopy{};
    WebCore::FloatPoint cp{};
    WebCore::FloatPoint end{};
    if (!CopyIn(self, selfCopy) || !CopyIn(controlPoint, cp) || !CopyIn(endPoint, end)) {
        GuestFault_nid_no_patch(__func__);
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    double x = 0.0;
    double y = 0.0;
    CairoGetCurrentPoint_nid_no_patch(state->context, &x, &y);
    const double x1 = cp.m_x;
    const double y1 = cp.m_y;
    const double x2 = end.m_x;
    const double y2 = end.m_y;
    CairoCurveTo_nid_no_patch(state->context,
        x + (2.0 / 3.0) * (x1 - x), y + (2.0 / 3.0) * (y1 - y),
        x2 + (2.0 / 3.0) * (x1 - x2), y2 + (2.0 / 3.0) * (y1 - y2),
        x2, y2);
}

void APS5_VABI _ZN7WebCore4Path16addBezierCurveToERKNS_10FloatPointES3_S3_(WebCore::Path* self, const WebCore::FloatPoint* controlPoint1, const WebCore::FloatPoint* controlPoint2, const WebCore::FloatPoint* endPoint) {
    WebCore::Path selfCopy{};
    WebCore::FloatPoint cp1{};
    WebCore::FloatPoint cp2{};
    WebCore::FloatPoint end{};
    if (!CopyIn(self, selfCopy) || !CopyIn(controlPoint1, cp1) || !CopyIn(controlPoint2, cp2) || !CopyIn(endPoint, end)) {
        GuestFault_nid_no_patch(__func__);
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    CairoCurveTo_nid_no_patch(state->context, cp1.m_x, cp1.m_y, cp2.m_x, cp2.m_y, end.m_x, end.m_y);
}

void APS5_VABI _ZN7WebCore4Path14addRoundedRectERKNS_9FloatRectERKNS_9FloatSizeENS0_19RoundedRectStrategyE(WebCore::Path* self, const WebCore::FloatRect* rect, const WebCore::FloatSize* roundingRadii, WebCore::PathRoundedRectStrategy) {
    WebCore::Path selfCopy{};
    WebCore::FloatRect rectCopy{};
    WebCore::FloatSize radius{};
    if (!CopyIn(self, selfCopy) || !CopyIn(rect, rectCopy) || !CopyIn(roundingRadii, radius)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (IsRectEmpty(rectCopy)) {
        return;
    }
    const float halfWidth = rectCopy.m_size.m_width / 2.0f;
    const float halfHeight = rectCopy.m_size.m_height / 2.0f;
    if (radius.m_width < 0.0f) {
        radius.m_width = std::max(0.0f, radius.m_height);
    }
    if (radius.m_height < 0.0f) {
        radius.m_height = std::max(0.0f, radius.m_width);
    }
    if (radius.m_width > halfWidth) {
        radius.m_width = halfWidth;
    }
    if (radius.m_height > halfHeight) {
        radius.m_height = halfHeight;
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    AddBeziersForRoundedRect(state->context, rectCopy, radius, radius, radius, radius);
}

void APS5_VABI _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(WebCore::Path* self, const WebCore::FloatRoundedRect* roundedRect, WebCore::PathRoundedRectStrategy) {
    WebCore::Path selfCopy{};
    WebCore::FloatRoundedRect roundedCopy{};
    if (!CopyIn(self, selfCopy) || !CopyIn(roundedRect, roundedCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (IsRectEmpty(roundedCopy.m_rect)) {
        return;
    }
    WebCore::CairoPath* handle = EnsureHandle(self, selfCopy, __func__);
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, handle);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!IsRoundedRectRenderable(roundedCopy)) {
        CairoRectangle_nid_no_patch(state->context,
            roundedCopy.m_rect.m_location.m_x, roundedCopy.m_rect.m_location.m_y,
            roundedCopy.m_rect.m_size.m_width, roundedCopy.m_rect.m_size.m_height);
        return;
    }
    AddBeziersForRoundedRect(state->context, roundedCopy.m_rect,
        roundedCopy.m_radii.m_topLeft, roundedCopy.m_radii.m_topRight,
        roundedCopy.m_radii.m_bottomLeft, roundedCopy.m_radii.m_bottomRight);
}

void APS5_VABI _ZN7WebCore4Path12closeSubpathEv(WebCore::Path* self) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!selfCopy.m_path) {
        return;
    }
    auto& registry = Registry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    CairoPathState* state = LookupLocked(registry, selfCopy.m_path);
    if (!state) {
        GuestFault_nid_no_patch(__func__);
    }
    CairoClosePath_nid_no_patch(state->context);
}

bool APS5_VABI _ZNK7WebCore4Path6isNullEv(const WebCore::Path* self) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    return selfCopy.m_path == nullptr;
}

std::size_t APS5_VABI _ZNK7WebCore4Path12elementCountEv(const WebCore::Path* self) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!selfCopy.m_path) {
        return 0;
    }
    ScopedCairoPath copiedPath;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CairoPathState* state = LookupLocked(registry, selfCopy.m_path);
        if (!state) {
            GuestFault_nid_no_patch(__func__);
        }
        copiedPath.reset(CairoCopyPath_nid_no_patch(state->context));
    }
    if (!copiedPath || copiedPath->status != 0 || !copiedPath->data || copiedPath->num_data <= 0) {
        return 0;
    }
    std::size_t count = 0;
    for (int i = 0; i < copiedPath->num_data;) {
        const int length = copiedPath->data[i].header.length;
        if (length <= 0 || i > copiedPath->num_data - length) {
            break;
        }
        ++count;
        i += length;
    }
    return count;
}

WebCore::FloatRect APS5_VABI _ZNK7WebCore4Path16fastBoundingRectEv(const WebCore::Path* self) {
    WebCore::Path selfCopy{};
    if (!CopyIn(self, selfCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!selfCopy.m_path) {
        return WebCore::FloatRect{};
    }
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CairoPathState* state = LookupLocked(registry, selfCopy.m_path);
        if (!state) {
            GuestFault_nid_no_patch(__func__);
        }
        CairoPathExtents_nid_no_patch(state->context, &x0, &y0, &x1, &y1);
    }
    WebCore::FloatRect result{};
    result.m_location.m_x = static_cast<float>(x0);
    result.m_location.m_y = static_cast<float>(y0);
    result.m_size.m_width = static_cast<float>(x1 - x0);
    result.m_size.m_height = static_cast<float>(y1 - y0);
    return result;
}

void APS5_VABI _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(const WebCore::Path* self, const WebCore::PathApplierFunction* function) {
    WebCore::Path selfCopy{};
    WebCore::PathApplierFunction functionCopy{};
    if (!CopyIn(self, selfCopy) || !CopyIn(function, functionCopy)) {
        GuestFault_nid_no_patch(__func__);
    }
    if (!selfCopy.m_path) {
        return;
    }
    if (!functionCopy.callableWrapper) {
        GuestFault_nid_no_patch(__func__);
    }
    WebCore::PathApplierCallableWrapper wrapperCopy{};
    WebCore::PathApplierCallableWrapperVtable vtableCopy{};
    if (!CopyIn(functionCopy.callableWrapper, wrapperCopy) || !CopyIn(wrapperCopy.vtable, vtableCopy) || !vtableCopy.call) {
        GuestFault_nid_no_patch(__func__);
    }
    std::vector<WebCore::PathElement> elements;
    {
        auto& registry = Registry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        CairoPathState* state = LookupLocked(registry, selfCopy.m_path);
        if (!state) {
            GuestFault_nid_no_patch(__func__);
        }
        ScopedCairoPath copiedPath(CairoCopyPath_nid_no_patch(state->context));
        if (copiedPath && copiedPath->status == 0 && copiedPath->data && copiedPath->num_data > 0) {
            for (int i = 0; i < copiedPath->num_data;) {
                const CairoPathData* data = &copiedPath->data[i];
                const int length = data->header.length;
                if (length <= 0 || i > copiedPath->num_data - length) {
                    break;
                }
                WebCore::PathElement element{};
                bool valid = true;
                switch (data->header.type) {
                case CairoPathMoveTo:
                    if (length >= 2) {
                        element.type = WebCore::PathElementType::MoveToPoint;
                        element.points[0] = WebCore::FloatPoint{static_cast<float>(data[1].point.x), static_cast<float>(data[1].point.y)};
                    } else {
                        valid = false;
                    }
                    break;
                case CairoPathLineTo:
                    if (length >= 2) {
                        element.type = WebCore::PathElementType::AddLineToPoint;
                        element.points[0] = WebCore::FloatPoint{static_cast<float>(data[1].point.x), static_cast<float>(data[1].point.y)};
                    } else {
                        valid = false;
                    }
                    break;
                case CairoPathCurveTo:
                    if (length >= 4) {
                        element.type = WebCore::PathElementType::AddCurveToPoint;
                        element.points[0] = WebCore::FloatPoint{static_cast<float>(data[1].point.x), static_cast<float>(data[1].point.y)};
                        element.points[1] = WebCore::FloatPoint{static_cast<float>(data[2].point.x), static_cast<float>(data[2].point.y)};
                        element.points[2] = WebCore::FloatPoint{static_cast<float>(data[3].point.x), static_cast<float>(data[3].point.y)};
                    } else {
                        valid = false;
                    }
                    break;
                case CairoPathClosePath:
                    element.type = WebCore::PathElementType::CloseSubpath;
                    break;
                default:
                    valid = false;
                    break;
                }
                if (valid) {
                    elements.push_back(element);
                }
                i += length;
            }
        }
    }
    for (const auto& element : elements) {
        vtableCopy.call(functionCopy.callableWrapper, element);
    }
}

}

namespace NKWebKit::WebCoreAbi {

namespace {

template<typename TPath>
CairoContext* EnsureAbiContext(TPath& self) {
    if (!self.context) self.context = CairoCreatePathContext_nid_no_patch();
    return self.context;
}

template<typename TPath>
void ReplaceAbiContext(TPath& self, CairoContext* context) {
    CairoContext* const old = self.context;
    self.context = context;
    if (old) CairoDestroyPathContext_nid_no_patch(old);
}

template<typename TPath>
void CopyAbiElements(TPath& self, const TPath& other) {
    if (!other.elements) {
        self.elements.reset();
        return;
    }
    if (!self.elements) {
        self.elements.emplace();
        if constexpr (std::is_same_v<TPath, Path610>) self.elements->Reserve(other.elements->Capacity());
    }
    if (other.elements->Size() > self.elements->Capacity()) self.elements->Clear();
    self.elements->Reserve(other.elements->Size());
    self.elements->Resize(0);
    self.elements->Append(other.elements->begin(), other.elements->Size());
}

template<typename TPath>
void CopyAbiContents(TPath& self, const TPath& other) {
    CairoAppendPathAndMatrix_nid_no_patch(EnsureAbiContext(self), other.context);
    CopyAbiElements(self, other);
}

template<typename TPath>
void ClearAbiPath(TPath& self) {
    if (!self.context) return;
    CairoResetPath_nid_no_patch(self.context);
    self.elements.emplace();
}

}  // namespace

template<typename TPath>
void ConstructPath(TPath& self, const TPath& other) {
    new (&self) TPath;
    if (other.context) CopyAbiContents(self, other);
}

template<typename TPath>
void AssignPath(TPath& self, const TPath& other) {
    if (&self == &other) return;
    if (!other.context) {
        ReplaceAbiContext(self, nullptr);
        self.elements.emplace();
        return;
    }
    ClearAbiPath(self);
    CopyAbiContents(self, other);
}

template<typename TPath>
void DestroyPath(TPath& self) {
    self.elements.reset();
    ReplaceAbiContext(self, nullptr);
}

template void ConstructPath(Path& self, const Path& other);
template void ConstructPath(Path610& self, const Path610& other);
template void AssignPath(Path& self, const Path& other);
template void AssignPath(Path610& self, const Path610& other);
template void DestroyPath(Path& self);
template void DestroyPath(Path610& self);

}  // namespace NKWebKit::WebCoreAbi
