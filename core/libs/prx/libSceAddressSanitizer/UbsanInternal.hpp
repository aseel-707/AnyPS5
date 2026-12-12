#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "prx/libc/include/General.hpp"

namespace UbsanRuntime {

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() noexcept {
        errno = savedErrno;
    }
};

struct GuestSourceLocation {
    const char* filename;
    std::uint32_t line;
    std::uint32_t column;
};

struct GuestTypeDescriptorHeader {
    std::uint16_t typeKind;
    std::uint16_t typeInfo;
};

struct GuestOverflowData {
    GuestSourceLocation loc;
    const void* type;
};

struct GuestShiftOutOfBoundsData {
    GuestSourceLocation loc;
    const void* lhsType;
    const void* rhsType;
};

struct GuestOutOfBoundsData {
    GuestSourceLocation loc;
    const void* arrayType;
    const void* indexType;
};

struct GuestPointerOverflowData {
    GuestSourceLocation loc;
};

struct GuestFloatCastOverflowData {
    GuestSourceLocation loc;
    const void* fromType;
    const void* toType;
};

struct GuestImplicitConversionData {
    GuestSourceLocation loc;
    const void* fromType;
    const void* toType;
    std::uint8_t kind;
};

struct GuestInvalidValueData {
    GuestSourceLocation loc;
    const void* type;
};

struct GuestInvalidBuiltinData {
    GuestSourceLocation loc;
    std::uint8_t kind;
};

struct GuestUnreachableData {
    GuestSourceLocation loc;
};

struct GuestVlaBoundData {
    GuestSourceLocation loc;
    const void* type;
};

struct GuestTypeMismatchData {
    GuestSourceLocation loc;
    const void* type;
    std::uintptr_t alignment;
    std::uint8_t typeCheckKind;
};

struct GuestTypeMismatchDataV1 {
    GuestSourceLocation loc;
    const void* type;
    std::uint8_t logAlignment;
    std::uint8_t typeCheckKind;
};

struct GuestAlignmentAssumptionData {
    GuestSourceLocation loc;
    GuestSourceLocation assumptionLoc;
    const void* type;
};

struct GuestNonNullArgData {
    GuestSourceLocation loc;
    GuestSourceLocation attrLoc;
    std::int32_t argIndex;
};

struct GuestNonNullReturnData {
    GuestSourceLocation loc;
    GuestSourceLocation attrLoc;
};

struct GuestNonNullReturnDataV1 {
    GuestSourceLocation attrLoc;
};

struct GuestFunctionTypeMismatchData {
    GuestSourceLocation loc;
    const void* type;
};

struct GuestDynamicTypeCacheMissData {
    GuestSourceLocation loc;
    const void* type;
    const void* typeInfo;
    std::uint8_t typeCheckKind;
};

struct GuestVtablePrefix {
    std::ptrdiff_t offsetToTop;
    std::uintptr_t typeInfo;
};

struct GuestItaniumTypeInfo {
    std::uintptr_t vptr;
    const char* name;
};

struct GuestSiClassTypeInfo {
    std::uintptr_t vptr;
    const char* name;
    std::uintptr_t baseType;
};

struct ParsedLocation {
    std::string filename;
    unsigned line = 0;
    unsigned col = 0;
};

struct ParsedType {
    bool valid = false;
    std::uint16_t kind = 0xffff;
    std::uint16_t info = 0;
    std::string name = "<unknown type>";

    bool IsInteger() const noexcept {
        return valid && kind == 0;
    }

    bool IsFloat() const noexcept {
        return valid && kind == 1;
    }

    bool IsSignedInteger() const noexcept {
        return IsInteger() && (info & 1u) != 0;
    }

    unsigned IntegerBitWidth() const noexcept {
        if (!IsInteger()) return 0;
        const unsigned shift = static_cast<unsigned>(info >> 1u);
        if (shift >= 16u) return 0;
        return 1u << shift;
    }

