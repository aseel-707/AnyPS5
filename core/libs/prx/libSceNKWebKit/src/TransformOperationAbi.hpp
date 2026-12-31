#pragma once

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libSceNKWebKit/include/RegionExports.hpp"
#include "prx/libSceNKWebKit/include/WtfExports.hpp"
#include "prx/libSceNKWebKit/src/WtfTextAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace NKWebKit::TransformOpAbi {

using TextStream = NKWebKit::WtfAbi::TextStream;

inline constexpr unsigned NumberRespectingIntegers = 1u << 1;

template<typename T>
inline T ReadGuestValue(const T* pointer, const char* function) {
    T value{};
    if (!GuestCopyIn_nid_no_patch(&value, pointer, sizeof(T)))
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    return value;
}

inline void RequireWritableGuestBytes(void* pointer, std::size_t size, const char* function) {
    if (!size) return;
    bool ok = false;
    {
        const GuestArena::HostWrite guard(pointer, size);
        ok = guard.Open() && GuestWritable_nid_no_patch(pointer, size);
    }
    if (!ok) GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
}

template<typename T>
inline void RequireWritableGuestValue(T* pointer, const char* function) {
    RequireWritableGuestBytes(pointer, sizeof(T), function);
}

template<typename T>
inline bool TryPublishGuestValue(T* pointer, const T& value, const T& previous) {
    if (GuestCopyOut_nid_no_patch(pointer, &value, sizeof(T))) return true;
    static_cast<void>(GuestCopyOut_nid_no_patch(pointer, &previous, sizeof(T)));
    return false;
}

inline void IncrementGuestRefCount(WebCore::TransformOperation* self, const char* function) {
    auto* const refCountPtr = reinterpret_cast<std::uint32_t*>(
        reinterpret_cast<unsigned char*>(self) + offsetof(WebCore::TransformOperation, m_refCount));
    const std::uint32_t previous = ReadGuestValue(refCountPtr, function);
    RequireWritableGuestValue(refCountPtr, function);
    if (!TryPublishGuestValue(refCountPtr, previous + 1, previous))
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
}

struct FastMallocGuard {
    void* ptr = nullptr;

    ~FastMallocGuard() {
        if (ptr) {
            try {
                _ZN3WTF8fastFreeEPv(ptr);
            } catch (...) {
            }
        }
    }
};

template<typename T>
inline T** PublishGuestResultPtr(T** result, T* value, const char* function) {
    RequireWritableGuestValue(result, function);
    if (!GuestCopyOut_nid_no_patch(result, &value, sizeof(value)))
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    return result;
}

template<typename OutT, typename ObjT>
inline OutT** PublishOwnedGuestResult(OutT** result, ObjT* object, const char* function) {
    FastMallocGuard alloc{object};
    OutT* outPtr = object;
    PublishGuestResultPtr(result, outPtr, function);
    alloc.ptr = nullptr;
    return result;
}

inline std::optional<WebCore::TransformOperation::Type> SharedPrimitiveTypeOfTypes(
    WebCore::TransformOperation::Type type, WebCore::TransformOperation::Type other) {
    if (type == other) return type;
    static constexpr WebCore::TransformOperation::Type sharedPrimitives[3][2] = {
        {WebCore::TransformOperation::Type::Rotate, WebCore::TransformOperation::Type::Rotate3D},
        {WebCore::TransformOperation::Type::Scale, WebCore::TransformOperation::Type::Scale3D},
        {WebCore::TransformOperation::Type::Translate, WebCore::TransformOperation::Type::Translate3D},
    };
    for (const auto& pair : sharedPrimitives) {
        if ((type == pair[0] || type == pair[1]) && (other == pair[0] || other == pair[1])) return pair[1];
    }
    return std::nullopt;
}

inline double BlendDouble(double from, double to, double progress) {
    return from + (to - from) * progress;
}

inline TextStream& Text(TextStream& stream, const char* text) {
    return _ZN3WTF10TextStreamlsEPKc(&stream, text);
}

inline TextStream& RespectingIntegers(TextStream& stream, double value, const char* function) {
    auto* const flagsPtr = reinterpret_cast<unsigned*>(
        reinterpret_cast<unsigned char*>(&stream) + offsetof(TextStream, formattingFlags));
    const unsigned previousFlags = ReadGuestValue(flagsPtr, function);
    RequireWritableGuestValue(flagsPtr, function);
    const unsigned updatedFlags = previousFlags | NumberRespectingIntegers;
    if (!TryPublishGuestValue(flagsPtr, updatedFlags, previousFlags))
        GuestFaultAt_nid_no_patch(function, __FILE__, __LINE__);
    struct Restore {
        unsigned* target;
        unsigned flags;
        ~Restore() {
            try {
                static_cast<void>(GuestCopyOut_nid_no_patch(target, &flags, sizeof(flags)));
            } catch (...) {
            }
        }
    } restore{flagsPtr, previousFlags};
    return _ZN3WTF10TextStreamlsEd(&stream, value);
}

