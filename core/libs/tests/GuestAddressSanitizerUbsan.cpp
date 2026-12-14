#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/General.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <typeinfo>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

struct TestSourceLocation {
    const char* filename;
    std::uint32_t line;
    std::uint32_t column;
};

template<std::size_t TNameLen>
struct TestTypeDescriptor {
    std::uint16_t typeKind;
    std::uint16_t typeInfo;
    char typeName[TNameLen];
};

struct TestOverflowData {
    TestSourceLocation loc;
    const void* type;
};

struct TestShiftOutOfBoundsData {
    TestSourceLocation loc;
    const void* lhsType;
    const void* rhsType;
};

struct TestOutOfBoundsData {
    TestSourceLocation loc;
    const void* arrayType;
    const void* indexType;
};

struct TestPointerOverflowData {
    TestSourceLocation loc;
};

struct TestFloatCastOverflowData {
    TestSourceLocation loc;
    const void* fromType;
    const void* toType;
};

struct TestImplicitConversionData {
    TestSourceLocation loc;
    const void* fromType;
    const void* toType;
    std::uint8_t kind;
};

struct TestInvalidValueData {
    TestSourceLocation loc;
    const void* type;
};

struct TestInvalidBuiltinData {
    TestSourceLocation loc;
    std::uint8_t kind;
};

struct TestUnreachableData {
    TestSourceLocation loc;
};

struct TestVlaBoundData {
    TestSourceLocation loc;
    const void* type;
};

struct TestTypeMismatchData {
    TestSourceLocation loc;
    const void* type;
    std::uintptr_t alignment;
    std::uint8_t typeCheckKind;
};

struct TestTypeMismatchDataV1 {
    TestSourceLocation loc;
    const void* type;
    std::uint8_t logAlignment;
    std::uint8_t typeCheckKind;
};

struct TestAlignmentAssumptionData {
    TestSourceLocation loc;
    TestSourceLocation assumptionLoc;
    const void* type;
};

struct TestNonNullArgData {
    TestSourceLocation loc;
    TestSourceLocation attrLoc;
    std::int32_t argIndex;
};

struct TestNonNullReturnData {
    TestSourceLocation loc;
    TestSourceLocation attrLoc;
};

struct TestNonNullReturnDataV1 {
    TestSourceLocation attrLoc;
};

struct TestFunctionTypeMismatchData {
    TestSourceLocation loc;
    const void* type;
};

struct TestDynamicTypeCacheMissData {
    TestSourceLocation loc;
    const void* type;
    const void* typeInfo;
    std::uint8_t typeCheckKind;
};

struct TestItaniumTypeInfo {
    std::uintptr_t vptr;
    const char* name;
};

struct TestSiClassTypeInfo {
    std::uintptr_t vptr;
    const char* name;
    std::uintptr_t baseType;
};

struct TestBaseClassTypeInfo {
    std::uintptr_t baseType;
    std::intptr_t offsetFlags;
};

struct TestVmiClassTypeInfo1 {
    std::uintptr_t vptr;
    const char* name;
    std::uint32_t flags;
    std::uint32_t baseCount;
    TestBaseClassTypeInfo bases[1];
};

struct TestVmiClassTypeInfo2 {
    std::uintptr_t vptr;
    const char* name;
    std::uint32_t flags;
    std::uint32_t baseCount;
    TestBaseClassTypeInfo bases[2];
};

struct TestItaniumVtable {
    std::ptrdiff_t offsetToTop;
    std::uintptr_t typeInfo;
    std::uintptr_t firstMethod;
};

struct TestVbaseItaniumVtable {
    std::ptrdiff_t vbaseOffset;
    std::ptrdiff_t offsetToTop;
    std::uintptr_t typeInfo;
    std::uintptr_t firstMethod;
};

struct TestPolymorphicObject {
    std::uintptr_t vptr;
};

struct TestMultiPolymorphicObject {
    std::uintptr_t primaryVptr;
    std::uintptr_t secondaryVptr;
};

#if !defined(_WIN32)
struct RealBase {
    virtual ~RealBase() = default;
    virtual int Value() const { return 1; }
    int baseField = 1;
};

struct RealSecondBase {
    virtual ~RealSecondBase() = default;
    virtual int SecondValue() const { return 10; }
    int secondField = 2;
};

struct RealDerived : RealBase {
    int Value() const override { return 2; }
};

struct RealMultiDerived : RealBase, RealSecondBase {
    int Value() const override { return 3; }
    int SecondValue() const override { return 30; }
};

struct RealVirtDerived : virtual RealBase {
    int Value() const override { return 4; }
    int virtField = 4;
};

struct RealUnrelated {
    virtual ~RealUnrelated() = default;
};

struct RealSharedVirtBase {
    virtual ~RealSharedVirtBase() = default;
    virtual int SharedValue() const { return 42; }
};

struct RealVirtFirst : virtual RealSharedVirtBase {
    int first = 1;
};

struct RealVirtSecond : virtual RealSharedVirtBase {
    RealVirtSecond(const void* baseTypeDesc, bool& sawPositiveOffset);
    int second = 2;
};

struct RealVirtDiamond : RealVirtFirst, RealVirtSecond {
    RealVirtDiamond(const void* baseTypeDesc, bool& sawPositiveOffset)
        : RealVirtSecond(baseTypeDesc, sawPositiveOffset) {}
};
#endif

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "UBSan test failure: %s\n", message);
    std::abort();
}

template<typename TCall>
void RequireGuestFaultKeepingErrno(TCall call, const char* message) {
    errno = 73;
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    bool faulted = false;
    try {
        call();
    } catch (const std::runtime_error& error) {
        faulted = std::strstr(error.what(), " called with an input the console module faults on") != nullptr;
    }
    Require(faulted && errno == 73 && NotImplementedCalls_nid_no_patch() == beforeNotImpl, message);
}

#if !defined(_WIN32)
RealVirtSecond::RealVirtSecond(const void* baseTypeDesc, bool& sawPositiveOffset) {
    auto* vbase = static_cast<RealSharedVirtBase*>(this);
    const auto vbaseAddr = reinterpret_cast<std::uintptr_t>(vbase);
    std::uintptr_t vptr = 0;
    std::memcpy(&vptr, vbase, sizeof(vptr));
    std::ptrdiff_t offsetToTop = 0;
    std::memcpy(&offsetToTop, reinterpret_cast<const char*>(vptr) - 2 * sizeof(std::uintptr_t), sizeof(offsetToTop));
    sawPositiveOffset = (offsetToTop > 0);
    Require(vbase->SharedValue() == 42, "virtual base call during RealVirtSecond construction returns 42");
    TestDynamicTypeCacheMissData expectVBase{{"vptr_real_ctor.cpp", 170, 1}, baseTypeDesc, &typeid(RealSharedVirtBase), 4};
    __ubsan_handle_dynamic_type_cache_miss(&expectVBase, vbaseAddr, 0x8001u);
    __ubsan_handle_dynamic_type_cache_miss_abort(&expectVBase, vbaseAddr, 0x8002u);
    TestDynamicTypeCacheMissData expectSecond{{"vptr_real_ctor.cpp", 171, 1}, baseTypeDesc, &typeid(RealVirtSecond), 4};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_dynamic_type_cache_miss_abort(&expectSecond, vbaseAddr, 0x8003u);
    }, "real C++ construction vtable rejects expecting derived type at virtual base address");
}
#endif

