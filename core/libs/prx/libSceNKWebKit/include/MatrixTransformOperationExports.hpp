#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/include/RegionExports.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace WebCore {

struct alignas(16) Matrix3DTransformOperation : TransformOperation {
    TransformationMatrix m_matrix;
};

static_assert(sizeof(Matrix3DTransformOperation) == 144);
static_assert(alignof(Matrix3DTransformOperation) == 16);
static_assert(std::is_trivially_copyable_v<Matrix3DTransformOperation>);

template<typename T>
struct MatrixTransformOperationRef {
    T* m_ptr{nullptr};

    MatrixTransformOperationRef() = default;
    explicit MatrixTransformOperationRef(T* ptr) : m_ptr(ptr) {}
    MatrixTransformOperationRef(const MatrixTransformOperationRef&) = delete;
    MatrixTransformOperationRef& operator=(const MatrixTransformOperationRef&) = delete;
    MatrixTransformOperationRef(MatrixTransformOperationRef&& other) noexcept : m_ptr(other.m_ptr) {
        other.m_ptr = nullptr;
    }
    MatrixTransformOperationRef& operator=(MatrixTransformOperationRef&& other) noexcept {
        if (this != &other) {
            reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }
    ~MatrixTransformOperationRef() {
        reset();
    }

    T* get() const { return m_ptr; }
    T* operator->() const { return m_ptr; }
    T& operator*() const { return *m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }

    T* leakRef() noexcept {
        T* ptr = m_ptr;
        m_ptr = nullptr;
        return ptr;
    }

    void reset() {
        T* ptr = m_ptr;
        m_ptr = nullptr;
        if (!ptr)
            return;
        if (--ptr->m_refCount == 0) {
            ptr->m_refCount = 1;
            using DeletingDestructor = void (APS5_VABI*)(void*);
            const auto* vtable = static_cast<const DeletingDestructor*>(ptr->m_vptr);
            vtable[1](ptr);
        }
    }
};

static_assert(sizeof(MatrixTransformOperationRef<TransformOperation>) == sizeof(void*));
static_assert(alignof(MatrixTransformOperationRef<TransformOperation>) == alignof(void*));
static_assert(!std::is_trivially_destructible_v<MatrixTransformOperationRef<TransformOperation>>);
static_assert(!std::is_trivially_copyable_v<MatrixTransformOperationRef<TransformOperation>>);
static_assert(sizeof(MatrixTransformOperationRef<MatrixTransformOperation>) == sizeof(void*));
static_assert(!std::is_trivially_destructible_v<MatrixTransformOperationRef<MatrixTransformOperation>>);
static_assert(sizeof(MatrixTransformOperationRef<Matrix3DTransformOperation>) == sizeof(void*));
static_assert(!std::is_trivially_destructible_v<MatrixTransformOperationRef<Matrix3DTransformOperation>>);

}  // namespace WebCore

extern "C" {

WebCore::MatrixTransformOperationRef<WebCore::MatrixTransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation6createEdddddd(double a, double b, double c, double d, double e, double f);
WebCore::MatrixTransformOperationRef<WebCore::MatrixTransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE(const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1Edddddd(WebCore::MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2Edddddd(WebCore::MatrixTransformOperation* self, double a, double b, double c, double d, double e, double f);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC1ERKNS_20TransformationMatrixE(WebCore::MatrixTransformOperation* self, const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationC2ERKNS_20TransformationMatrixE(WebCore::MatrixTransformOperation* self, const WebCore::TransformationMatrix& t);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD0Ev(WebCore::MatrixTransformOperation* self);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD1Ev(WebCore::MatrixTransformOperation* self);
void APS5_VABI _ZN7WebCore24MatrixTransformOperationD2Ev(WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation10isIdentityEv(const WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation27isAffectedByTransformOriginEv(const WebCore::MatrixTransformOperation* self);
WebCore::MatrixTransformOperationRef<WebCore::TransformOperation> APS5_VABI _ZNK7WebCore24MatrixTransformOperation5cloneEv(const WebCore::MatrixTransformOperation* self);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperationeqERKNS_18TransformOperationE(const WebCore::MatrixTransformOperation* self, const WebCore::TransformOperation& other);
bool APS5_VABI _ZNK7WebCore24MatrixTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::MatrixTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::MatrixTransformOperationRef<WebCore::TransformOperation> APS5_VABI _ZN7WebCore24MatrixTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::MatrixTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore24MatrixTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::MatrixTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);

WebCore::MatrixTransformOperationRef<WebCore::Matrix3DTransformOperation> APS5_VABI _ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE(const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC1ERKNS_20TransformationMatrixE(WebCore::Matrix3DTransformOperation* self, const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationC2ERKNS_20TransformationMatrixE(WebCore::Matrix3DTransformOperation* self, const WebCore::TransformationMatrix& mat);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD0Ev(WebCore::Matrix3DTransformOperation* self);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD1Ev(WebCore::Matrix3DTransformOperation* self);
void APS5_VABI _ZN7WebCore26Matrix3DTransformOperationD2Ev(WebCore::Matrix3DTransformOperation* self);
WebCore::TransformationMatrix APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation6matrixEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation10isIdentityEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation19isRepresentableIn2DEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation27isAffectedByTransformOriginEv(const WebCore::Matrix3DTransformOperation* self);
WebCore::MatrixTransformOperationRef<WebCore::TransformOperation> APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5cloneEv(const WebCore::Matrix3DTransformOperation* self);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperationeqERKNS_18TransformOperationE(const WebCore::Matrix3DTransformOperation* self, const WebCore::TransformOperation& other);
bool APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation5applyERNS_20TransformationMatrixERKNS_9FloatSizeE(const WebCore::Matrix3DTransformOperation* self, WebCore::TransformationMatrix& transform, const WebCore::FloatSize& borderBoxSize);
WebCore::MatrixTransformOperationRef<WebCore::TransformOperation> APS5_VABI _ZN7WebCore26Matrix3DTransformOperation5blendEPKNS_18TransformOperationEdb(WebCore::Matrix3DTransformOperation* self, const WebCore::TransformOperation* from, double progress, bool blendToIdentity);
void APS5_VABI _ZNK7WebCore26Matrix3DTransformOperation4dumpERN3WTF10TextStreamE(const WebCore::Matrix3DTransformOperation* self, NKWebKit::WtfAbi::TextStream& stream);

}
