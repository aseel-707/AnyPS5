#include "prx/libSceLibcInternal/include/ScanfHelpers.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

constexpr int kWidthExhausted = -2;
constexpr int kGuestErange = 34;
constexpr std::size_t kMaxFloatSigDigits = 16500;
constexpr std::size_t kMaxNanPayloadChars = 64;
constexpr std::int64_t kMaxExpClamp = 1000000;
constexpr std::int64_t kMaxParsedExp = 1000000000000LL;

struct ScanContext {
    DinkumScanfState& state;
    std::int64_t nchar;
};

int ClampInt(std::int64_t value) {
    if (value > std::numeric_limits<int>::max()) {
        return std::numeric_limits<int>::max();
    }
    if (value < std::numeric_limits<int>::min()) {
        return std::numeric_limits<int>::min();
    }
    return static_cast<int>(value);
}

template <typename TValue>
TValue ReadGuest(const void* source, const char* func) {
    if (source == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null guest pointer");
    }
    const int savedErrno = errno;
    TValue value{};
    const bool ok = GuestCopyIn_nid_no_patch(&value, source, sizeof(TValue));
    errno = savedErrno;
    if (!ok) {
        throw std::invalid_argument(std::string(func) + ": unreadable guest pointer");
    }
    return value;
}

template <typename TValue>
void WriteGuest(void* destination, const TValue& value, const char* func) {
    if (destination == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null guest pointer");
    }
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, &value, sizeof(TValue));
    errno = savedErrno;
    if (!ok) {
        throw std::invalid_argument(std::string(func) + ": unwritable guest pointer");
    }
}

void RequireWritableGuest(void* destination, std::size_t bytes, const char* func) {
    if (destination == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null guest pointer");
    }
    const int savedErrno = errno;
    const bool ok = GuestWritable_nid_no_patch(destination, bytes);
    errno = savedErrno;
    if (!ok) {
        throw std::invalid_argument(std::string(func) + ": unwritable guest pointer");
    }
}

char ReadGuestChar(const char* source, const char* func) {
    return ReadGuest<char>(source, func);
}