template<typename TCall>
void RequireNotImplemented(TCall call, const char* message) {
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    bool threwNotImpl = false;
    try {
        call();
    } catch (const std::runtime_error& error) {
        threwNotImpl = std::strstr(error.what(), " not implemented") != nullptr;
    }
    Require(threwNotImpl && NotImplementedCalls_nid_no_patch() == beforeNotImpl + 1, message);
}

void VerifyCurrentReport(const char* expectedKind,
                         const char* expectedSubstring,
                         const char* expectedFile,
                         unsigned expectedLine,
                         unsigned expectedCol,
                         std::uintptr_t expectedAddr,
                         const char* context) {
    const int callerErrno = errno;
    errno = 41;
    const char* report = __ubsan_current_error_report();
    Require(errno == 41, context);
    const std::size_t size = __ubsan_current_error_report_size();
    Require(errno == 41, context);
    Require(report != nullptr && size > 0 && std::strlen(report) == size, context);
    Require(std::strstr(report, expectedFile) != nullptr, context);
    Require(std::strstr(report, expectedSubstring) != nullptr, context);

    const char* kind = nullptr;
    const char* message = nullptr;
    const char* filename = nullptr;
    unsigned line = 9999;
    unsigned col = 9999;
    char* memAddr = reinterpret_cast<char*>(0xdeadbeef);
    __ubsan_get_current_report_data(&kind, &message, &filename, &line, &col, &memAddr);
    Require(errno == 41, context);
    Require(kind != nullptr && std::strcmp(kind, expectedKind) == 0, context);
    Require(message != nullptr && std::strstr(message, expectedSubstring) != nullptr, context);
    Require(filename != nullptr && std::strcmp(filename, expectedFile) == 0, context);
    Require(line == expectedLine && col == expectedCol, context);
    Require(reinterpret_cast<std::uintptr_t>(memAddr) == expectedAddr, context);
    errno = callerErrno;
}

void TestInitialState() {
    errno = 55;
    const char* opts = __ubsan_default_options();
    Require(opts != nullptr && opts[0] == '\0' && errno == 55, "default options returns empty string and keeps errno");
    const char* report = __ubsan_current_error_report();
    const std::size_t size = __ubsan_current_error_report_size();
    Require(report != nullptr && report[0] == '\0' && size == 0 && errno == 55, "initial report is empty");

    const char* kind = "stale";
    unsigned line = 123;
    __ubsan_get_current_report_data(&kind, nullptr, nullptr, &line, nullptr, nullptr);
    Require(kind != nullptr && kind[0] == '\0' && line == 0 && errno == 55, "initial report data query works with partial null outputs");
}