    unsigned FloatBitWidth() const noexcept {
        if (!IsFloat()) return 0;
        return info;
    }
};

struct ReportState {
    std::mutex mutex;
    char report[4096]{};
    std::size_t reportLength = 0;
    char issueKind[128]{};
    char message[2048]{};
    char filename[1024]{};
    unsigned line = 0;
    unsigned col = 0;
    char* memoryAddr = nullptr;
};

inline ReportState& State() {
    static ReportState state;
    return state;
}

inline std::size_t CopyIntoBuffer(char* destination, std::size_t capacity, const std::string& source) noexcept {
    if (capacity == 0) return 0;
    const std::size_t count = source.size() < capacity - 1 ? source.size() : capacity - 1;
    if (count > 0) std::memcpy(destination, source.data(), count);
    destination[count] = '\0';
    return count;
}

template<typename TStruct>
inline void ReadGuestStructOrFault(TStruct& out, const void* guestPtr, const char* funcName) {
    if (guestPtr == nullptr || !GuestCopyIn_nid_no_patch(&out, guestPtr, sizeof(TStruct))) {
        GuestFault_nid_no_patch(funcName);
    }
}

inline std::string ReadGuestStringOrFault(const char* guestStr, std::size_t maxLen, const char* fallback, const char* funcName) {
    if (guestStr == nullptr) return fallback;
    std::string result;
    const int status = CopyGuestString_nid_no_patch(guestStr, maxLen, result);
    if (status == 0) return result;
    if (status == 14) GuestFault_nid_no_patch(funcName);
    return fallback;
}

inline ParsedLocation ParseLocation(const GuestSourceLocation& loc, const char* funcName) {
    ParsedLocation parsed;
    parsed.filename = ReadGuestStringOrFault(loc.filename, 1024, "<unknown>", funcName);
    parsed.line = loc.line;
    parsed.col = loc.column;
    return parsed;
}

inline ParsedType ParseType(const void* typePtr, const char* funcName) {
    ParsedType parsed;
    if (typePtr == nullptr) return parsed;
    GuestTypeDescriptorHeader header{};
    if (!GuestCopyIn_nid_no_patch(&header, typePtr, sizeof(header))) {
        GuestFault_nid_no_patch(funcName);
    }
    parsed.valid = true;
    parsed.kind = header.typeKind;
    parsed.info = header.typeInfo;
    const auto* namePtr = static_cast<const char*>(typePtr) + sizeof(GuestTypeDescriptorHeader);
    parsed.name = ReadGuestStringOrFault(namePtr, 512, "<unknown type>", funcName);
    return parsed;
}

inline std::string FormatHex(std::uintptr_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(value));
    return buf;
}

inline bool ExtractSignedInt(const ParsedType& type, std::uintptr_t raw, std::int64_t& out) {
    const unsigned width = type.IntegerBitWidth();
    if (width == 0 || width > 64) return false;
    std::uint64_t bits = static_cast<std::uint64_t>(raw);
    if (width < 64) {
        const std::uint64_t mask = (std::uint64_t{1} << width) - 1;
        const std::uint64_t signBit = std::uint64_t{1} << (width - 1);
        bits &= mask;
        if ((bits & signBit) != 0) bits |= ~mask;
    }
    std::memcpy(&out, &bits, sizeof(out));
    return true;
}

inline bool ExtractUnsignedInt(const ParsedType& type, std::uintptr_t raw, std::uint64_t& out) {
    const unsigned width = type.IntegerBitWidth();
    if (width == 0 || width > 64) return false;
    std::uint64_t bits = static_cast<std::uint64_t>(raw);
    if (width < 64) bits &= (std::uint64_t{1} << width) - 1;
    out = bits;
    return true;
}