inline void DumpType(TextStream& stream, WebCore::TransformOperation::Type type) {
    const char* name = nullptr;
    switch (type) {
    case WebCore::TransformOperation::Type::ScaleX: name = "scaleX"; break;
    case WebCore::TransformOperation::Type::ScaleY: name = "scaleY"; break;
    case WebCore::TransformOperation::Type::Scale: name = "scale"; break;
    case WebCore::TransformOperation::Type::TranslateX: name = "translateX"; break;
    case WebCore::TransformOperation::Type::TranslateY: name = "translateY"; break;
    case WebCore::TransformOperation::Type::Translate: name = "translate"; break;
    case WebCore::TransformOperation::Type::Rotate: name = "rotate"; break;
    case WebCore::TransformOperation::Type::SkewX: name = "skewX"; break;
    case WebCore::TransformOperation::Type::SkewY: name = "skewY"; break;
    case WebCore::TransformOperation::Type::Skew: name = "skew"; break;
    case WebCore::TransformOperation::Type::Matrix: name = "matrix"; break;
    case WebCore::TransformOperation::Type::ScaleZ: name = "scaleZ"; break;
    case WebCore::TransformOperation::Type::Scale3D: name = "scale3d"; break;
    case WebCore::TransformOperation::Type::TranslateZ: name = "translateZ"; break;
    case WebCore::TransformOperation::Type::Translate3D: name = "translate3d"; break;
    case WebCore::TransformOperation::Type::RotateX: name = "rotateX"; break;
    case WebCore::TransformOperation::Type::RotateY: name = "rotateY"; break;
    case WebCore::TransformOperation::Type::RotateZ: name = "rotateZ"; break;
    case WebCore::TransformOperation::Type::Rotate3D: name = "rotate3d"; break;
    case WebCore::TransformOperation::Type::Matrix3D: name = "matrix3d"; break;
    case WebCore::TransformOperation::Type::Perspective: name = "perspective"; break;
    case WebCore::TransformOperation::Type::Identity: name = "identity"; break;
    case WebCore::TransformOperation::Type::None: name = "none"; break;
    }
    if (!name) throw std::invalid_argument("WebCore::TransformOperation: invalid operation type");
    Text(stream, name);
}

}  // namespace NKWebKit::TransformOpAbi

#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/include/RegionExports.hpp"
#include "prx/libSceNKWebKit/src/GuestValue.hpp"
#include "prx/libSceNKWebKit/src/LengthValue.hpp"
#include "prx/libSceNKWebKit/src/TransformationMatrixBlend.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace NKWebKit::Transforms {

using Lengths::FastAllocated;
using WtfAbi::TextStream;

enum class OperationType : std::uint32_t {
    ScaleX,
    ScaleY,
    Scale,
    TranslateX,
    TranslateY,
    Translate,
    Rotate,
    SkewX,
    SkewY,
    Skew,
    Matrix,
    ScaleZ,
    Scale3D,
    TranslateZ,
    Translate3D,
    RotateX,
    RotateY,
    Rotate3D,
    Matrix3D,
    Perspective,
    Identity,
    None
};

OperationType TypeFromProgram(std::uint32_t number);
std::uint32_t TypeForProgram(OperationType type);
const char* TypeName(OperationType type);

struct ProgramOperationType {
    std::uint32_t number;

    ProgramOperationType(OperationType type) : number(TypeForProgram(type)) {}
    explicit ProgramOperationType(std::uint32_t number) : number(number) {}
};

struct BlendingContext616 {
    double progress{0};
    bool isDiscrete{false};
    CompositeOperation compositeOperation{CompositeOperation::Replace};
    CompositeOperation iterationCompositeOperation{CompositeOperation::Replace};
    double currentIteration{0};

    BlendingContext RequireReplace(const char* function) const {
        const bool isReplace = compositeOperation == CompositeOperation::Replace && iterationCompositeOperation == CompositeOperation::Replace;
        if (!isReplace) NotImplemented_nid_no_patch(function);
        return {progress, isDiscrete};
    }
};

static_assert(sizeof(BlendingContext616) == 24);
static_assert(offsetof(BlendingContext616, iterationCompositeOperation) == 10);
static_assert(offsetof(BlendingContext616, currentIteration) == 16);

template<typename... TSlots>
std::array<const void*, 2 + sizeof...(TSlots)> MakeOperationTable(TSlots*... slots) {
    return {nullptr, nullptr, reinterpret_cast<const void*>(slots)...};
}

template<std::size_t Size>
const void* FirstSlot(const std::array<const void*, Size>& table) {
    return table.data() + 2;
}

class Operation;

class OperationRef {
public:
    explicit OperationRef(Operation* adopted) : m_operation(adopted) {}
    OperationRef(OperationRef&& other) : m_operation(std::exchange(other.m_operation, nullptr)) {}
    ~OperationRef() noexcept(false);

    Operation* Get() const { return m_operation; }
    Operation* Leak() { return std::exchange(m_operation, nullptr); }

private:
    Operation* m_operation;
};

class Operation : public FastAllocated {
public:
    Operation(const void* slots, ProgramOperationType type) : m_slots(slots), m_type(type.number) {}

    ProgramOperationType ProgramType() const { return ProgramOperationType(m_type); }
    OperationType Type() const { return TypeFromProgram(m_type); }
    bool IsSameType(const Operation& other) const { return static_cast<std::uint8_t>(m_type) == static_cast<std::uint8_t>(other.m_type); }

    OperationRef Self() {
        ++m_refCount;
        return OperationRef(this);
    }
    void Deref() {
        using DeletingDestructor = void APS5_VABI(Operation*);
        if (!--m_refCount) reinterpret_cast<DeletingDestructor*>(static_cast<void* const*>(m_slots)[1])(this);
    }

private:
    const void* m_slots;
    std::uint32_t m_refCount{1};
    std::uint32_t m_type;
};

static_assert(sizeof(Operation) == sizeof(WebCore::TransformOperation));

inline OperationRef::~OperationRef() noexcept(false) {
    if (m_operation) m_operation->Deref();
}

template<typename TObject>
TObject** Return(TObject** result, OperationRef operation, const char* function) {
    StoreGuest(result, reinterpret_cast<TObject*>(operation.Get()), function);
    operation.Leak();
    return result;
}

}  // namespace NKWebKit::Transforms
