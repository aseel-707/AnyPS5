#include "prx/libSceAddressSanitizer/libSceAddressSanitizer.hpp"
#include "prx/libc/include/General.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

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
    const TestTypeDescriptor<7> doubleType{1, 64u, "double"};
    const TestTypeDescriptor<5> boolType{0, (3u << 1u) | 0u, "bool"};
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
    }

    {
        TestShiftOutOfBoundsData data{{"shift.cpp", 20, 3}, &intType, &intType};
        errno = 23;
        __ubsan_handle_shift_out_of_bounds(&data, 1u, 33u);
        Require(errno == 23, "shift_out_of_bounds keeps errno");
        VerifyCurrentReport("shift-out-of-bounds", "shift exponent 33 is too large", "shift.cpp", 20, 3, 0, "shift_out_of_bounds report");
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
    }

    {
        TestImplicitConversionData data{{"conv.cpp", 60, 4}, &intType, &uintType, 3};
        errno = 27;
        __ubsan_handle_implicit_conversion(&data, static_cast<std::uintptr_t>(-1LL), 4294967295u);
        Require(errno == 27, "implicit_conversion keeps errno");
        VerifyCurrentReport("implicit-integer-sign-change", "changed the value to 4294967295", "conv.cpp", 60, 4, 0, "implicit_conversion report");
    }

    {
        TestInvalidValueData data{{"bool.cpp", 70, 1}, &boolType};
        errno = 28;
        __ubsan_handle_load_invalid_value(&data, 42u);
        Require(errno == 28, "load_invalid_value keeps errno");
        VerifyCurrentReport("invalid-bool-load", "load of value 42", "bool.cpp", 70, 1, 0, "load_invalid_value report");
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
        errno = 34;
        __ubsan_handle_nonnull_arg(&data);
        Require(errno == 34, "nonnull_arg keeps errno");
        VerifyCurrentReport("invalid-null-argument", "argument 2", "nnarg.cpp", 120, 9, 0, "nonnull_arg report");

        __ubsan_handle_nullability_arg(&data);
        Require(errno == 34, "nullability_arg keeps errno");
        VerifyCurrentReport("invalid-null-argument", "argument 2", "nnarg.cpp", 120, 9, 0, "nullability_arg report");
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
        errno = 36;
        __ubsan_handle_nonnull_return_v1(&data, &retLoc);
        Require(errno == 36, "nonnull_return_v1 keeps errno");
        VerifyCurrentReport("invalid-null-return-value", "null pointer returned", "nnret1.cpp", 135, 10, 0, "nonnull_return_v1 report");

        __ubsan_handle_nullability_return_v1(&data, &retLoc);
        Require(errno == 36, "nullability_return_v1 keeps errno");
        VerifyCurrentReport("invalid-null-return-value", "null pointer returned", "nnret1.cpp", 135, 10, 0, "nullability_return_v1 report");
    }

    {
        TestFunctionTypeMismatchData data{{"fn.cpp", 140, 3}, &fnType};
        errno = 37;
        __ubsan_handle_function_type_mismatch(&data, 0x401000u);
        Require(errno == 37, "function_type_mismatch keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x401000", "fn.cpp", 140, 3, 0x401000u, "function_type_mismatch report");

        __ubsan_handle_function_type_mismatch_v1(&data, 0x402000u, 0x10u, 0x20u);
        Require(errno == 37, "function_type_mismatch_v1 keeps errno");
        VerifyCurrentReport("function-type-mismatch", "0x402000", "fn.cpp", 140, 3, 0x402000u, "function_type_mismatch_v1 report");
    }

    {
        TestDynamicTypeCacheMissData data{{"vptr.cpp", 150, 7}, &baseType, nullptr, 4};
        errno = 38;
        __ubsan_handle_dynamic_type_cache_miss(&data, 0x500000u, 0x1234u);
        Require(errno == 38, "dynamic_type_cache_miss keeps errno");
        VerifyCurrentReport("dynamic-type-mismatch", "member call on address 0x500000", "vptr.cpp", 150, 7, 0x500000u, "dynamic_type_cache_miss report");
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

#ifdef _WIN32
    VirtualFree(unmapped, 0, MEM_RELEASE);
    VirtualFree(readOnly, 0, MEM_RELEASE);
#else
    munmap(unmapped, pageSize);
    munmap(readOnly, pageSize);
#endif
}

void TestUntouchedExportsStillNotImplemented() {
    RequireNotImplemented([] { __asan_init(); }, "__asan_init remains NotImplemented");
    RequireNotImplemented([] { __sanitizer_print_stack_trace(); }, "__sanitizer_print_stack_trace remains NotImplemented");
    RequireNotImplemented([] { __ubsan_vptr_type_cache(); }, "__ubsan_vptr_type_cache remains NotImplemented");
}

}

int main() {
    TestInitialState();
    TestRecoverableHandlers();
    TestAbortHandlers();
    TestInvalidGuestPointers();
    TestUntouchedExportsStillNotImplemented();
    return 0;
}