void TestRecoverableHandlers() {
    const TestTypeDescriptor<4> intType{0, (5u << 1u) | 1u, "int"};
    const TestTypeDescriptor<13> uintType{0, (5u << 1u) | 0u, "unsigned int"};
    const TestTypeDescriptor<9> int128Type{0, (7u << 1u) | 1u, "__int128"};
    const TestTypeDescriptor<9> halfType{1, 16u, "_Float16"};
    const TestTypeDescriptor<6> floatType{1, 32u, "float"};
    const TestTypeDescriptor<7> doubleType{1, 64u, "double"};
    const TestTypeDescriptor<5> boolType{0, (3u << 1u) | 0u, "bool"};
    const TestTypeDescriptor<7> quotedBoolType{0, (3u << 1u) | 0u, "'bool'"};
    const TestTypeDescriptor<8> quotedCBoolType{0, (3u << 1u) | 0u, "'_Bool'"};
    const TestTypeDescriptor<9> enumType{0, (5u << 1u) | 1u, "'MyEnum'"};
    const TestTypeDescriptor<8> arrType{0xffff, 0, "int [4]"};
    const TestTypeDescriptor<11> fnType{0xffff, 0, "void (int)"};
    const TestTypeDescriptor<5> baseType{0xffff, 0, "Base"};

    {
        TestOverflowData data{{"math.cpp", 10, 5}, &intType};
        errno = 22;
        __ubsan_handle_add_overflow(&data, 2147483647u, 1u);
        Require(errno == 22, "add_overflow keeps errno");
        VerifyCurrentReport("signed-integer-overflow", "2147483647 + 1", "math.cpp", 10, 5, 0, "add_overflow report");

        __ubsan_handle_sub_overflow(&data, static_cast<std::uintptr_t>(-2147483648LL), 1u);
        Require(errno == 22, "sub_overflow keeps errno");
        VerifyCurrentReport("signed-integer-overflow", "-2147483648 - 1", "math.cpp", 10, 5, 0, "sub_overflow report");

        __ubsan_handle_mul_overflow(&data, 100000u, 100000u);
        Require(errno == 22, "mul_overflow keeps errno");
        VerifyCurrentReport("signed-integer-overflow", "100000 * 100000", "math.cpp", 10, 5, 0, "mul_overflow report");

        __ubsan_handle_negate_overflow(&data, static_cast<std::uintptr_t>(-2147483648LL));
        Require(errno == 22, "negate_overflow keeps errno");
        VerifyCurrentReport("signed-integer-overflow", "negation of -2147483648", "math.cpp", 10, 5, 0, "negate_overflow report");

        __ubsan_handle_divrem_overflow(&data, 42u, 0u);
        Require(errno == 22, "divrem_overflow zero keeps errno");
        VerifyCurrentReport("integer-divide-by-zero", "division by zero", "math.cpp", 10, 5, 0, "divrem_overflow zero report");

        __ubsan_handle_divrem_overflow(&data, static_cast<std::uintptr_t>(-2147483648LL), static_cast<std::uintptr_t>(-1LL));
        Require(errno == 22, "divrem_overflow min/-1 keeps errno");
        VerifyCurrentReport("signed-integer-overflow", "division of -2147483648 by -1", "math.cpp", 10, 5, 0, "divrem_overflow min/-1 report");

        TestOverflowData floatDivData{{"math.cpp", 11, 5}, &floatType};
        TestOverflowData floatNegZeroDivData{{"math.cpp", 13, 5}, &floatType};
        const float fOne = 1.0f;
        const float fPosZero = 0.0f;
        const float fNegZero = -0.0f;
        std::uint32_t fOneBits = 0;
        std::uint32_t fPosZeroBits = 0;
        std::uint32_t fNegZeroBits = 0;
        std::memcpy(&fOneBits, &fOne, sizeof(fOneBits));
        std::memcpy(&fPosZeroBits, &fPosZero, sizeof(fPosZeroBits));
        std::memcpy(&fNegZeroBits, &fNegZero, sizeof(fNegZeroBits));
        __ubsan_handle_divrem_overflow(&floatDivData, fOneBits, fPosZeroBits);
        Require(errno == 22, "divrem_overflow float +0.0 keeps errno");
        VerifyCurrentReport("float-divide-by-zero", "division by zero", "math.cpp", 11, 5, 0, "divrem_overflow float +0.0 report");
        __ubsan_handle_divrem_overflow(&floatNegZeroDivData, fOneBits, fNegZeroBits);
        Require(errno == 22, "divrem_overflow float -0.0 keeps errno");
        VerifyCurrentReport("float-divide-by-zero", "division by zero", "math.cpp", 13, 5, 0, "divrem_overflow float -0.0 report");

        TestOverflowData doubleDivData{{"math.cpp", 12, 5}, &doubleType};
        TestOverflowData doubleNegZeroDivData{{"math.cpp", 14, 5}, &doubleType};
        const double dOne = 1.0;
        const double dPosZero = 0.0;
        const double dNegZero = -0.0;
        std::uintptr_t dOneBits = 0;
        std::uintptr_t dPosZeroBits = 0;
        std::uintptr_t dNegZeroBits = 0;
        std::memcpy(&dOneBits, &dOne, sizeof(dOneBits));
        std::memcpy(&dPosZeroBits, &dPosZero, sizeof(dPosZeroBits));
        std::memcpy(&dNegZeroBits, &dNegZero, sizeof(dNegZeroBits));
        __ubsan_handle_divrem_overflow(&doubleDivData, dOneBits, dPosZeroBits);
        Require(errno == 22, "divrem_overflow double +0.0 keeps errno");
        VerifyCurrentReport("float-divide-by-zero", "division by zero", "math.cpp", 12, 5, 0, "divrem_overflow double +0.0 report");
        __ubsan_handle_divrem_overflow(&doubleNegZeroDivData, dOneBits, dNegZeroBits);
        Require(errno == 22, "divrem_overflow double -0.0 keeps errno");
        VerifyCurrentReport("float-divide-by-zero", "division by zero", "math.cpp", 14, 5, 0, "divrem_overflow double -0.0 report");

        TestOverflowData int128DivData{{"math.cpp", 15, 5}, &int128Type};
        const std::uint64_t lhs128[2]{42u, 0u};
        const std::uint64_t zero128[2]{0u, 0u};
        __ubsan_handle_divrem_overflow(&int128DivData,
                                       reinterpret_cast<std::uintptr_t>(lhs128),
                                       reinterpret_cast<std::uintptr_t>(zero128));
        Require(errno == 22, "divrem_overflow int128 zero keeps errno");
        VerifyCurrentReport("integer-divide-by-zero", "division by zero", "math.cpp", 15, 5, 0, "divrem_overflow int128 zero report");
    }

    {
        TestShiftOutOfBoundsData data{{"shift.cpp", 20, 3}, &intType, &intType};
        errno = 23;
        __ubsan_handle_shift_out_of_bounds(&data, 1u, 33u);
        Require(errno == 23, "shift_out_of_bounds keeps errno");
        VerifyCurrentReport("shift-out-of-bounds", "shift exponent 33 is too large for 32-bit type 'int'", "shift.cpp", 20, 3, 0, "shift_out_of_bounds oversized report");

        __ubsan_handle_shift_out_of_bounds(&data, 1u, static_cast<std::uintptr_t>(-2LL));
        Require(errno == 23, "shift_out_of_bounds negative exponent keeps errno");
        VerifyCurrentReport("shift-out-of-bounds", "shift exponent -2 is negative", "shift.cpp", 20, 3, 0, "shift_out_of_bounds negative exponent report");

        __ubsan_handle_shift_out_of_bounds(&data, static_cast<std::uintptr_t>(-1LL), 1u);
        Require(errno == 23, "shift_out_of_bounds negative lhs keeps errno");
        VerifyCurrentReport("shift-out-of-bounds", "left shift of negative value -1", "shift.cpp", 20, 3, 0, "shift_out_of_bounds negative lhs report");

        __ubsan_handle_shift_out_of_bounds(&data, 1u, 31u);
        Require(errno == 23, "shift_out_of_bounds unrepresentable keeps errno");
        VerifyCurrentReport("shift-out-of-bounds", "left shift of 1 by 31 places cannot be represented in type 'int'", "shift.cpp", 20, 3, 0, "shift_out_of_bounds unrepresentable report");

        TestShiftOutOfBoundsData wideExpData{{"shift.cpp", 21, 3}, &intType, &int128Type};
        const std::uint64_t one128[2]{1u, 0u};
        const std::uint64_t negOne128[2]{~std::uint64_t{0}, ~std::uint64_t{0}};
        const std::uint64_t thirtyTwo128[2]{32u, 0u};
        __ubsan_handle_shift_out_of_bounds(&wideExpData, static_cast<std::uintptr_t>(-1LL), reinterpret_cast<std::uintptr_t>(one128));
        VerifyCurrentReport("shift-out-of-bounds", "left shift of negative value -1", "shift.cpp", 21, 3, 0, "shift_out_of_bounds wide valid exponent negative lhs");

        __ubsan_handle_shift_out_of_bounds(&wideExpData, 1u, reinterpret_cast<std::uintptr_t>(negOne128));
        VerifyCurrentReport("shift-out-of-bounds", "is negative", "shift.cpp", 21, 3, 0, "shift_out_of_bounds wide negative exponent");

        __ubsan_handle_shift_out_of_bounds(&wideExpData, 1u, reinterpret_cast<std::uintptr_t>(thirtyTwo128));
        VerifyCurrentReport("shift-out-of-bounds", "is too large for 32-bit type 'int'", "shift.cpp", 21, 3, 0, "shift_out_of_bounds wide oversized exponent");

        TestShiftOutOfBoundsData wideLhsData{{"shift.cpp", 22, 3}, &int128Type, &intType};
        __ubsan_handle_shift_out_of_bounds(&wideLhsData, reinterpret_cast<std::uintptr_t>(negOne128), 1u);
        VerifyCurrentReport("shift-out-of-bounds", "left shift of negative value 0xffffffffffffffffffffffffffffffff", "shift.cpp", 22, 3, 0, "shift_out_of_bounds wide negative lhs");
    }

    {
        TestOutOfBoundsData data{{"arr.cpp", 30, 8}, &arrType, &intType};
        errno = 24;
        __ubsan_handle_out_of_bounds(&data, 5u);
        Require(errno == 24, "out_of_bounds keeps errno");
        VerifyCurrentReport("array-bounds", "index 5 out of bounds for type 'int [4]'", "arr.cpp", 30, 8, 0, "out_of_bounds report");
    }

    {
        TestPointerOverflowData data{{"ptr.cpp", 40, 2}};
        errno = 25;
        __ubsan_handle_pointer_overflow(&data, 0x1000u, 0x20u);
        Require(errno == 25, "pointer_overflow keeps errno");
        VerifyCurrentReport("pointer-overflow", "overflowed", "ptr.cpp", 40, 2, 0x1000u, "pointer_overflow report");
    }

    {
        TestFloatCastOverflowData data{{"cast.cpp", 50, 9}, &doubleType, &intType};
        const double huge = 1e20;
        std::uintptr_t bits = 0;
        std::memcpy(&bits, &huge, sizeof(huge));
        errno = 26;
        __ubsan_handle_float_cast_overflow(&data, bits);
        Require(errno == 26, "float_cast_overflow keeps errno");
        VerifyCurrentReport("float-cast-overflow", "outside the range of representable values of type 'int'", "cast.cpp", 50, 9, 0, "float_cast_overflow report");

        TestFloatCastOverflowData halfData{{"cast.cpp", 51, 9}, &halfType, &intType};
        __ubsan_handle_float_cast_overflow(&halfData, 0x78e2u);
        Require(errno == 26, "float_cast_overflow _Float16 keeps errno");
        VerifyCurrentReport("float-cast-overflow", "40000 is outside the range of representable values of type 'int'", "cast.cpp", 51, 9, 0, "float_cast_overflow _Float16 report");
    }

    {
        TestImplicitConversionData data{{"conv.cpp", 60, 4}, &intType, &uintType, 3};
        errno = 27;
        __ubsan_handle_implicit_conversion(&data, static_cast<std::uintptr_t>(-1LL), 4294967295u);
        Require(errno == 27, "implicit_conversion keeps errno");
        VerifyCurrentReport("implicit-integer-sign-change", "changed the value to 4294967295", "conv.cpp", 60, 4, 0, "implicit_conversion report");
    }

    {
        TestInvalidValueData data{{"bool.cpp", 70, 1}, &quotedBoolType};
        errno = 28;
        __ubsan_handle_load_invalid_value(&data, 42u);
        Require(errno == 28, "load_invalid_value quoted bool keeps errno");
        VerifyCurrentReport("invalid-bool-load", "load of value 42", "bool.cpp", 70, 1, 0, "load_invalid_value quoted bool report");

        TestInvalidValueData cBoolData{{"bool.cpp", 71, 1}, &quotedCBoolType};
        __ubsan_handle_load_invalid_value(&cBoolData, 7u);
        Require(errno == 28, "load_invalid_value quoted _Bool keeps errno");
        VerifyCurrentReport("invalid-bool-load", "load of value 7", "bool.cpp", 71, 1, 0, "load_invalid_value quoted _Bool report");

        TestInvalidValueData plainBoolData{{"bool.cpp", 72, 1}, &boolType};
        __ubsan_handle_load_invalid_value(&plainBoolData, 3u);
        Require(errno == 28, "load_invalid_value plain bool keeps errno");
        VerifyCurrentReport("invalid-bool-load", "load of value 3", "bool.cpp", 72, 1, 0, "load_invalid_value plain bool report");

        TestInvalidValueData enumData{{"enum.cpp", 73, 1}, &enumType};
        __ubsan_handle_load_invalid_value(&enumData, 99u);
        Require(errno == 28, "load_invalid_value enum keeps errno");
        VerifyCurrentReport("invalid-enum-load", "load of value 99", "enum.cpp", 73, 1, 0, "load_invalid_value enum report");
    }

    {
        TestInvalidBuiltinData data{{"builtin.cpp", 80, 6}, 1};
        errno = 29;
        __ubsan_handle_invalid_builtin(&data);
        Require(errno == 29, "invalid_builtin keeps errno");
        VerifyCurrentReport("invalid-builtin-use", "passing zero to clz()", "builtin.cpp", 80, 6, 0, "invalid_builtin report");
    }

    {
        TestVlaBoundData data{{"vla.cpp", 90, 7}, &intType};
        errno = 30;
        __ubsan_handle_vla_bound_not_positive(&data, static_cast<std::uintptr_t>(-3LL));
        Require(errno == 30, "vla_bound_not_positive keeps errno");
        VerifyCurrentReport("non-positive-vla-bound-value", "non-positive value -3", "vla.cpp", 90, 7, 0, "vla_bound_not_positive report");
    }

    {
        TestTypeMismatchData data{{"tm0.cpp", 100, 11}, &intType, 4u, 0};
        errno = 31;
        __ubsan_handle_type_mismatch(&data, 0u);
        Require(errno == 31, "type_mismatch keeps errno");
        VerifyCurrentReport("null-pointer-dereference", "load of null pointer of type 'int'", "tm0.cpp", 100, 11, 0, "type_mismatch null report");
    }

    {
        TestTypeMismatchDataV1 data{{"tm1.cpp", 101, 12}, &intType, 2, 1};
        errno = 32;
        __ubsan_handle_type_mismatch_v1(&data, 0x1002u);
        Require(errno == 32, "type_mismatch_v1 keeps errno");
        VerifyCurrentReport("misaligned-pointer-use", "store to misaligned address 0x1002", "tm1.cpp", 101, 12, 0x1002u, "type_mismatch_v1 misaligned report");
    }

    {
        TestAlignmentAssumptionData data{{"align.cpp", 110, 5}, {"align.cpp", 108, 1}, &intType};
        errno = 33;
        __ubsan_handle_alignment_assumption(&data, 0x2004u, 16u, 0u);
        Require(errno == 33, "alignment_assumption keeps errno");
        VerifyCurrentReport("alignment-assumption", "assumption of 16 byte alignment", "align.cpp", 110, 5, 0x2004u, "alignment_assumption report");
    }

    {
        TestNonNullArgData data{{"nnarg.cpp", 120, 9}, {"nnarg.cpp", 1, 1}, 2};
        TestNonNullArgData nullabilityData{{"nnarg.cpp", 121, 9}, {"nnarg.cpp", 1, 1}, 2};
        errno = 34;
        __ubsan_handle_nonnull_arg(&data);
        Require(errno == 34, "nonnull_arg keeps errno");
        VerifyCurrentReport("invalid-null-argument", "argument 2", "nnarg.cpp", 120, 9, 0, "nonnull_arg report");

        __ubsan_handle_nullability_arg(&nullabilityData);
        Require(errno == 34, "nullability_arg keeps errno");
        VerifyCurrentReport("invalid-null-argument", "argument 2", "nnarg.cpp", 121, 9, 0, "nullability_arg report");
    }

    {
        TestNonNullReturnData data{{"nnret.cpp", 130, 4}, {"nnret.cpp", 125, 1}};
        errno = 35;
        __ubsan_handle_nonnull_return(&data);
        Require(errno == 35, "nonnull_return keeps errno");
        VerifyCurrentReport("invalid-null-return-value", "null pointer returned", "nnret.cpp", 130, 4, 0, "nonnull_return report");
    }

    {
        TestNonNullReturnDataV1 data{{"nnret1.cpp", 131, 1}};
        TestSourceLocation retLoc{"nnret1.cpp", 135, 10};
        TestSourceLocation nullabilityRetLoc{"nnret1.cpp", 136, 10};
        errno = 36;
        __ubsan_handle_nonnull_return_v1(&data, &retLoc);
        Require(errno == 36, "nonnull_return_v1 keeps errno");
        VerifyCurrentReport("invalid-null-return-value", "null pointer returned", "nnret1.cpp", 135, 10, 0, "nonnull_return_v1 report");

        __ubsan_handle_nullability_return_v1(&data, &nullabilityRetLoc);
        Require(errno == 36, "nullability_return_v1 keeps errno");
        VerifyCurrentReport("invalid-null-return-value", "null pointer returned", "nnret1.cpp", 136, 10, 0, "nullability_return_v1 report");
    }

    {
        TestFunctionTypeMismatchData data{{"fn.cpp", 140, 3}, &fnType};
        errno = 37;
        __ubsan_handle_function_type_mismatch(&data, 0x401000u);
        Require(errno == 37, "function_type_mismatch keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x401000", "fn.cpp", 140, 3, 0x401000u, "function_type_mismatch report");

        const TestItaniumTypeInfo calleeRttiA{0, "FviE"};
        const TestItaniumTypeInfo fnRttiSameName{0, "FviE"};
        const TestItaniumTypeInfo fnRttiDifferentName{0, "FvdE"};
        const TestItaniumTypeInfo internalRttiA{0, "*FviE"};
        const TestItaniumTypeInfo internalRttiB{0, "*FviE"};

        TestFunctionTypeMismatchData shouldNotReport{{"fn_match.cpp", 141, 1}, &fnType};
        __ubsan_handle_function_type_mismatch_v1(&shouldNotReport, 0x401500u,
                                                 reinterpret_cast<std::uintptr_t>(&calleeRttiA),
                                                 reinterpret_cast<std::uintptr_t>(&fnRttiSameName));
        Require(errno == 37, "function_type_mismatch_v1 matching RTTI names keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x401000", "fn.cpp", 140, 3, 0x401000u, "function_type_mismatch_v1 matching RTTI names produces no report");

        __ubsan_handle_function_type_mismatch_v1_abort(&shouldNotReport, 0x401600u,
                                                       reinterpret_cast<std::uintptr_t>(&calleeRttiA),
                                                       reinterpret_cast<std::uintptr_t>(&fnRttiSameName));
        Require(errno == 37, "function_type_mismatch_v1_abort matching RTTI names does not abort and keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x401000", "fn.cpp", 140, 3, 0x401000u, "function_type_mismatch_v1_abort matching RTTI names produces no report");

        __ubsan_handle_function_type_mismatch_v1(&shouldNotReport, 0x401700u,
                                                 reinterpret_cast<std::uintptr_t>(&internalRttiA),
                                                 reinterpret_cast<std::uintptr_t>(&internalRttiA));
        VerifyCurrentReport("function-type-mismatch", "0x401000", "fn.cpp", 140, 3, 0x401000u, "function_type_mismatch_v1 identical pointer matches even with leading star");

        __ubsan_handle_function_type_mismatch_v1(&data, 0x401800u,
                                                 reinterpret_cast<std::uintptr_t>(&internalRttiA),
                                                 reinterpret_cast<std::uintptr_t>(&internalRttiB));
        VerifyCurrentReport("function-type-mismatch", "0x401800", "fn.cpp", 140, 3, 0x401800u, "function_type_mismatch_v1 leading star different addresses reports mismatch");

        __ubsan_handle_function_type_mismatch_v1(&data, 0x402000u,
                                                 reinterpret_cast<std::uintptr_t>(&calleeRttiA),
                                                 reinterpret_cast<std::uintptr_t>(&fnRttiDifferentName));
        Require(errno == 37, "function_type_mismatch_v1 keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x402000", "fn.cpp", 140, 3, 0x402000u, "function_type_mismatch_v1 mismatch report");
    }

    {
        TestDynamicTypeCacheMissData data{{"vptr.cpp", 150, 7}, &baseType, nullptr, 4};
        errno = 38;
        __ubsan_handle_dynamic_type_cache_miss(&data, 0x500000u, 0x1234u);
        Require(errno == 38, "dynamic_type_cache_miss keeps errno");
        VerifyCurrentReport("dynamic-type-mismatch", "member call on address 0x500000", "vptr.cpp", 150, 7, 0x500000u, "dynamic_type_cache_miss report");

        const TestItaniumTypeInfo siMetaTypeInfo{0, "N10__cxxabiv120__si_class_type_infoE"};
        const TestItaniumVtable siMetaVtable{0, reinterpret_cast<std::uintptr_t>(&siMetaTypeInfo), 0};
        const std::uintptr_t siMetaVptr = reinterpret_cast<std::uintptr_t>(&siMetaVtable.firstMethod);

        const TestItaniumTypeInfo baseRtti{0, "4Base"};
        const TestItaniumTypeInfo baseRttiCopy{0, "4Base"};
        const TestSiClassTypeInfo derivedRtti{siMetaVptr, "7Derived", reinterpret_cast<std::uintptr_t>(&baseRtti)};
        const TestItaniumTypeInfo unrelatedRtti{0, "9Unrelated"};

        const TestItaniumVtable baseVtable{0, reinterpret_cast<std::uintptr_t>(&baseRtti), 0};
        const TestItaniumVtable derivedVtable{0, reinterpret_cast<std::uintptr_t>(&derivedRtti), 0};
        const TestItaniumVtable unrelatedVtable{0, reinterpret_cast<std::uintptr_t>(&unrelatedRtti), 0};

        TestPolymorphicObject baseObj{reinterpret_cast<std::uintptr_t>(&baseVtable.firstMethod)};
        TestPolymorphicObject derivedObj{reinterpret_cast<std::uintptr_t>(&derivedVtable.firstMethod)};
        TestPolymorphicObject unrelatedObj{reinterpret_cast<std::uintptr_t>(&unrelatedVtable.firstMethod)};

        TestDynamicTypeCacheMissData validData{{"vptr_valid.cpp", 151, 1}, &baseType, &baseRtti, 4};
        TestDynamicTypeCacheMissData validCopyData{{"vptr_valid.cpp", 152, 1}, &baseType, &baseRttiCopy, 4};

        __ubsan_handle_dynamic_type_cache_miss(&validData, reinterpret_cast<std::uintptr_t>(&baseObj), 0x1111u);
        Require(errno == 38, "dynamic_type_cache_miss valid exact object keeps errno");
        VerifyCurrentReport("dynamic-type-mismatch", "member call on address 0x500000", "vptr.cpp", 150, 7, 0x500000u, "valid exact object produces no report");

        __ubsan_handle_dynamic_type_cache_miss_abort(&validCopyData, reinterpret_cast<std::uintptr_t>(&baseObj), 0x2222u);
        Require(errno == 38, "dynamic_type_cache_miss_abort valid name-matched object does not abort");
        VerifyCurrentReport("dynamic-type-mismatch", "member call on address 0x500000", "vptr.cpp", 150, 7, 0x500000u, "valid name-matched object produces no report");

        __ubsan_handle_dynamic_type_cache_miss(&validData, reinterpret_cast<std::uintptr_t>(&derivedObj), 0x3333u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&validData, reinterpret_cast<std::uintptr_t>(&derivedObj), 0x3333u);
        Require(errno == 38, "dynamic_type_cache_miss_abort valid derived object does not abort");
        VerifyCurrentReport("dynamic-type-mismatch", "member call on address 0x500000", "vptr.cpp", 150, 7, 0x500000u, "valid derived object produces no report");

        __ubsan_handle_dynamic_type_cache_miss(&validData, reinterpret_cast<std::uintptr_t>(&unrelatedObj), 0x4444u);
        Require(errno == 38, "dynamic_type_cache_miss mismatched object keeps errno");
        VerifyCurrentReport("dynamic-type-mismatch", "which does not point to an object of type 'Base'", "vptr_valid.cpp", 151, 1,
                            reinterpret_cast<std::uintptr_t>(&unrelatedObj), "mismatched dynamic type reports");

        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&validData, reinterpret_cast<std::uintptr_t>(&unrelatedObj), 0x4444u);
        }, "dynamic_type_cache_miss_abort mismatched object faults");

        const TestItaniumTypeInfo vmiMetaTypeInfo{0, "N10__cxxabiv121__vmi_class_type_infoE"};
        const TestItaniumVtable vmiMetaVtable{0, reinterpret_cast<std::uintptr_t>(&vmiMetaTypeInfo), 0};
        const std::uintptr_t vmiMetaVptr = reinterpret_cast<std::uintptr_t>(&vmiMetaVtable.firstMethod);

        const TestItaniumTypeInfo primaryBaseRtti{0, "11PrimaryBase"};
        const TestItaniumTypeInfo secondaryBaseRtti{0, "13SecondaryBase"};
        const TestVmiClassTypeInfo2 multiDerivedRtti{
            vmiMetaVptr,
            "12MultiDerived",
            0,
            2,
            {
                {reinterpret_cast<std::uintptr_t>(&primaryBaseRtti), (static_cast<std::intptr_t>(0) << 8) | 2},
                {reinterpret_cast<std::uintptr_t>(&secondaryBaseRtti), (static_cast<std::intptr_t>(sizeof(std::uintptr_t)) << 8) | 2},
            },
        };

        const TestItaniumVtable multiPrimaryVtable{0, reinterpret_cast<std::uintptr_t>(&multiDerivedRtti), 0};
        const TestItaniumVtable multiSecondaryVtable{-static_cast<std::ptrdiff_t>(sizeof(std::uintptr_t)),
                                                     reinterpret_cast<std::uintptr_t>(&multiDerivedRtti), 0};

        TestMultiPolymorphicObject multiObj{
            reinterpret_cast<std::uintptr_t>(&multiPrimaryVtable.firstMethod),
            reinterpret_cast<std::uintptr_t>(&multiSecondaryVtable.firstMethod),
        };
        const auto primarySubobjAddr = reinterpret_cast<std::uintptr_t>(&multiObj.primaryVptr);
        const auto secondarySubobjAddr = reinterpret_cast<std::uintptr_t>(&multiObj.secondaryVptr);

        TestDynamicTypeCacheMissData expectPrimary{{"vptr_mi.cpp", 155, 1}, &baseType, &primaryBaseRtti, 4};
        TestDynamicTypeCacheMissData expectSecondary{{"vptr_mi.cpp", 156, 1}, &baseType, &secondaryBaseRtti, 4};
        TestDynamicTypeCacheMissData expectMultiDerived{{"vptr_mi.cpp", 157, 1}, &baseType, &multiDerivedRtti, 4};

        __ubsan_handle_dynamic_type_cache_miss_abort(&expectPrimary, primarySubobjAddr, 0x7001u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&expectMultiDerived, primarySubobjAddr, 0x7002u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&expectSecondary, secondarySubobjAddr, 0x7003u);

        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&expectMultiDerived, secondarySubobjAddr, 0x7004u);
        }, "dynamic_type_cache_miss_abort rejects derived expectation at secondary base subobject");
        VerifyCurrentReport("dynamic-type-mismatch", "which does not point to an object of type 'Base'", "vptr_mi.cpp", 157, 1,
                            secondarySubobjAddr, "secondary subobject does not match derived type");

        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&expectSecondary, primarySubobjAddr, 0x7005u);
        }, "dynamic_type_cache_miss_abort rejects secondary base expectation at primary offset");

        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&expectPrimary, secondarySubobjAddr, 0x7006u);
        }, "dynamic_type_cache_miss_abort rejects primary base expectation at secondary offset");

        const TestItaniumTypeInfo ctorVbaseRtti{0, "9CtorVbase"};
        const std::ptrdiff_t vbaseSlotOffset = -static_cast<std::ptrdiff_t>(3 * sizeof(std::uintptr_t));
        const TestVmiClassTypeInfo1 ctorSecondRtti{
            vmiMetaVptr,
            "10CtorSecond",
            0,
            1,
            {
                {reinterpret_cast<std::uintptr_t>(&ctorVbaseRtti), (static_cast<std::intptr_t>(vbaseSlotOffset) << 8) | 3},
            },
        };
        const TestItaniumVtable ctorVbaseVtable{static_cast<std::ptrdiff_t>(sizeof(std::uintptr_t)),
                                                reinterpret_cast<std::uintptr_t>(&ctorSecondRtti), 0};
        const TestVbaseItaniumVtable ctorSecondVtable{-static_cast<std::ptrdiff_t>(sizeof(std::uintptr_t)),
                                                      0,
                                                      reinterpret_cast<std::uintptr_t>(&ctorSecondRtti), 0};
        TestMultiPolymorphicObject ctorObj{
            reinterpret_cast<std::uintptr_t>(&ctorVbaseVtable.firstMethod),
            reinterpret_cast<std::uintptr_t>(&ctorSecondVtable.firstMethod),
        };
        const auto ctorVbaseAddr = reinterpret_cast<std::uintptr_t>(&ctorObj.primaryVptr);
        TestDynamicTypeCacheMissData expectCtorVbase{{"vptr_ctor.cpp", 158, 1}, &baseType, &ctorVbaseRtti, 4};
        TestDynamicTypeCacheMissData expectCtorSecond{{"vptr_ctor.cpp", 159, 1}, &baseType, &ctorSecondRtti, 4};

        __ubsan_handle_dynamic_type_cache_miss(&expectCtorVbase, ctorVbaseAddr, 0x7007u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&expectCtorVbase, ctorVbaseAddr, 0x7008u);
        VerifyCurrentReport("dynamic-type-mismatch", "which does not point to an object of type 'Base'", "vptr_mi.cpp", 155, 1,
                            secondarySubobjAddr, "construction vtable positive offsetToTop produces no report");

        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&expectCtorSecond, ctorVbaseAddr, 0x7009u);
        }, "construction vtable positive offsetToTop rejects derived expectation at virtual base address");