const char* AdvanceGuestConstChar(const char* ptr, std::size_t offset, const char* func) {
    if (ptr == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null format pointer");
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    if (std::numeric_limits<std::uintptr_t>::max() - addr < offset) {
        throw std::invalid_argument(std::string(func) + ": guest pointer overflow");
    }
    return ptr + offset;
}

template <typename TValue>
TValue* AdvanceGuestWritable(TValue* ptr, std::size_t count, const char* func) {
    if (ptr == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null destination pointer");
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    if (count > (std::numeric_limits<std::uintptr_t>::max() - addr) / sizeof(TValue)) {
        throw std::invalid_argument(std::string(func) + ": guest pointer overflow");
    }
    return ptr + count;
}

std::uint64_t PopGuestVaUint64(VaList& va, const char* func) {
    if (va.gp_offset <= 40U) {
        if (va.reg_save_area == nullptr) {
            throw std::invalid_argument(std::string(func) + ": null va_list reg_save_area");
        }
        const auto base = reinterpret_cast<std::uintptr_t>(va.reg_save_area);
        if (std::numeric_limits<std::uintptr_t>::max() - base < static_cast<std::uintptr_t>(va.gp_offset) + 8U) {
            throw std::invalid_argument(std::string(func) + ": va_list reg_save_area overflow");
        }
        const auto* slot = static_cast<const char*>(va.reg_save_area) + va.gp_offset;
        const auto value = ReadGuest<std::uint64_t>(slot, func);
        va.gp_offset += 8U;
        return value;
    }
    if (va.overflow_arg_area == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null va_list overflow_arg_area");
    }
    const auto base = reinterpret_cast<std::uintptr_t>(va.overflow_arg_area);
    if (std::numeric_limits<std::uintptr_t>::max() - base < 8U) {
        throw std::invalid_argument(std::string(func) + ": va_list overflow_arg_area overflow");
    }
    const auto value = ReadGuest<std::uint64_t>(va.overflow_arg_area, func);
    va.overflow_arg_area = static_cast<char*>(va.overflow_arg_area) + 8;
    return value;
}

void* PopGuestVaPointer(VaList& va, const char* func) {
    const auto raw = PopGuestVaUint64(va, func);
    auto* ptr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(raw));
    if (ptr == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null destination pointer");
    }
    return ptr;
}

bool IsAsciiSpace(int ch) {
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

bool IsAsciiAlnum(int ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

int ToLowerAscii(int ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return ch + ('a' - 'A');
    }
    return ch;
}

int DigitValue(int ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

bool IsDigitInBase(int ch, int base) {
    const int digit = DigitValue(ch);
    return digit >= 0 && digit < base;
}

std::int64_t ClampExp(std::int64_t value) {
    if (value > kMaxExpClamp) return kMaxExpClamp;
    if (value < -kMaxExpClamp) return -kMaxExpClamp;
    return value;
}

int GetChar(ScanContext& ctx, const char* func) {
    if (ctx.state.pfn == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null callback");
    }
    if (ctx.nchar < std::numeric_limits<std::int64_t>::max()) {
        ++ctx.nchar;
    }
    return ctx.state.pfn(ctx.state.arg, 0, 1);
}

void UngetChar(ScanContext& ctx, int ch, const char* func) {
    if (ctx.state.pfn == nullptr) {
        throw std::invalid_argument(std::string(func) + ": null callback");
    }
    if (ctx.nchar > std::numeric_limits<std::int64_t>::min()) {
        --ctx.nchar;
    }
    ctx.state.pfn(ctx.state.arg, ch, 0);
}

int GetNChar(ScanContext& ctx, const char* func) {
    if (ctx.state.nget > 0) {
        --ctx.state.nget;
        return GetChar(ctx, func);
    }
    if (ctx.state.nget > std::numeric_limits<int>::min()) {
        --ctx.state.nget;
    }
    return kWidthExhausted;
}

void UngetNChar(ScanContext& ctx, int ch, const char* func) {
    if (ch != kWidthExhausted) {
        UngetChar(ctx, ch, func);
    }
    if (ctx.state.nget < std::numeric_limits<int>::max()) {
        ++ctx.state.nget;
    }
}

void WriteSignedByQual(VaList& va, char qual, std::int64_t value, const char* func) {
    void* dest = PopGuestVaPointer(va, func);
    switch (qual) {
    case 'b':
        WriteGuest(dest, static_cast<std::int8_t>(value), func);
        break;
    case 'h':
        WriteGuest(dest, static_cast<std::int16_t>(value), func);
        break;
    case 'l':
    case 'q':
    case 'j':
    case 'z':
    case 't':
        WriteGuest(dest, static_cast<std::int64_t>(value), func);
        break;
    default:
        WriteGuest(dest, static_cast<std::int32_t>(value), func);
        break;
    }
}

void WriteUnsignedByQual(VaList& va, char qual, std::uint64_t value, const char* func) {
    void* dest = PopGuestVaPointer(va, func);
    switch (qual) {
    case 'b':
        WriteGuest(dest, static_cast<std::uint8_t>(value), func);
        break;
    case 'h':
        WriteGuest(dest, static_cast<std::uint16_t>(value), func);
        break;
    case 'l':
    case 'q':
    case 'j':
    case 'z':
    case 't':
        WriteGuest(dest, static_cast<std::uint64_t>(value), func);
        break;
    default:
        WriteGuest(dest, static_cast<std::uint32_t>(value), func);
        break;
    }
}

int StoreFloatFromToken(DinkumScanfState& state, const std::string& token, const char* func) {
    if (state.noconv == '\0') {
        void* dest = PopGuestVaPointer(state.va, func);
        if (state.qual == 'l') {
            const double value = strtod_nid_no_patch(token.c_str(), nullptr);
            WriteGuest(dest, value, func);
        } else if (state.qual == 'L') {
            const long double value = strtold_nid_postfix(token.c_str(), nullptr);
            WriteGuest(dest, value, func);
        } else {
            const float value = strtof_nid_no_patch(token.c_str(), nullptr);
            WriteGuest(dest, value, func);
        }
        state.stored = 1;
    }
    return 1;
}

int GetIntImpl(ScanContext& ctx, const char* func) {
    DinkumScanfState& state = ctx.state;
    const char conv = ReadGuestChar(state.s, func);
    int base = -1;
    switch (conv) {
    case 'd':
    case 'u':
        base = 10;
        break;
    case 'i':
        base = 0;
        break;
    case 'o':
        base = 8;
        break;
    case 'x':
    case 'X':
    case 'p':
        base = 16;
        break;
    default:
        return 0;
    }

    const bool isSigned = (conv == 'd' || conv == 'i');
    const bool isPointer = (conv == 'p');

    int ch = GetNChar(ctx, func);
    if (ch < 0) {
        UngetNChar(ctx, ch, func);
        return (ch == EOF) ? EOF : 0;
    }

    bool negative = false;
    bool consumedAny = false;
    if (ch == '+' || ch == '-') {
        negative = (ch == '-');
        consumedAny = true;
        ch = GetNChar(ctx, func);
    }

    bool seen = false;
    std::uint64_t value = 0;
    bool overflow = false;

    if (ch == '0') {
        seen = true;
        consumedAny = true;
        ch = GetNChar(ctx, func);
        if ((ch == 'x' || ch == 'X') && (base == 0 || base == 16)) {
            base = 16;
            seen = false;
            ch = GetNChar(ctx, func);
        } else if (base == 0) {
            base = 8;
        }
    }

    if (base == 0) {
        base = 10;
    }

    while (ch >= 0) {
        const int digit = DigitValue(ch);
        if (digit < 0 || digit >= base) {
            break;
        }
        seen = true;
        consumedAny = true;
        if (!overflow) {
            const auto ubase = static_cast<std::uint64_t>(base);
            const auto udigit = static_cast<std::uint64_t>(digit);
            if (value > (std::numeric_limits<std::uint64_t>::max() - udigit) / ubase) {
                overflow = true;
            } else {
                value = value * ubase + udigit;
            }
        }
        ch = GetNChar(ctx, func);
    }

    UngetNChar(ctx, ch, func);
    if (!seen) {
        return (ch == EOF && !consumedAny) ? EOF : 0;
    }

    if (state.noconv == '\0') {
        if (isPointer) {
            std::uint64_t result = 0;
            if (overflow) {
                result = std::numeric_limits<std::uint64_t>::max();
                *__error_nid_postfix() = kGuestErange;
            } else {
                result = negative ? (0ULL - value) : value;
            }
            void* dest = PopGuestVaPointer(state.va, func);
            WriteGuest(dest, reinterpret_cast<void*>(static_cast<std::uintptr_t>(result)), func);
        } else if (isSigned) {
            constexpr std::uint64_t maxPos = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
            constexpr std::uint64_t maxNeg = maxPos + 1ULL;
            std::int64_t result = 0;
            if (overflow || (!negative && value > maxPos) || (negative && value > maxNeg)) {
                result = negative ? std::numeric_limits<std::int64_t>::min() : std::numeric_limits<std::int64_t>::max();
                *__error_nid_postfix() = kGuestErange;
            } else if (negative) {
                result = (value == maxNeg) ? std::numeric_limits<std::int64_t>::min() : -static_cast<std::int64_t>(value);
            } else {
                result = static_cast<std::int64_t>(value);
            }
            WriteSignedByQual(state.va, state.qual, result, func);
        } else {
            std::uint64_t result = 0;
            if (overflow) {
                result = std::numeric_limits<std::uint64_t>::max();
                *__error_nid_postfix() = kGuestErange;
            } else {
                result = negative ? (0ULL - value) : value;
            }
            WriteUnsignedByQual(state.va, state.qual, result, func);
        }
        state.stored = 1;
    }

    return 1;
}

int GetFloatImpl(ScanContext& ctx, const char* func) {
    DinkumScanfState& state = ctx.state;
    int ch = GetNChar(ctx, func);
    if (ch < 0) {
        UngetNChar(ctx, ch, func);
        return (ch == EOF) ? EOF : 0;
    }

    bool negative = false;
    bool consumedAny = false;
    if (ch == '+' || ch == '-') {
        negative = (ch == '-');
        consumedAny = true;
        ch = GetNChar(ctx, func);
    }

    if (ToLowerAscii(ch) == 'i') {
        ch = GetNChar(ctx, func);
        if (ToLowerAscii(ch) != 'n') {
            UngetNChar(ctx, ch, func);
            return 0;
        }
        ch = GetNChar(ctx, func);
        if (ToLowerAscii(ch) != 'f') {
            UngetNChar(ctx, ch, func);
            return 0;
        }
        ch = GetNChar(ctx, func);
        if (ToLowerAscii(ch) == 'i') {
            const char tail[] = "nity";
            for (int i = 0; i < 4; ++i) {
                ch = GetNChar(ctx, func);
                if (ToLowerAscii(ch) != tail[i]) {
                    UngetNChar(ctx, ch, func);
                    return 0;
                }
            }
        } else {
            UngetNChar(ctx, ch, func);
        }
        return StoreFloatFromToken(state, negative ? "-inf" : "inf", func);
    }

    if (ToLowerAscii(ch) == 'n') {
        ch = GetNChar(ctx, func);
        if (ToLowerAscii(ch) != 'a') {
            UngetNChar(ctx, ch, func);
            return 0;
        }
        ch = GetNChar(ctx, func);
        if (ToLowerAscii(ch) != 'n') {
            UngetNChar(ctx, ch, func);
            return 0;
        }
        std::string token = negative ? "-nan" : "nan";
        ch = GetNChar(ctx, func);
        if (ch == '(') {
            token.push_back('(');
            std::size_t payloadStored = 0;
            ch = GetNChar(ctx, func);
            while (ch >= 0 && (IsAsciiAlnum(ch) || ch == '_')) {
                if (payloadStored < kMaxNanPayloadChars) {
                    token.push_back(static_cast<char>(ch));
                    ++payloadStored;
                }
                ch = GetNChar(ctx, func);
            }
            if (ch != ')') {
                UngetNChar(ctx, ch, func);
                return 0;
            }
            token.push_back(')');
        } else {
            UngetNChar(ctx, ch, func);
        }
        return StoreFloatFromToken(state, token, func);
    }

    bool isHex = false;
    bool seenDigit = false;
    bool seenNonZero = false;
    bool stickyNonZero = false;
    std::int64_t extraExp = 0;
    std::string digits;

    if (ch == '0') {
        seenDigit = true;
        consumedAny = true;
        ch = GetNChar(ctx, func);
        if (ch == 'x' || ch == 'X') {
            isHex = true;
            seenDigit = false;
            ch = GetNChar(ctx, func);
        }
    }

    const int base = isHex ? 16 : 10;
    const int expPerDigit = isHex ? 4 : 1;

    while (ch >= 0 && IsDigitInBase(ch, base)) {
        seenDigit = true;
        consumedAny = true;
        if (!seenNonZero) {
            if (ch != '0') {
                seenNonZero = true;
                digits.push_back(static_cast<char>(ch));
            }
        } else if (digits.size() < kMaxFloatSigDigits) {
            digits.push_back(static_cast<char>(ch));
        } else {
            if (ch != '0') {
                stickyNonZero = true;
            }
            extraExp += expPerDigit;
        }
        ch = GetNChar(ctx, func);
    }

    if (ch == '.') {
        consumedAny = true;
        ch = GetNChar(ctx, func);
        while (ch >= 0 && IsDigitInBase(ch, base)) {
            seenDigit = true;
            if (!seenNonZero) {
                if (ch != '0') {
                    seenNonZero = true;
                    digits.push_back(static_cast<char>(ch));
                }
                extraExp -= expPerDigit;
            } else if (digits.size() < kMaxFloatSigDigits) {
                digits.push_back(static_cast<char>(ch));
                extraExp -= expPerDigit;
            } else if (ch != '0') {
                stickyNonZero = true;
            }
            ch = GetNChar(ctx, func);
        }
    }

    if (!seenDigit) {
        UngetNChar(ctx, ch, func);
        return (ch == EOF && !consumedAny) ? EOF : 0;
    }

    std::int64_t parsedExp = 0;
    if ((isHex && (ch == 'p' || ch == 'P')) || (!isHex && (ch == 'e' || ch == 'E'))) {
        ch = GetNChar(ctx, func);
        bool expNeg = false;
        if (ch == '+' || ch == '-') {
            expNeg = (ch == '-');
            ch = GetNChar(ctx, func);
        }
        bool seenExpDigit = false;
        std::int64_t expMag = 0;
        while (ch >= 0 && ch >= '0' && ch <= '9') {
            seenExpDigit = true;
            if (expMag < kMaxParsedExp) {
                expMag = expMag * 10 + (ch - '0');
                if (expMag > kMaxParsedExp) {
                    expMag = kMaxParsedExp;
                }
            }
            ch = GetNChar(ctx, func);
        }
        if (!seenExpDigit) {
            UngetNChar(ctx, ch, func);
            return 0;
        }
        parsedExp = expNeg ? -expMag : expMag;
    }

    UngetNChar(ctx, ch, func);

    std::string token;
    if (negative) {
        token.push_back('-');
    }
    if (!seenNonZero) {
        token.append(isHex ? "0x0p0" : "0.0");
    } else {
        if (stickyNonZero) {
            digits.push_back('1');
            extraExp -= expPerDigit;
        }
        const std::int64_t totalExp = ClampExp(parsedExp + extraExp);
        if (isHex) {
            token.append("0x");
        }
        token.append(digits);
        token.push_back(isHex ? 'p' : 'e');
        token.append(std::to_string(totalExp));
    }

    return StoreFloatFromToken(state, token, func);
}

bool BuildScanset(DinkumScanfState& state, std::array<bool, 256>& table, bool& negated, const char* func) {
    table.fill(false);
    negated = false;

    const char open = ReadGuestChar(state.s, func);
    if (open != '[') {
        return false;
    }
    const char* cursor = AdvanceGuestConstChar(state.s, 1, func);
    char ch = ReadGuestChar(cursor, func);
    if (ch == '^') {
        negated = true;
        cursor = AdvanceGuestConstChar(cursor, 1, func);
        ch = ReadGuestChar(cursor, func);
    }
    if (ch == ']') {
        table[static_cast<unsigned char>(']')] = true;
        cursor = AdvanceGuestConstChar(cursor, 1, func);
        ch = ReadGuestChar(cursor, func);
    }

    while (ch != '\0' && ch != ']') {
        const auto first = static_cast<unsigned char>(ch);
        const char* nextPtr = AdvanceGuestConstChar(cursor, 1, func);
        const char nextCh = ReadGuestChar(nextPtr, func);
        if (nextCh == '-') {
            const char* endPtr = AdvanceGuestConstChar(nextPtr, 1, func);
            const char endCh = ReadGuestChar(endPtr, func);
            if (endCh != '\0' && endCh != ']') {
                const auto last = static_cast<unsigned char>(endCh);
                for (unsigned int code = first; code <= last; ++code) {
                    table[code] = true;
                }
                cursor = AdvanceGuestConstChar(endPtr, 1, func);
                ch = ReadGuestChar(cursor, func);
                continue;
            }
        }
        table[first] = true;
        cursor = nextPtr;
        ch = nextCh;
    }

    if (ch != ']') {
        return false;
    }
    state.s = cursor;
    return true;
}

int GetStrImpl(ScanContext& ctx, int mode, const char* func) {
    DinkumScanfState& state = ctx.state;
    std::array<bool, 256> scanset{};
    bool negated = false;
    if (mode < 0) {
        if (!BuildScanset(state, scanset, negated, func)) {
            return 0;
        }
    }

    if (mode == 0 && state.width <= 0) {
        state.nget = 1;
    }

    const bool wide = (state.qual == 'l');
    const bool suppress = (state.noconv != '\0');
    void* destBase = nullptr;
    std::size_t capacity = std::numeric_limits<std::size_t>::max();
    if (!suppress) {
        destBase = PopGuestVaPointer(state.va, func);
        if (state.secure != '\0') {
            capacity = static_cast<std::size_t>(PopGuestVaUint64(state.va, func));
            state.prec = capacity;
        }
    }

    std::size_t count = 0;
    bool overflowCapacity = false;
    int ch = 0;

    for (;;) {
        ch = GetNChar(ctx, func);
        if (ch < 0) {
            break;
        }
        if (mode > 0 && IsAsciiSpace(ch)) {
            break;
        }
        if (mode < 0) {
            const bool member = scanset[static_cast<unsigned char>(ch)] != negated;
            if (!member) {
                break;
            }
        }

        if (!suppress) {
            const std::size_t needed = (mode == 0) ? (count + 1) : (count + 2);
            if (needed > capacity) {
                overflowCapacity = true;
                break;
            }
            if (wide) {
                auto* outPtr = AdvanceGuestWritable(static_cast<std::uint16_t*>(destBase), count, func);
                WriteGuest(outPtr, static_cast<std::uint16_t>(static_cast<unsigned char>(ch)), func);
            } else {
                auto* outPtr = AdvanceGuestWritable(static_cast<char*>(destBase), count, func);
                WriteGuest(outPtr, static_cast<char>(ch), func);
            }
        }
        ++count;
    }

    UngetNChar(ctx, ch, func);

    if (overflowCapacity) {
        if (!suppress && capacity > 0 && mode != 0) {
            if (wide) {
                WriteGuest(destBase, std::uint16_t{0}, func);
            } else {
                WriteGuest(destBase, '\0', func);
            }
        }
        return 0;
    }

    if (count == 0) {
        return (ch == EOF) ? EOF : 0;
    }

    if (!suppress) {
        if (mode != 0) {
            if (wide) {
                auto* termPtr = AdvanceGuestWritable(static_cast<std::uint16_t*>(destBase), count, func);
                WriteGuest(termPtr, std::uint16_t{0}, func);
            } else {
                auto* termPtr = AdvanceGuestWritable(static_cast<char*>(destBase), count, func);
                WriteGuest(termPtr, '\0', func);
            }
        }
        state.stored = 1;
    }
    return 1;
}

int GetFldImpl(ScanContext& ctx, const char* func) {
    DinkumScanfState& state = ctx.state;
    char ch = ReadGuestChar(state.s, func);
    if (ch == '*') {
        state.noconv = '*';
        state.s = AdvanceGuestConstChar(state.s, 1, func);
        ch = ReadGuestChar(state.s, func);
    } else {
        state.noconv = '\0';
    }

    state.width = 0;
    while (ch >= '0' && ch <= '9') {
        const int digit = ch - '0';
        if (state.width > (std::numeric_limits<int>::max() - digit) / 10) {
            state.width = std::numeric_limits<int>::max();
        } else {
            state.width = state.width * 10 + digit;
        }
        state.s = AdvanceGuestConstChar(state.s, 1, func);
        ch = ReadGuestChar(state.s, func);
    }
    state.nget = (state.width > 0) ? state.width : std::numeric_limits<int>::max();

    if (ch == 'h' || ch == 'l' || ch == 'j' || ch == 'z' || ch == 't' || ch == 'L') {
        state.qual = ch;
        state.s = AdvanceGuestConstChar(state.s, 1, func);
        ch = ReadGuestChar(state.s, func);
        if (state.qual == 'h' && ch == 'h') {
            state.qual = 'b';
            state.s = AdvanceGuestConstChar(state.s, 1, func);
            ch = ReadGuestChar(state.s, func);
        } else if (state.qual == 'l' && ch == 'l') {
            state.qual = 'q';
            state.s = AdvanceGuestConstChar(state.s, 1, func);
            ch = ReadGuestChar(state.s, func);
        }
    } else {
        state.qual = '\0';
    }

    if (ch != '\0' && ch != 'c' && ch != 'n' && ch != '[') {
        int inputCh = GetChar(ctx, func);
        while (inputCh >= 0 && IsAsciiSpace(inputCh)) {
            inputCh = GetChar(ctx, func);
        }
        UngetChar(ctx, inputCh, func);
    }

    state.stored = 0;

    switch (ch) {
    case 'c':
        return GetStrImpl(ctx, 0, func);
    case 's':
        return GetStrImpl(ctx, 1, func);
    case '[':
        return GetStrImpl(ctx, -1, func);
    case 'd':
    case 'i':
    case 'o':
    case 'u':
    case 'x':
    case 'X':
    case 'p':
        return GetIntImpl(ctx, func);
    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
        return GetFloatImpl(ctx, func);
    case 'n':
        if (state.noconv == '\0') {
            WriteSignedByQual(state.va, state.qual, static_cast<std::int64_t>(ClampInt(ctx.nchar)), func);
        }
        return 1;
    case '%': {
        const int inputCh = GetChar(ctx, func);
        if (inputCh == '%') {
            return 1;
        }
        UngetChar(ctx, inputCh, func);
        return (inputCh < 0) ? EOF : 0;
    }
    default:
        return 0;
    }
}

template <typename TBody>
int RunWithGuestState(DinkumScanfState* guestState, const char* func, TBody&& body) {
    DinkumScanfState localState = ReadGuest<DinkumScanfState>(guestState, func);
    RequireWritableGuest(guestState, sizeof(DinkumScanfState), func);
    ScanContext ctx{localState, static_cast<std::int64_t>(localState.nchar)};
    const int result = body(ctx);
    localState.nchar = ClampInt(ctx.nchar);
    WriteGuest(guestState, localState, func);
    return result;
}

}

extern "C" {

int APS5_VABI _Getfld_nid_postfix(DinkumScanfState* state) {
    return RunWithGuestState(state, "_Getfld", [](ScanContext& ctx) {
        return GetFldImpl(ctx, "_Getfld");
    });
}

int APS5_VABI _Getfloat_nid_postfix(DinkumScanfState* state) {
    return RunWithGuestState(state, "_Getfloat", [](ScanContext& ctx) {
        return GetFloatImpl(ctx, "_Getfloat");
    });
}

int APS5_VABI _Getint_nid_postfix(DinkumScanfState* state) {
    return RunWithGuestState(state, "_Getint", [](ScanContext& ctx) {
        return GetIntImpl(ctx, "_Getint");
    });
}

int APS5_VABI _Getstr_nid_postfix(DinkumScanfState* state, int mode) {
    return RunWithGuestState(state, "_Getstr", [mode](ScanContext& ctx) {
        return GetStrImpl(ctx, mode, "_Getstr");
    });
}

}