inline std::string FormatValue(const ParsedType& type, std::uintptr_t raw, const char* funcName) {
    char buf[64];
    if (type.IsInteger()) {
        const unsigned width = type.IntegerBitWidth();
        if (width > 64) {
            std::uint64_t words[2]{};
            if (raw == 0 || !GuestCopyIn_nid_no_patch(words, reinterpret_cast<const void*>(raw), sizeof(words))) {
                GuestFault_nid_no_patch(funcName);
            }
            std::snprintf(buf, sizeof(buf), "0x%016llx%016llx",
                          static_cast<unsigned long long>(words[1]),
                          static_cast<unsigned long long>(words[0]));
            return buf;
        }
        if (type.IsSignedInteger()) {
            std::int64_t val = 0;
            if (ExtractSignedInt(type, raw, val)) {
                std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(val));
                return buf;
            }
        } else {
            std::uint64_t val = 0;
            if (ExtractUnsignedInt(type, raw, val)) {
                std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(val));
                return buf;
            }
        }
    } else if (type.IsFloat()) {
        const unsigned width = type.FloatBitWidth();
        if (width == 32) {
            const auto bits = static_cast<std::uint32_t>(raw);
            float f = 0.0f;
            std::memcpy(&f, &bits, sizeof(f));
            std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(f));
            return buf;
        }
        if (width == 64) {
            const auto bits = static_cast<std::uint64_t>(raw);
            double d = 0.0;
            std::memcpy(&d, &bits, sizeof(d));
            std::snprintf(buf, sizeof(buf), "%.17g", d);
            return buf;
        }
        if (width > 64) {
            long double ld = 0.0L;
            if (raw == 0 || !GuestCopyIn_nid_no_patch(&ld, reinterpret_cast<const void*>(raw), sizeof(ld))) {
                GuestFault_nid_no_patch(funcName);
            }
            std::snprintf(buf, sizeof(buf), "%.17Lg", ld);
            return buf;
        }
    }
    return FormatHex(raw);
}

inline const char* TypeCheckKindName(std::uint8_t kind) noexcept {
    static constexpr const char* kKinds[] = {
        "load of",
        "store to",
        "reference binding to",
        "member access within",
        "member call on",
        "constructor call on",
        "downcast of",
        "downcast of",
        "upcast of",
        "cast to virtual base of",
        "_Nonnull binding to",
        "dynamic operation on",
    };
    if (kind < sizeof(kKinds) / sizeof(kKinds[0])) return kKinds[kind];
    return "access of";
}

inline void RecordReport(const ParsedLocation& loc,
                         const std::string& issueKind,
                         const std::string& message,
                         std::uintptr_t memoryAddr) {
    std::string fullReport = loc.filename + ":" + std::to_string(loc.line) + ":" +
                             std::to_string(loc.col) + ": runtime error: " + message;
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.reportLength = CopyIntoBuffer(state.report, sizeof(state.report), fullReport);
    CopyIntoBuffer(state.issueKind, sizeof(state.issueKind), issueKind);
    CopyIntoBuffer(state.message, sizeof(state.message), message);
    CopyIntoBuffer(state.filename, sizeof(state.filename), loc.filename);
    state.line = loc.line;
    state.col = loc.col;
    state.memoryAddr = reinterpret_cast<char*>(memoryAddr);
}

inline void FinishHandler(bool aborting, const char* funcName) {
    if (aborting) GuestFault_nid_no_patch(funcName);
}