#if !defined(_WIN32)
        RealDerived realDerived;
        RealMultiDerived realMultiDerived;
        RealVirtDerived realVirtDerived;
        RealUnrelated realUnrelated;
        bool sawPositiveOffset = false;
        RealVirtDiamond realVirtDiamond(&baseType, sawPositiveOffset);
        Require(sawPositiveOffset, "real C++ construction vtable exercised positive offsetToTop");
        TestDynamicTypeCacheMissData realData{{"vptr_real.cpp", 160, 1}, &baseType, &typeid(RealBase), 4};
        TestDynamicTypeCacheMissData realSecondData{{"vptr_real.cpp", 161, 1}, &baseType, &typeid(RealSecondBase), 4};
        TestDynamicTypeCacheMissData realMultiData{{"vptr_real.cpp", 162, 1}, &baseType, &typeid(RealMultiDerived), 4};
        TestDynamicTypeCacheMissData realVirtData{{"vptr_real.cpp", 163, 1}, &baseType, &typeid(RealVirtDerived), 4};
        __ubsan_handle_dynamic_type_cache_miss_abort(&realData, reinterpret_cast<std::uintptr_t>(&realDerived), 0x5555u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&realData, reinterpret_cast<std::uintptr_t>(static_cast<RealBase*>(&realMultiDerived)), 0x5556u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&realSecondData, reinterpret_cast<std::uintptr_t>(static_cast<RealSecondBase*>(&realMultiDerived)), 0x5557u);
        __ubsan_handle_dynamic_type_cache_miss_abort(&realData, reinterpret_cast<std::uintptr_t>(static_cast<RealBase*>(&realVirtDerived)), 0x5558u);
        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&realMultiData, reinterpret_cast<std::uintptr_t>(static_cast<RealSecondBase*>(&realMultiDerived)), 0x5559u);
        }, "dynamic_type_cache_miss_abort rejects RealMultiDerived at RealSecondBase subobject");
        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&realVirtData, reinterpret_cast<std::uintptr_t>(static_cast<RealBase*>(&realVirtDerived)), 0x555au);
        }, "dynamic_type_cache_miss_abort rejects RealVirtDerived at virtual RealBase subobject");
        RequireGuestFaultKeepingErrno([&] {
            __ubsan_handle_dynamic_type_cache_miss_abort(&realData, reinterpret_cast<std::uintptr_t>(&realUnrelated), 0x6666u);
        }, "dynamic_type_cache_miss_abort real unrelated object faults");
