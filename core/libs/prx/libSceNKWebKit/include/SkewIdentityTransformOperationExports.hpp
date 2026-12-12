#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/PerspectiveTransformOperationExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

template<typename TOperation>
struct TransformOperationOwnedRef {
    TOperation* m_ptr{nullptr};

    TransformOperationOwnedRef() = default;
    explicit TransformOperationOwnedRef(TOperation* ptr) : m_ptr(ptr) {}
    TransformOperationOwnedRef(const TransformOperationOwnedRef&) = delete;
    TransformOperationOwnedRef& operator=(const TransformOperationOwnedRef&) = delete;
    TransformOperationOwnedRef(TransformOperationOwnedRef&& other) noexcept : m_ptr(other.m_ptr) {
        other.m_ptr = nullptr;
    }
    TransformOperationOwnedRef& operator=(TransformOperationOwnedRef&& other) noexcept {
        if (this != &other) {
            reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }
    ~TransformOperationOwnedRef() {
        reset();
    }

    TOperation* get() const { return m_ptr; }
    TOperation* operator->() const { return m_ptr; }
    TOperation& operator*() const { return *m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }

    TOperation* leakRef() noexcept {
        TOperation* ptr = m_ptr;
        m_ptr = nullptr;
        return ptr;
    }

    void reset() {
        TOperation* ptr = m_ptr;
        m_ptr = nullptr;
        if (!ptr)
            return;
        auto* base = reinterpret_cast<LegacyTransformOperation*>(ptr);
        if (--base->m_refCount == 0) {
            base->m_refCount = 1;
            using DeletingDestructor = void (APS5_VABI*)(void*);
            auto* vtable = static_cast<DeletingDestructor*>(base->m_vptr);
            vtable[1](ptr);
        }
    }
};

struct SkewTransformOperation {
    LegacyTransformOperation m_base;
    double m_angleX;
    double m_angleY;
};

struct IdentityTransformOperation {
    LegacyTransformOperation m_base;
};

static_assert(sizeof(TransformOperationOwnedRef<LegacyTransformOperation>) == sizeof(void*));
static_assert(alignof(TransformOperationOwnedRef<LegacyTransformOperation>) == alignof(void*));
static_assert(!std::is_trivially_destructible_v<TransformOperationOwnedRef<LegacyTransformOperation>>);
static_assert(sizeof(SkewTransformOperation) == 32);
static_assert(offsetof(SkewTransformOperation, m_base) == 0);
static_assert(offsetof(SkewTransformOperation, m_angleX) == 16);
static_assert(offsetof(SkewTransformOperation, m_angleY) == 24);
static_assert(std::is_standard_layout_v<SkewTransformOperation>);
static_assert(std::is_trivially_copyable_v<SkewTransformOperation>);
static_assert(sizeof(IdentityTransformOperation) == 16);
static_assert(offsetof(IdentityTransformOperation, m_base) == 0);
static_assert(std::is_standard_layout_v<IdentityTransformOperation>);
static_assert(std::is_trivially_copyable_v<IdentityTransformOperation>);

} // namespace WebCore

extern "C" {

WebCore::TransformOperationOwnedRef<WebCore::SkewTransformOperation> APS5_VABI _ZN7WebCore22SkewTransformOperation6createEddNS_18TransformOperation13OperationTypeE(double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationC1EddNS_18TransformOperation13OperationTypeE(WebCore::SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationC2EddNS_18TransformOperation13OperationTypeE(WebCore::SkewTransformOperation* self, double angleX, double angleY, std::uint32_t type);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD0Ev(WebCore::SkewTransformOperation* self);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD1Ev(WebCore::SkewTransformOperation* self);
void APS5_VABI _ZN7WebCore22SkewTransformOperationD2Ev(WebCore::SkewTransformOperation* self);
double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleXEv(const WebCore::SkewTransformOperation* self);
double APS5_VABI _ZNK7WebCore22SkewTransformOperation6angleYEv(const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation10isIdentityEv(const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation27isAffectedByTransformOriginEv(const WebCore::SkewTransformOperation* self);
WebCore::TransformOperationOwnedRef<WebCore::LegacyTransformOperation> APS5_VABI _ZNK7WebCore22SkewTransformOperation5cloneEv(const WebCore::SkewTransformOperation* self);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperationeqERKNS_18TransformOperationE(const WebCore::SkewTransformOperation* self, const WebCore::LegacyTransformOperation& other);
bool APS5_VABI _ZNK7WebCore22SkewTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::SkewTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperationOwnedRef<WebCore::LegacyTransformOperation> APS5_VABI _ZN7WebCore22SkewTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::SkewTransformOperation* self, const WebCore::LegacyTransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore22SkewTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::SkewTransformOperation* self, NKWebKit::WtfAbi::TextStream& ts);

WebCore::TransformOperationOwnedRef<WebCore::IdentityTransformOperation> APS5_VABI _ZN7WebCore26IdentityTransformOperation6createEv();
void APS5_VABI _ZN7WebCore26IdentityTransformOperationC1Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationC2Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD0Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD1Ev(WebCore::IdentityTransformOperation* self);
void APS5_VABI _ZN7WebCore26IdentityTransformOperationD2Ev(WebCore::IdentityTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation10isIdentityEv(const WebCore::IdentityTransformOperation* self);
WebCore::TransformOperationOwnedRef<WebCore::LegacyTransformOperation> APS5_VABI _ZNK7WebCore26IdentityTransformOperation5cloneEv(const WebCore::IdentityTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperationeqERKNS_18TransformOperationE(const WebCore::IdentityTransformOperation* self, const WebCore::LegacyTransformOperation& other);
bool APS5_VABI _ZNK7WebCore26IdentityTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::IdentityTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::TransformOperationOwnedRef<WebCore::LegacyTransformOperation> APS5_VABI _ZN7WebCore26IdentityTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::IdentityTransformOperation* self, const WebCore::LegacyTransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore26IdentityTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::IdentityTransformOperation* self, NKWebKit::WtfAbi::TextStream& ts);

}