inline void HandleBinaryOverflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs,
                                 const char* op, bool aborting, const char* funcName) {
    GuestOverflowData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const bool isSigned = type.IsSignedInteger();
    const std::string kind = isSigned ? "signed-integer-overflow" : "unsigned-integer-overflow";
    const std::string prefix = isSigned ? "signed integer overflow: " : "unsigned integer overflow: ";
    const std::string msg = prefix + FormatValue(type, lhs, funcName) + " " + op + " " +
                            FormatValue(type, rhs, funcName) + " cannot be represented in type '" + type.name + "'";
    RecordReport(loc, kind, msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleNegateOverflow(void* data, std::uintptr_t oldVal, bool aborting, const char* funcName) {
    GuestOverflowData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const std::string kind = type.IsSignedInteger() ? "signed-integer-overflow" : "unsigned-integer-overflow";
    const std::string msg = "negation of " + FormatValue(type, oldVal, funcName) +
                            " cannot be represented in type '" + type.name + "'";
    RecordReport(loc, kind, msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleDivremOverflow(void* data, std::uintptr_t lhs, std::uintptr_t rhs,
                                 bool aborting, const char* funcName) {
    GuestOverflowData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    if (type.IsFloat()) {
        RecordReport(loc, "float-divide-by-zero", "division by zero", 0);
    } else {
        bool isZero = false;
        if (type.IsInteger()) {
            std::uint64_t uval = 0;
            if (ExtractUnsignedInt(type, rhs, uval)) isZero = (uval == 0);
        } else if (rhs == 0) {
            isZero = true;
        }
        if (isZero) {
            RecordReport(loc, "integer-divide-by-zero", "division by zero", 0);
        } else {
            const std::string msg = "division of " + FormatValue(type, lhs, funcName) + " by " +
                                    FormatValue(type, rhs, funcName) + " cannot be represented in type '" + type.name + "'";
            RecordReport(loc, "signed-integer-overflow", msg, 0);
        }
    }
    FinishHandler(aborting, funcName);
}

inline void HandleShiftOutOfBounds(void* data, std::uintptr_t lhs, std::uintptr_t rhs,
                                   bool aborting, const char* funcName) {
    GuestShiftOutOfBoundsData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto lhsType = ParseType(desc.lhsType, funcName);
    const auto rhsType = ParseType(desc.rhsType, funcName);
    const unsigned lhsBitWidth = lhsType.IntegerBitWidth();
    std::string msg;
    std::int64_t rhsSigned = 0;
    std::uint64_t rhsUnsigned = 0;
    std::int64_t lhsSigned = 0;
    const bool rhsIsNegative = rhsType.IsSignedInteger() && ExtractSignedInt(rhsType, rhs, rhsSigned) && rhsSigned < 0;
    const bool hasRhsUnsigned = ExtractUnsignedInt(rhsType, rhs, rhsUnsigned);
    if (rhsIsNegative) {
        msg = "shift exponent " + std::to_string(rhsSigned) + " is negative";
    } else if (!hasRhsUnsigned || rhsUnsigned >= lhsBitWidth) {
        msg = "shift exponent " + FormatValue(rhsType, rhs, funcName) + " is too large for " +
              std::to_string(lhsBitWidth) + "-bit type '" + lhsType.name + "'";
    } else if (lhsType.IsSignedInteger() && ExtractSignedInt(lhsType, lhs, lhsSigned) && lhsSigned < 0) {
        msg = "left shift of negative value " + std::to_string(lhsSigned);
    } else {
        msg = "left shift of " + FormatValue(lhsType, lhs, funcName) + " by " +
              FormatValue(rhsType, rhs, funcName) + " places cannot be represented in type '" +
              lhsType.name + "'";
    }
    RecordReport(loc, "shift-out-of-bounds", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleOutOfBounds(void* data, std::uintptr_t index, bool aborting, const char* funcName) {
    GuestOutOfBoundsData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto arrayType = ParseType(desc.arrayType, funcName);
    const auto indexType = ParseType(desc.indexType, funcName);
    const std::string msg = "index " + FormatValue(indexType, index, funcName) +
                            " out of bounds for type '" + arrayType.name + "'";
    RecordReport(loc, "array-bounds", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandlePointerOverflow(void* data, std::uintptr_t base, std::uintptr_t result,
                                  bool aborting, const char* funcName) {
    GuestPointerOverflowData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    std::string msg;
    if (base == 0 && result == 0) {
        msg = "applying zero offset to null pointer";
    } else if (base == 0) {
        msg = "applying non-zero offset " + FormatHex(result) + " to null pointer";
    } else if (result == 0) {
        msg = "applying non-zero offset to non-null pointer " + FormatHex(base) + " produced null pointer";
    } else {
        msg = "pointer index expression with base " + FormatHex(base) + " overflowed to " + FormatHex(result);
    }
    RecordReport(loc, "pointer-overflow", msg, base);
    FinishHandler(aborting, funcName);
}

inline void HandleFloatCastOverflow(void* data, std::uintptr_t from, bool aborting, const char* funcName) {
    GuestFloatCastOverflowData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto fromType = ParseType(desc.fromType, funcName);
    const auto toType = ParseType(desc.toType, funcName);
    const std::string msg = FormatValue(fromType, from, funcName) +
                            " is outside the range of representable values of type '" + toType.name + "'";
    RecordReport(loc, "float-cast-overflow", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleImplicitConversion(void* data, std::uintptr_t src, std::uintptr_t dst,
                                     bool aborting, const char* funcName) {
    GuestImplicitConversionData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto fromType = ParseType(desc.fromType, funcName);
    const auto toType = ParseType(desc.toType, funcName);
    std::string kind = "implicit-conversion";
    switch (desc.kind) {
        case 0: kind = "implicit-integer-truncation"; break;
        case 1: kind = "implicit-unsigned-integer-truncation"; break;
        case 2: kind = "implicit-signed-integer-truncation"; break;
        case 3: kind = "implicit-integer-sign-change"; break;
        case 4: kind = "implicit-signed-integer-truncation-or-sign-change"; break;
        default: break;
    }
    const std::string msg = "implicit conversion from type '" + fromType.name + "' of value " +
                            FormatValue(fromType, src, funcName) + " to type '" + toType.name +
                            "' changed the value to " + FormatValue(toType, dst, funcName);
    RecordReport(loc, kind, msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleLoadInvalidValue(void* data, std::uintptr_t val, bool aborting, const char* funcName) {
    GuestInvalidValueData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const bool isBool = (type.name == "bool" || type.name == "_Bool" ||
                         type.name == "'bool'" || type.name == "'_Bool'");
    const std::string kind = isBool ? "invalid-bool-load" : "invalid-enum-load";
    const std::string msg = "load of value " + FormatValue(type, val, funcName) +
                            ", which is not a valid value for type '" + type.name + "'";
    RecordReport(loc, kind, msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleInvalidBuiltin(void* data, bool aborting, const char* funcName) {
    GuestInvalidBuiltinData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const std::string builtin = (desc.kind == 1) ? "clz()" : "ctz()";
    const std::string msg = "passing zero to " + builtin + ", which is not a valid argument";
    RecordReport(loc, "invalid-builtin-use", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleUnreachable(void* data, const char* kind, const char* msg, const char* funcName) {
    GuestUnreachableData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    RecordReport(loc, kind, msg, 0);
    GuestFault_nid_no_patch(funcName);
}

inline void HandleVlaBoundNotPositive(void* data, std::uintptr_t bound, bool aborting, const char* funcName) {
    GuestVlaBoundData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const std::string msg = "variable length array bound evaluates to non-positive value " +
                            FormatValue(type, bound, funcName);
    RecordReport(loc, "non-positive-vla-bound-value", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleTypeMismatchCommon(const ParsedLocation& loc, const ParsedType& type,
                                     std::uintptr_t alignment, std::uint8_t checkKind,
                                     std::uintptr_t pointer, bool aborting, const char* funcName) {
    const std::string kindStr = TypeCheckKindName(checkKind);
    std::string issueKind;
    std::string msg;
    if (pointer == 0) {
        issueKind = "null-pointer-dereference";
        msg = kindStr + " null pointer of type '" + type.name + "'";
    } else if (alignment != 0 && (pointer & (alignment - 1)) != 0) {
        issueKind = "misaligned-pointer-use";
        msg = kindStr + " misaligned address " + FormatHex(pointer) + " for type '" + type.name +
              "', which requires " + std::to_string(alignment) + " byte alignment";
    } else {
        issueKind = "insufficient-object-size";
        msg = kindStr + " address " + FormatHex(pointer) + " with insufficient space for an object of type '" +
              type.name + "'";
    }
    RecordReport(loc, issueKind, msg, pointer);
    FinishHandler(aborting, funcName);
}

inline void HandleTypeMismatch(void* data, std::uintptr_t pointer, bool aborting, const char* funcName) {
    GuestTypeMismatchData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    HandleTypeMismatchCommon(loc, type, desc.alignment, desc.typeCheckKind, pointer, aborting, funcName);
}

inline void HandleTypeMismatchV1(void* data, std::uintptr_t pointer, bool aborting, const char* funcName) {
    GuestTypeMismatchDataV1 desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const std::uintptr_t alignment = desc.logAlignment < 64 ? (std::uintptr_t{1} << desc.logAlignment) : 0;
    HandleTypeMismatchCommon(loc, type, alignment, desc.typeCheckKind, pointer, aborting, funcName);
}

inline void HandleAlignmentAssumption(void* data, std::uintptr_t pointer, std::uintptr_t alignment,
                                      std::uintptr_t offset, bool aborting, const char* funcName) {
    GuestAlignmentAssumptionData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    std::string msg = "assumption of " + std::to_string(alignment) + " byte alignment";
    if (offset != 0) msg += " (with offset of " + std::to_string(offset) + " byte)";
    msg += " for pointer of type '" + type.name + "' failed";
    RecordReport(loc, "alignment-assumption", msg, pointer);
    FinishHandler(aborting, funcName);
}

inline void HandleNonNullArg(void* data, bool aborting, const char* funcName) {
    GuestNonNullArgData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const std::string msg = "null pointer passed as argument " + std::to_string(desc.argIndex) +
                            ", which is declared to never be null";
    RecordReport(loc, "invalid-null-argument", msg, 0);
    FinishHandler(aborting, funcName);
}

inline void HandleNonNullReturn(void* data, bool aborting, const char* funcName) {
    GuestNonNullReturnData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    RecordReport(loc, "invalid-null-return-value",
                 "null pointer returned from function declared to never return null", 0);
    FinishHandler(aborting, funcName);
}

inline void HandleNonNullReturnV1(void* data, void* locPtr, bool aborting, const char* funcName) {
    GuestNonNullReturnDataV1 desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    GuestSourceLocation returnLoc{};
    ReadGuestStructOrFault(returnLoc, locPtr, funcName);
    const auto loc = ParseLocation(returnLoc, funcName);
    RecordReport(loc, "invalid-null-return-value",
                 "null pointer returned from function declared to never return null", 0);
    FinishHandler(aborting, funcName);
}

inline bool TryReadGuestTypeInfoName(std::uintptr_t typeInfoAddr, std::string& outName) {
    if (typeInfoAddr == 0) return false;
    GuestItaniumTypeInfo info{};
    if (!GuestCopyIn_nid_no_patch(&info, reinterpret_cast<const void*>(typeInfoAddr), sizeof(info))) {
        return false;
    }
    if (info.name == nullptr) return false;
    std::string name;
    if (CopyGuestString_nid_no_patch(info.name, 512, name) != 0) return false;
    if (name.empty()) return false;
    outName = std::move(name);
    return true;
}

inline bool TypeInfoMatches(std::uintptr_t lhsTypeInfo, std::uintptr_t rhsTypeInfo) {
    if (lhsTypeInfo == 0 || rhsTypeInfo == 0) return false;
    if (lhsTypeInfo == rhsTypeInfo) return true;
    std::string lhsName;
    std::string rhsName;
    if (!TryReadGuestTypeInfoName(lhsTypeInfo, lhsName)) return false;
    if (!TryReadGuestTypeInfoName(rhsTypeInfo, rhsName)) return false;
    if (lhsName[0] == '*' || rhsName[0] == '*') return false;
    return lhsName == rhsName;
}

inline bool TryReadVtablePrefix(std::uintptr_t vptr, GuestVtablePrefix& outPrefix) {
    if (vptr < 2 * sizeof(std::uintptr_t)) return false;
    const std::uintptr_t prefixAddr = vptr - 2 * sizeof(std::uintptr_t);
    return GuestCopyIn_nid_no_patch(&outPrefix, reinterpret_cast<const void*>(prefixAddr), sizeof(outPrefix));
}

inline bool IsSiClassTypeInfo(std::uintptr_t typeInfoVptr) {
    GuestVtablePrefix metaPrefix{};
    if (!TryReadVtablePrefix(typeInfoVptr, metaPrefix)) return false;
    std::string metaName;
    if (!TryReadGuestTypeInfoName(metaPrefix.typeInfo, metaName)) return false;
    return metaName == "N10__cxxabiv120__si_class_type_infoE";
}

inline bool DynamicTypeMatchesOrDerivesFrom(std::uintptr_t dynamicTypeInfo, std::uintptr_t expectedTypeInfo) {
    if (dynamicTypeInfo == 0 || expectedTypeInfo == 0) return false;
    std::uintptr_t current = dynamicTypeInfo;
    for (unsigned depth = 0; depth < 64 && current != 0; ++depth) {
        if (TypeInfoMatches(current, expectedTypeInfo)) return true;
        GuestItaniumTypeInfo info{};
        if (!GuestCopyIn_nid_no_patch(&info, reinterpret_cast<const void*>(current), sizeof(info))) {
            return false;
        }
        if (!IsSiClassTypeInfo(info.vptr)) return false;
        GuestSiClassTypeInfo siInfo{};
        if (!GuestCopyIn_nid_no_patch(&siInfo, reinterpret_cast<const void*>(current), sizeof(siInfo))) {
            return false;
        }
        if (siInfo.baseType == current) return false;
        current = siInfo.baseType;
    }
    return false;
}

inline void HandleFunctionTypeMismatch(void* data, std::uintptr_t function, bool aborting, const char* funcName) {
    GuestFunctionTypeMismatchData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const std::string msg = "call to function " + FormatHex(function) +
                            " through pointer to incorrect function type '" + type.name + "'";
    RecordReport(loc, "function-type-mismatch", msg, function);
    FinishHandler(aborting, funcName);
}

inline void HandleFunctionTypeMismatchV1(void* data, std::uintptr_t function,
                                         std::uintptr_t calleeRtti, std::uintptr_t fnRtti,
                                         bool aborting, const char* funcName) {
    if (TypeInfoMatches(calleeRtti, fnRtti)) return;
    HandleFunctionTypeMismatch(data, function, aborting, funcName);
}

inline void HandleDynamicTypeCacheMiss(void* data, std::uintptr_t pointer, std::uintptr_t hash,
                                       bool aborting, const char* funcName) {
    (void)hash;
    GuestDynamicTypeCacheMissData desc{};
    ReadGuestStructOrFault(desc, data, funcName);
    if (pointer != 0 && desc.typeInfo != nullptr) {
        std::uintptr_t vptr = 0;
        if (GuestCopyIn_nid_no_patch(&vptr, reinterpret_cast<const void*>(pointer), sizeof(vptr))) {
            GuestVtablePrefix prefix{};
            if (TryReadVtablePrefix(vptr, prefix) &&
                prefix.offsetToTop <= 0 &&
                DynamicTypeMatchesOrDerivesFrom(prefix.typeInfo, reinterpret_cast<std::uintptr_t>(desc.typeInfo))) {
                return;
            }
        }
    }
    const auto loc = ParseLocation(desc.loc, funcName);
    const auto type = ParseType(desc.type, funcName);
    const std::string msg = std::string(TypeCheckKindName(desc.typeCheckKind)) + " address " +
                            FormatHex(pointer) + " which does not point to an object of type '" + type.name + "'";
    RecordReport(loc, "dynamic-type-mismatch", msg, pointer);
    FinishHandler(aborting, funcName);
}

}