#endif
    }
}

void TestAbortHandlers() {
    const TestTypeDescriptor<4> intType{0, (5u << 1u) | 1u, "int"};
    const TestTypeDescriptor<7> doubleType{1, 64u, "double"};
    const TestTypeDescriptor<5> boolType{0, (3u << 1u) | 0u, "bool"};
    const TestTypeDescriptor<8> arrType{0xffff, 0, "int [4]"};
    const TestTypeDescriptor<11> fnType{0xffff, 0, "void (int)"};
    const TestTypeDescriptor<5> baseType{0xffff, 0, "Base"};

    TestOverflowData ov{{"abort.cpp", 1, 1}, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_add_overflow_abort(&ov, 2147483647u, 1u); }, "add_overflow_abort faults");
    VerifyCurrentReport("signed-integer-overflow", "2147483647 + 1", "abort.cpp", 1, 1, 0, "add_overflow_abort recorded report");

    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_sub_overflow_abort(&ov, 0u, 1u); }, "sub_overflow_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_mul_overflow_abort(&ov, 100000u, 100000u); }, "mul_overflow_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_negate_overflow_abort(&ov, static_cast<std::uintptr_t>(-2147483648LL)); }, "negate_overflow_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_divrem_overflow_abort(&ov, 10u, 0u); }, "divrem_overflow_abort faults");

    TestShiftOutOfBoundsData sh{{"abort.cpp", 2, 1}, &intType, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_shift_out_of_bounds_abort(&sh, 1u, 32u); }, "shift_out_of_bounds_abort faults");

    TestOutOfBoundsData oob{{"abort.cpp", 3, 1}, &arrType, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_out_of_bounds_abort(&oob, 9u); }, "out_of_bounds_abort faults");

    TestPointerOverflowData po{{"abort.cpp", 4, 1}};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_pointer_overflow_abort(&po, 0u, 0u); }, "pointer_overflow_abort faults");

    TestFloatCastOverflowData fc{{"abort.cpp", 5, 1}, &doubleType, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_float_cast_overflow_abort(&fc, 0u); }, "float_cast_overflow_abort faults");

    TestImplicitConversionData ic{{"abort.cpp", 6, 1}, &intType, &intType, 0};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_implicit_conversion_abort(&ic, 256u, 0u); }, "implicit_conversion_abort faults");

    TestInvalidValueData iv{{"abort.cpp", 7, 1}, &boolType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_load_invalid_value_abort(&iv, 2u); }, "load_invalid_value_abort faults");

    TestInvalidBuiltinData ib{{"abort.cpp", 8, 1}, 0};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_invalid_builtin_abort(&ib); }, "invalid_builtin_abort faults");

    TestUnreachableData ur{{"abort.cpp", 9, 1}};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_builtin_unreachable(&ur); }, "builtin_unreachable faults");
    VerifyCurrentReport("unreachable-call", "unreachable program point", "abort.cpp", 9, 1, 0, "builtin_unreachable recorded report");

    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_missing_return(&ur); }, "missing_return faults");
    VerifyCurrentReport("missing-return", "without returning a value", "abort.cpp", 9, 1, 0, "missing_return recorded report");

    TestVlaBoundData vla{{"abort.cpp", 10, 1}, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_vla_bound_not_positive_abort(&vla, 0u); }, "vla_bound_not_positive_abort faults");

    TestTypeMismatchData tm0{{"abort.cpp", 11, 1}, &intType, 4u, 0};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_type_mismatch_abort(&tm0, 0u); }, "type_mismatch_abort faults");

    TestTypeMismatchDataV1 tm1{{"abort.cpp", 12, 1}, &intType, 2, 0};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_type_mismatch_v1_abort(&tm1, 0u); }, "type_mismatch_v1_abort faults");

    TestAlignmentAssumptionData aa{{"abort.cpp", 13, 1}, {"abort.cpp", 13, 1}, &intType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_alignment_assumption_abort(&aa, 0x1001u, 8u, 0u); }, "alignment_assumption_abort faults");

    TestNonNullArgData nna{{"abort.cpp", 14, 1}, {"abort.cpp", 14, 1}, 1};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nonnull_arg_abort(&nna); }, "nonnull_arg_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nullability_arg_abort(&nna); }, "nullability_arg_abort faults");

    TestNonNullReturnData nnr{{"abort.cpp", 15, 1}, {"abort.cpp", 15, 1}};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nonnull_return_abort(&nnr); }, "nonnull_return_abort faults");

    TestNonNullReturnDataV1 nnr1{{"abort.cpp", 16, 1}};
    TestSourceLocation nnrLoc{"abort.cpp", 17, 2};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nonnull_return_v1_abort(&nnr1, &nnrLoc); }, "nonnull_return_v1_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nullability_return_v1_abort(&nnr1, &nnrLoc); }, "nullability_return_v1_abort faults");

    TestFunctionTypeMismatchData ftm{{"abort.cpp", 18, 1}, &fnType};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_function_type_mismatch_abort(&ftm, 0x5000u); }, "function_type_mismatch_abort faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_function_type_mismatch_v1_abort(&ftm, 0x5000u, 1u, 2u); }, "function_type_mismatch_v1_abort faults");

    TestDynamicTypeCacheMissData dtcm{{"abort.cpp", 19, 1}, &baseType, nullptr, 0};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_dynamic_type_cache_miss_abort(&dtcm, 0x6000u, 0u); }, "dynamic_type_cache_miss_abort faults");
}

void TestInvalidGuestPointers() {
#ifdef _WIN32
    const std::size_t pageSize = 4096;
    auto* unmapped = static_cast<char*>(VirtualAlloc(nullptr, pageSize, MEM_RESERVE, PAGE_NOACCESS));
    auto* readOnly = static_cast<char*>(VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY));
    Require(unmapped != nullptr && readOnly != nullptr, "allocate guard pages");
#else
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    auto* unmapped = static_cast<char*>(mmap(nullptr, pageSize, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    auto* readOnly = static_cast<char*>(mmap(nullptr, pageSize, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(unmapped != MAP_FAILED && readOnly != MAP_FAILED, "allocate guard pages");
#endif

    RequireGuestFaultKeepingErrno([] { __ubsan_handle_add_overflow(nullptr, 1u, 2u); }, "null data faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_add_overflow(unmapped, 1u, 2u); }, "unmapped data faults");

    TestOverflowData badFilename{{unmapped, 1, 1}, nullptr};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_add_overflow(&badFilename, 1u, 2u); }, "unmapped filename faults");

    TestOverflowData badType{{"ok.cpp", 1, 1}, unmapped};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_add_overflow(&badType, 1u, 2u); }, "unmapped type descriptor faults");

    TestNonNullReturnDataV1 validRetData{{"ok.cpp", 1, 1}};
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nonnull_return_v1(&validRetData, nullptr); }, "null return_v1 loc faults");
    RequireGuestFaultKeepingErrno([&] { __ubsan_handle_nonnull_return_v1(&validRetData, unmapped); }, "unmapped return_v1 loc faults");

    RequireGuestFaultKeepingErrno([&] {
        __ubsan_get_current_report_data(reinterpret_cast<const char**>(unmapped), nullptr, nullptr, nullptr, nullptr, nullptr);
    }, "unmapped outIssueKind faults");

    unsigned lineVal = 777;
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_get_current_report_data(nullptr, nullptr, nullptr, &lineVal, reinterpret_cast<unsigned*>(readOnly), nullptr);
    }, "read-only outCol faults");
    Require(lineVal == 777, "failed report query does not partially write earlier outputs");

    TestOverflowData nullLocAndType{{nullptr, 0, 0}, nullptr};
    errno = 19;
    __ubsan_handle_add_overflow(&nullLocAndType, 1u, 2u);
    Require(errno == 19, "null filename and null type are tolerated");
    VerifyCurrentReport("unsigned-integer-overflow", "<unknown type>", "<unknown>", 0, 0, 0, "null filename and null type report");

    const TestTypeDescriptor<12> longDoubleType{1, 80u, "long double"};
    const TestTypeDescriptor<9> int128Type{0, (7u << 1u) | 1u, "__int128"};
    const TestTypeDescriptor<4> intType{0, (5u << 1u) | 1u, "int"};
    const TestTypeDescriptor<11> fnType{0xffff, 0, "void (int)"};
    const TestTypeDescriptor<5> baseType{0xffff, 0, "Base"};

    const long double ldOne = 1.0L;
    TestOverflowData ldDivData{{"ld.cpp", 1, 1}, &longDoubleType};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_divrem_overflow(&ldDivData, reinterpret_cast<std::uintptr_t>(unmapped), reinterpret_cast<std::uintptr_t>(&ldOne));
    }, "long double divrem with unreadable lhs faults");
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_divrem_overflow(&ldDivData, reinterpret_cast<std::uintptr_t>(&ldOne), reinterpret_cast<std::uintptr_t>(unmapped));
    }, "long double divrem with unreadable rhs faults");

    TestShiftOutOfBoundsData wideShiftBadLhs{{"sh128.cpp", 2, 1}, &int128Type, &intType};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_shift_out_of_bounds(&wideShiftBadLhs, reinterpret_cast<std::uintptr_t>(unmapped), 128u);
    }, "128-bit shift with unreadable lhs faults on oversized exponent path");

    const TestItaniumTypeInfo matchRttiA{0, "FviE"};
    const TestItaniumTypeInfo matchRttiB{0, "FviE"};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_function_type_mismatch_v1(nullptr, 0x1000u,
                                                 reinterpret_cast<std::uintptr_t>(&matchRttiA),
                                                 reinterpret_cast<std::uintptr_t>(&matchRttiB));
    }, "function_type_mismatch_v1 null data faults even with matching RTTI");
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_function_type_mismatch_v1_abort(nullptr, 0x1000u,
                                                       reinterpret_cast<std::uintptr_t>(&matchRttiA),
                                                       reinterpret_cast<std::uintptr_t>(&matchRttiB));
    }, "function_type_mismatch_v1_abort null data faults even with matching RTTI");

    TestFunctionTypeMismatchData validFnData{{"fn_bad_rtti.cpp", 3, 1}, &fnType};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_function_type_mismatch_v1(&validFnData, 0x1000u,
                                                 reinterpret_cast<std::uintptr_t>(&matchRttiA),
                                                 reinterpret_cast<std::uintptr_t>(unmapped));
    }, "function_type_mismatch_v1 unreadable RTTI faults");

    const TestItaniumTypeInfo baseRtti{0, "4Base"};
    TestDynamicTypeCacheMissData vptrBadObj{{"vptr_bad.cpp", 4, 1}, &baseType, &baseRtti, 4};
    RequireGuestFaultKeepingErrno([&] {
        __ubsan_handle_dynamic_type_cache_miss(&vptrBadObj, reinterpret_cast<std::uintptr_t>(unmapped), 0x1u);
    }, "dynamic_type_cache_miss unreadable object vptr faults");

#ifdef _WIN32
    VirtualFree(unmapped, 0, MEM_RELEASE);
    VirtualFree(readOnly, 0, MEM_RELEASE);
#else
    munmap(unmapped, pageSize);
    munmap(readOnly, pageSize);
#endif
}

void TestReportSnapshotStability() {
    const TestTypeDescriptor<4> intType{0, (5u << 1u) | 1u, "int"};
    TestOverflowData reportAData{{"snap_a.cpp", 10, 1}, &intType};
    __ubsan_handle_add_overflow(&reportAData, 2147483647u, 1u);

    const char* textA = __ubsan_current_error_report();
    const char* kindA = nullptr;
    const char* msgA = nullptr;
    const char* fileA = nullptr;
    unsigned lineA = 0;
    unsigned colA = 0;
    char* addrA = nullptr;
    __ubsan_get_current_report_data(&kindA, &msgA, &fileA, &lineA, &colA, &addrA);

    std::thread publisher([] {
        TestPointerOverflowData reportBData{{"snap_b.cpp", 20, 2}};
        __ubsan_handle_pointer_overflow(&reportBData, 0x1234u, 0x10u);
    });
    publisher.join();

    Require(textA != nullptr && std::strstr(textA, "snap_a.cpp") != nullptr &&
            std::strstr(textA, "2147483647 + 1") != nullptr,
            "previous __ubsan_current_error_report pointer remains stable after concurrent publication");
    Require(kindA != nullptr && std::strcmp(kindA, "signed-integer-overflow") == 0 &&
            msgA != nullptr && std::strstr(msgA, "2147483647 + 1") != nullptr &&
            fileA != nullptr && std::strcmp(fileA, "snap_a.cpp") == 0 &&
            lineA == 10 && colA == 1 && addrA == nullptr,
            "previous __ubsan_get_current_report_data pointers remain stable after concurrent publication");

    VerifyCurrentReport("pointer-overflow", "overflowed", "snap_b.cpp", 20, 2, 0x1234u,
                        "subsequent query reflects newly published report");
}

void TestUntouchedExportsStillNotImplemented() {
    RequireNotImplemented([] { __asan_describe_address(); }, "__asan_describe_address remains NotImplemented");
    RequireNotImplemented([] { __sanitizer_print_stack_trace(); }, "__sanitizer_print_stack_trace remains NotImplemented");
    RequireNotImplemented([] { __ubsan_vptr_type_cache(); }, "__ubsan_vptr_type_cache remains NotImplemented");
}

}

int main() {
    TestInitialState();
    TestRecoverableHandlers();
    TestAbortHandlers();
    TestInvalidGuestPointers();
    TestReportSnapshotStability();
    TestUntouchedExportsStillNotImplemented();
    return 0;
}
