#include "prx/libSceLibcInternal/include/RuntimeInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestLongDouble.hpp"
#include "prx/libc/include/WindowsFormatting.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace {

constexpr unsigned short FlagSpace = 0x01;
constexpr unsigned short FlagPlus = 0x02;
constexpr unsigned short FlagMinus = 0x04;
constexpr unsigned short FlagHash = 0x08;
constexpr unsigned short FlagZero = 0x10;

constexpr std::size_t PadChunkSize = 32;
constexpr std::size_t ScratchBufferSize = 512;
constexpr int MaxGeneratedDigits = 64;

bool CheckedCopyIn(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    const int savedErrno = errno;
    const bool ok = GuestCopyIn_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

bool CheckedCopyOut(void* destination, const void* source, std::size_t bytes) {
    if (bytes == 0) return true;
    const int savedErrno = errno;
    const bool ok = GuestCopyOut_nid_no_patch(destination, source, bytes);
    errno = savedErrno;
    return ok;
}

DinkumPrintfState LoadState(const DinkumPrintfState* px, const char* caller) {
    DinkumPrintfState state{};
    if (!CheckedCopyIn(&state, px, sizeof(state))) {
        throw std::invalid_argument(std::string(caller) + ": unreadable printf state");
    }
    return state;
}

void StoreState(DinkumPrintfState* px, const DinkumPrintfState& state, const char* caller) {
    if (!CheckedCopyOut(px, &state, sizeof(state))) {
        throw std::invalid_argument(std::string(caller) + ": unwritable printf state");
    }
}

char LocaleDecimalPoint() {
    const auto* conv = localeconv_nid_postfix();
    if (conv == nullptr || conv->decimal_point == nullptr || conv->decimal_point[0] == '\0') {
        return '.';
    }
    return conv->decimal_point[0];
}

template <typename T>
T FetchVaArg(VaList& args, const char* caller) {
    const void* address = nullptr;
    if constexpr (std::is_same_v<T, double>) {
        if (args.fp_offset < 176) {
            address = static_cast<const char*>(args.reg_save_area) + args.fp_offset;
            args.fp_offset += 16;
        } else {
            address = args.overflow_arg_area;
            args.overflow_arg_area = static_cast<char*>(args.overflow_arg_area) + 8;
        }
    } else if constexpr (std::is_same_v<T, long double>) {
        const auto aligned = (reinterpret_cast<std::uintptr_t>(args.overflow_arg_area) + 15) & ~std::uintptr_t(15);
        address = reinterpret_cast<const void*>(aligned);
        args.overflow_arg_area = reinterpret_cast<void*>(aligned + 16);
    } else {
        static_assert(sizeof(T) <= 8);
        if (args.gp_offset < 48) {
            address = static_cast<const char*>(args.reg_save_area) + args.gp_offset;
            args.gp_offset += 8;
        } else {
            address = args.overflow_arg_area;
            args.overflow_arg_area = static_cast<char*>(args.overflow_arg_area) + 8;
        }
    }
    if constexpr (std::is_same_v<T, long double>) {
        unsigned char raw[16]{};
        if (!CheckedCopyIn(raw, address, sizeof(raw))) {
            throw std::invalid_argument(std::string(caller) + ": unreadable va_list long double");
        }
        return LibcDetail::GuestLongDoubleLoad(raw);
    } else {
        T value{};
        if (!CheckedCopyIn(&value, address, sizeof(value))) {
            throw std::invalid_argument(std::string(caller) + ": unreadable va_list argument");
        }
        return value;
    }
}

bool EmitBytes(DinkumPrintfState& state, const char* data, int count) {
    if (count <= 0) return true;
    if (state.nchar > INT_MAX - count) return false;
    state.arg = state.pfn(state.arg, data, static_cast<std::size_t>(count));
    if (state.arg == nullptr) return false;
    state.nchar += count;
    return true;
}

bool EmitGuestBytes(DinkumPrintfState& state, const char* guestData, int count, const char* caller) {
    if (count <= 0) return true;
    if (guestData == nullptr) {
        throw std::invalid_argument(std::string(caller) + ": null output segment");
    }
    std::array<char, 256> chunk{};
    int remaining = count;
    const char* cursor = guestData;
    while (remaining > 0) {
        const int piece = std::min<int>(remaining, static_cast<int>(chunk.size()));
        if (!CheckedCopyIn(chunk.data(), cursor, static_cast<std::size_t>(piece))) {
            throw std::invalid_argument(std::string(caller) + ": unreadable output segment");
        }
        if (!EmitBytes(state, chunk.data(), piece)) return false;
        cursor += piece;
        remaining -= piece;
    }
    return true;
}

bool EmitRepeated(DinkumPrintfState& state, char fill, int count) {
    if (count <= 0) return true;
    std::array<char, PadChunkSize> chunk{};
    chunk.fill(fill);
    int remaining = count;
    while (remaining > 0) {
        const int piece = std::min<int>(remaining, static_cast<int>(chunk.size()));
        if (!EmitBytes(state, chunk.data(), piece)) return false;
        remaining -= piece;
    }
    return true;
}

int ReadGuestStringLength(const char* guestStr, int maxLen, const char* caller) {
    int length = 0;
    while (maxLen < 0 || length < maxLen) {
        char ch = '\0';
        if (!CheckedCopyIn(&ch, guestStr + length, 1)) {
            throw std::invalid_argument(std::string(caller) + ": unreadable string argument");
        }
        if (ch == '\0') break;
        ++length;
        if (length == INT_MAX) break;
    }
    return length;
}

std::string ReadGuestFormatString(const char* fmt, const char* caller) {
    if (fmt == nullptr) {
        throw std::invalid_argument(std::string(caller) + ": null format string");
    }
    std::string result;
    std::size_t offset = 0;
    for (;;) {
        char ch = '\0';
        if (!CheckedCopyIn(&ch, fmt + offset, 1)) {
            throw std::invalid_argument(std::string(caller) + ": unreadable format string");
        }
        if (ch == '\0') break;
        result.push_back(ch);
        ++offset;
    }
    return result;
}

void AppendUtf8CodePoint(std::string& out, char32_t code) {
    if (code > 0x10ffff) code = 0xfffd;
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
    }
}

void FormatHexFloat(DinkumPrintfState& state, char code, long double value) {
    const bool upper = code == 'A';
    const char* hexDigits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    const char prefix[2] = {'0', upper ? 'X' : 'x'};
    if (!CheckedCopyOut(state.s + state.n0, prefix, 2)) {
        throw std::invalid_argument("_Ldtob: unwritable buffer");
    }
    state.n0 += 2;

    int exponent = 0;
    std::uint64_t lead = 0;
    std::uint64_t fraction = 0;
    constexpr int TotalNibbles = 16;

    if (value != 0.0L) {
        const long double normalized = std::frexp(std::fabs(value), &exponent);
        const auto mantissa = static_cast<std::uint64_t>(std::ldexp(normalized, 64));
        lead = 1;
        fraction = mantissa << 1;
        exponent -= 1;
    }

    int fracDigits = TotalNibbles;
    if (state.prec >= 0 && state.prec < TotalNibbles) {
        const int droppedBits = (TotalNibbles - state.prec) * 4;
        const std::uint64_t remainder = droppedBits == 64 ? fraction : (fraction & ((std::uint64_t{1} << droppedBits) - 1));
        fraction = droppedBits == 64 ? 0 : (fraction >> droppedBits);
        const std::uint64_t half = std::uint64_t{1} << (droppedBits - 1);
        const bool roundUp = remainder > half || (remainder == half && (((state.prec == 0 ? lead : fraction) & 1) != 0));
        if (roundUp) {
            if (state.prec == 0) {
                ++lead;
            } else {
                ++fraction;
                if ((fraction >> (state.prec * 4)) != 0) {
                    fraction &= (std::uint64_t{1} << (state.prec * 4)) - 1;
                    ++lead;
                }
            }
        }
        if (lead >= 2) {
            lead = 1;
            ++exponent;
        }
        fracDigits = state.prec;
    } else if (state.prec < 0) {
        while (fracDigits > 0 && (fraction & 0xf) == 0) {
            fraction >>= 4;
            --fracDigits;
        }
    }

    const int extraZeros = state.prec > TotalNibbles ? state.prec - TotalNibbles : 0;
    const bool emitPoint = fracDigits > 0 || extraZeros > 0 || (state.flags & FlagHash) != 0;

    std::string body;
    body.push_back(hexDigits[lead & 0xf]);
    if (emitPoint) body.push_back(LocaleDecimalPoint());
    for (int index = fracDigits - 1; index >= 0; --index) {
        body.push_back(hexDigits[(fraction >> (index * 4)) & 0xf]);
    }

    std::string expText;
    expText.push_back(upper ? 'P' : 'p');
    expText.push_back(exponent < 0 ? '-' : '+');
    expText += std::to_string(exponent < 0 ? -exponent : exponent);

    const std::string combined = body + expText;
    if (!CheckedCopyOut(state.s + state.n0, combined.data(), combined.size())) {
        throw std::invalid_argument("_Ldtob: unwritable buffer");
    }

    state.n1 = static_cast<int>(body.size());
    state.nz1 = extraZeros;
    state.n2 = static_cast<int>(expText.size());
    state.nz2 = 0;
    if ((state.flags & (FlagZero | FlagMinus)) == FlagZero) {
        const int pad = state.width - (state.n0 + state.nz0 + state.n1 + state.nz1 + state.n2 + state.nz2);
        if (pad > 0) state.nz0 += pad;
    }
}

void ApplyGenld(DinkumPrintfState& state, char code, char* guestP, short nsig, short xexp) {
    if (guestP == nullptr) {
        throw std::invalid_argument("_Genld: null digit buffer");
    }
    std::string digits;
    if (nsig <= 0) {
        digits = "0";
        xexp = 0;
    } else {
        const int count = std::min<int>(nsig, MaxGeneratedDigits);
        digits.resize(static_cast<std::size_t>(count));
        if (!CheckedCopyIn(digits.data(), guestP, digits.size())) {
            throw std::invalid_argument("_Genld: unreadable digit buffer");
        }
    }

    const char point = LocaleDecimalPoint();
    const bool alternate = (state.flags & FlagHash) != 0;
    const bool isG = code == 'g' || code == 'G';
    const bool isF = code == 'f' || code == 'F';
    int prec = state.prec < 0 ? 6 : state.prec;
    if (isG && prec == 0) prec = 1;

    const bool useFixed = isF || (isG && xexp >= -4 && xexp < prec);

    std::string outBuf;
    state.n1 = 0;
    state.nz1 = 0;
    state.n2 = 0;
    state.nz2 = 0;

    if (useFixed) {
        int fracPrec = isG ? (prec - 1 - xexp) : prec;
        if (isG && !alternate) {
            while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
            const int needed = static_cast<int>(digits.size()) - 1 - xexp;
            fracPrec = std::max(0, std::min(fracPrec, needed));
        }
        const int sigCount = static_cast<int>(digits.size());
        if (xexp < 0) {
            if (fracPrec == 0 && !alternate) {
                outBuf = "0";
                state.n1 = 1;
            } else {
                outBuf = "0";
                outBuf.push_back(point);
                state.n1 = 2;
                const int leadZeros = std::min(-xexp - 1, fracPrec);
                state.nz1 = leadZeros;
                const int availDigits = std::min(sigCount, fracPrec - leadZeros);
                outBuf.append(digits.data(), static_cast<std::size_t>(availDigits));
                state.n2 = availDigits;
                state.nz2 = fracPrec - leadZeros - availDigits;
            }
        } else if (xexp + 1 >= sigCount) {
            outBuf = digits;
            state.n1 = sigCount;
            state.nz1 = xexp + 1 - sigCount;
            if (fracPrec > 0 || alternate) {
                outBuf.push_back(point);
                state.n2 = 1;
                state.nz2 = fracPrec;
            }
        } else {
            const int intDigits = xexp + 1;
            const int availFrac = std::min(sigCount - intDigits, fracPrec);
            outBuf.assign(digits.data(), static_cast<std::size_t>(intDigits));
            if (fracPrec > 0 || alternate) {
                outBuf.push_back(point);
                outBuf.append(digits.data() + intDigits, static_cast<std::size_t>(availFrac));
                state.n1 = static_cast<int>(outBuf.size());
                state.nz1 = fracPrec - availFrac;
            } else {
                state.n1 = intDigits;
            }
        }
    } else {
        int fracPrec = isG ? (prec - 1) : prec;
        if (isG && !alternate) {
            while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
            const int needed = static_cast<int>(digits.size()) - 1;
            fracPrec = std::max(0, std::min(fracPrec, needed));
        }
        const int sigCount = static_cast<int>(digits.size());
        const int availFrac = std::min(sigCount - 1, fracPrec);
        outBuf.push_back(digits[0]);
        if (fracPrec > 0 || alternate) {
            outBuf.push_back(point);
            if (availFrac > 0) outBuf.append(digits.data() + 1, static_cast<std::size_t>(availFrac));
            state.n1 = static_cast<int>(outBuf.size());
            state.nz1 = fracPrec - availFrac;
        } else {
            state.n1 = 1;
            state.nz1 = 0;
        }
        std::string expPart;
        expPart.push_back((code == 'E' || code == 'G') ? 'E' : 'e');
        expPart.push_back(xexp < 0 ? '-' : '+');
        const int absExp = xexp < 0 ? -xexp : xexp;
        const std::string mag = std::to_string(absExp);
        if (mag.size() < 2) expPart.push_back('0');
        expPart += mag;
        outBuf += expPart;
        state.n2 = static_cast<int>(expPart.size());
        state.nz2 = 0;
    }

    if (!CheckedCopyOut(guestP, outBuf.data(), outBuf.size())) {
        throw std::invalid_argument("_Genld: unwritable digit buffer");
    }

    if ((state.flags & (FlagZero | FlagMinus)) == FlagZero) {
        const int pad = state.width - (state.n0 + state.nz0 + state.n1 + state.nz1 + state.n2 + state.nz2);
        if (pad > 0) state.nz0 += pad;
    }
}

void FormatInteger(DinkumPrintfState& state, char code) {
    if (state.s == nullptr || state.n0 < 0) {
        throw std::invalid_argument("_Litob: invalid output buffer");
    }
    const char* digitsTable = code == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    const unsigned base = code == 'o' ? 8u : (code == 'x' || code == 'X') ? 16u : 10u;

    unsigned long long uval = static_cast<unsigned long long>(state.v.li);
    if ((code == 'd' || code == 'i') && state.v.li < 0) {
        uval = 0ULL - uval;
    }

    std::array<char, 24> buffer{};
    std::size_t index = buffer.size();
    if (uval != 0 || state.prec != 0) {
        buffer[--index] = digitsTable[uval % base];
        uval /= base;
        while (uval != 0 && index > 0) {
            buffer[--index] = digitsTable[uval % base];
            uval /= base;
        }
    }
    state.v.li = 0;
    state.n1 = static_cast<int>(buffer.size() - index);
    if (!CheckedCopyOut(state.s + state.n0, buffer.data() + index, static_cast<std::size_t>(state.n1))) {
        throw std::invalid_argument("_Litob: unwritable output buffer");
    }
    if (state.n1 < state.prec) {
        state.nz0 = state.prec - state.n1;
    }
    if (state.prec < 0 && (state.flags & (FlagZero | FlagMinus)) == FlagZero) {
        const int pad = state.width - state.n0 - state.nz0 - state.n1;
        if (pad > 0) state.nz0 += pad;
    }
}

void FormatFloat(DinkumPrintfState& state, char code) {
    if (state.s == nullptr || state.n0 < 0) {
        throw std::invalid_argument("_Ldtob: invalid output buffer");
    }
    const long double ldval = LibcDetail::GuestLongDoubleLoad(state.v.ld);
    const bool upper = code == 'A' || code == 'E' || code == 'F' || code == 'G';

    if (std::isnan(ldval)) {
        const char* text = upper ? "NAN" : "nan";
        if (!CheckedCopyOut(state.s + state.n0, text, 3)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        state.n1 = 3;
        state.nz0 = 0;
        state.nz1 = 0;
        state.n2 = 0;
        state.nz2 = 0;
        return;
    }
    if (std::isinf(ldval)) {
        const char* text = upper ? "INF" : "inf";
        if (!CheckedCopyOut(state.s + state.n0, text, 3)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        state.n1 = 3;
        state.nz0 = 0;
        state.nz1 = 0;
        state.n2 = 0;
        state.nz2 = 0;
        return;
    }

    if (code == 'a' || code == 'A') {
        FormatHexFloat(state, code, ldval);
        return;
    }

    if (state.prec < 0) {
        state.prec = 6;
    } else if (state.prec == 0 && (code == 'g' || code == 'G')) {
        state.prec = 1;
    }

    if (ldval == 0.0L) {
        const char zero = '0';
        if (!CheckedCopyOut(state.s + state.n0, &zero, 1)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        ApplyGenld(state, code, state.s + state.n0, 1, 0);
        return;
    }

    const char lower = static_cast<char>(code | 0x20);
    const LibcDetail::DecimalDigits rounded = LibcDetail::RoundedDigits(std::fabs(ldval), lower, state.prec);
    if (rounded.digits.empty()) {
        const char zero = '0';
        if (!CheckedCopyOut(state.s + state.n0, &zero, 1)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        ApplyGenld(state, code, state.s + state.n0, 1, 0);
        return;
    }

    const short nsig = static_cast<short>(std::min<std::size_t>(rounded.digits.size(), MaxGeneratedDigits));
    const short xexp = static_cast<short>(rounded.exponent);
    if (!CheckedCopyOut(state.s + state.n0, rounded.digits.data(), static_cast<std::size_t>(nsig))) {
        throw std::invalid_argument("_Ldtob: unwritable output buffer");
    }
    ApplyGenld(state, code, state.s + state.n0, nsig, xexp);
}

int PutWideStringImpl(DinkumPrintfState& state, const char16_t* pwc) {
    if (state.pfn == nullptr) {
        throw std::invalid_argument("_Putstr: null output callback");
    }
    std::string utf8;
    const int limit = state.prec;
    if (pwc == nullptr) {
        if (state.secure != 0) return -1;
        utf8 = "(null)";
        if (limit >= 0 && static_cast<int>(utf8.size()) > limit) {
            utf8.resize(static_cast<std::size_t>(limit));
        }
    } else {
        std::size_t index = 0;
        for (;;) {
            char16_t unit = 0;
            if (!CheckedCopyIn(&unit, pwc + index, sizeof(unit))) {
                throw std::invalid_argument("_Putstr: unreadable wide string");
            }
            if (unit == 0) break;
            ++index;
            char32_t codePoint = unit;
            if (unit >= 0xd800 && unit <= 0xdbff) {
                char16_t trail = 0;
                if (!CheckedCopyIn(&trail, pwc + index, sizeof(trail))) {
                    throw std::invalid_argument("_Putstr: unreadable wide string");
                }
                if (trail >= 0xdc00 && trail <= 0xdfff) {
                    codePoint = 0x10000 + ((static_cast<char32_t>(unit - 0xd800) << 10) | static_cast<char32_t>(trail - 0xdc00));
                    ++index;
                }
            }
            const std::size_t before = utf8.size();
            AppendUtf8CodePoint(utf8, codePoint);
            if (limit >= 0 && static_cast<int>(utf8.size()) > limit) {
                utf8.resize(before);
                break;
            }
        }
    }

    const int len = static_cast<int>(utf8.size());
    const int pad = state.width - len;
    if ((state.flags & FlagMinus) == 0 && pad > 0) {
        if (!EmitRepeated(state, ' ', pad)) return -1;
    }
    if (len > 0) {
        if (!EmitBytes(state, utf8.data(), len)) return -1;
    }
    if ((state.flags & FlagMinus) != 0 && pad > 0) {
        if (!EmitRepeated(state, ' ', pad)) return -1;
    }
    return 0;
}

int PutTextImpl(DinkumPrintfState& state, const char* ac) {
    if (state.pfn == nullptr) {
        throw std::invalid_argument("_Puttxt: null output callback");
    }
    if (state.n0 < 0 || state.nz0 < 0 || state.n1 < 0 || state.nz1 < 0 || state.n2 < 0 || state.nz2 < 0) {
        throw std::invalid_argument("_Puttxt: negative segment length");
    }
    const long long total = static_cast<long long>(state.n0) + state.nz0 + state.n1 + state.nz1 + state.n2 + state.nz2;
    const int pad = total < state.width ? static_cast<int>(state.width - total) : 0;

    if ((state.flags & FlagMinus) == 0 && pad > 0) {
        if (!EmitRepeated(state, ' ', pad)) return -1;
    }

    const char* prefixBase = ac != nullptr ? ac : state.s;
    const char* bodyBase = state.s != nullptr ? state.s : ac;

    if (state.n0 > 0) {
        if (!EmitGuestBytes(state, prefixBase, state.n0, "_Puttxt")) return -1;
    }
    if (state.nz0 > 0) {
        if (!EmitRepeated(state, '0', state.nz0)) return -1;
    }
    if (state.n1 > 0) {
        const char* n1Ptr = (state.s != nullptr && state.s != ac && state.n0 == 0) ? state.s : (bodyBase + state.n0);
        if (!EmitGuestBytes(state, n1Ptr, state.n1, "_Puttxt")) return -1;
    }
    if (state.nz1 > 0) {
        if (!EmitRepeated(state, '0', state.nz1)) return -1;
    }
    if (state.n2 > 0) {
        const char* n2Ptr = bodyBase + state.n0 + state.n1;
        if (!EmitGuestBytes(state, n2Ptr, state.n2, "_Puttxt")) return -1;
    }
    if (state.nz2 > 0) {
        if (!EmitRepeated(state, '0', state.nz2)) return -1;
    }

    if ((state.flags & FlagMinus) != 0 && pad > 0) {
        if (!EmitRepeated(state, ' ', pad)) return -1;
    }
    return 0;
}

}

extern "C" {

void APS5_VABI _Litob_nid_postfix(DinkumPrintfState* px, char code) {
    DinkumPrintfState state = LoadState(px, "_Litob");
    FormatInteger(state, code);
    StoreState(px, state, "_Litob");
}

void APS5_VABI _Genld_nid_postfix(DinkumPrintfState* px, char code, char* p, short nsig, short xexp) {
    DinkumPrintfState state = LoadState(px, "_Genld");
    ApplyGenld(state, code, p, nsig, xexp);
    StoreState(px, state, "_Genld");
}

void APS5_VABI _Ldtob_nid_postfix(DinkumPrintfState* px, char code) {
    DinkumPrintfState state = LoadState(px, "_Ldtob");
    FormatFloat(state, code);
    StoreState(px, state, "_Ldtob");
}

int APS5_VABI _Putstr_nid_postfix(DinkumPrintfState* px, const char16_t* pwc) {
    DinkumPrintfState state = LoadState(px, "_Putstr");
    const int result = PutWideStringImpl(state, pwc);
    StoreState(px, state, "_Putstr");
    return result;
}

int APS5_VABI _Puttxt_nid_postfix(DinkumPrintfState* px, const char* ac) {
    DinkumPrintfState state = LoadState(px, "_Puttxt");
    const int result = PutTextImpl(state, ac);
    StoreState(px, state, "_Puttxt");
    return result;
}

void APS5_VABI _Putfld_nid_postfix(DinkumPrintfState* px, VaList* pap, char code, char* ac) {
    DinkumPrintfState state = LoadState(px, "_Putfld");
    if (ac == nullptr) {
        throw std::invalid_argument("_Putfld: null scratch buffer");
    }
    VaList localArgs{};
    const bool needsArgs = code != '%' && std::strchr("cdiouxXaAeEfFgGnpsS", code) != nullptr;
    if (needsArgs && !CheckedCopyIn(&localArgs, pap, sizeof(localArgs))) {
        throw std::invalid_argument("_Putfld: unreadable va_list");
    }

    state.n0 = 0;
    state.nz0 = 0;
    state.n1 = 0;
    state.nz1 = 0;
    state.n2 = 0;
    state.nz2 = 0;
    state.s = ac;

    switch (code) {
    case 'c': {
        if (state.qual == 'l') {
            const unsigned int wc = FetchVaArg<unsigned int>(localArgs, "_Putfld");
            std::string utf8;
            AppendUtf8CodePoint(utf8, static_cast<char16_t>(wc));
            if (!CheckedCopyOut(ac, utf8.data(), utf8.size())) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = static_cast<int>(utf8.size());
        } else {
            const char ch = static_cast<char>(FetchVaArg<int>(localArgs, "_Putfld"));
            if (!CheckedCopyOut(ac, &ch, 1)) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = 1;
        }
        break;
    }
    case 'd':
    case 'i': {
        long long value = 0;
        if (state.qual == 'l' || state.qual == 'q' || state.qual == 'j' || state.qual == 'z' || state.qual == 't') {
            value = FetchVaArg<long long>(localArgs, "_Putfld");
        } else if (state.qual == 'h') {
            value = static_cast<short>(FetchVaArg<int>(localArgs, "_Putfld"));
        } else if (state.qual == 'b') {
            value = static_cast<signed char>(FetchVaArg<int>(localArgs, "_Putfld"));
        } else {
            value = FetchVaArg<int>(localArgs, "_Putfld");
        }
        state.v.li = value;
        char sign = '\0';
        if (value < 0) sign = '-';
        else if ((state.flags & FlagPlus) != 0) sign = '+';
        else if ((state.flags & FlagSpace) != 0) sign = ' ';
        if (sign != '\0') {
            if (!CheckedCopyOut(ac, &sign, 1)) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n0 = 1;
        }
        FormatInteger(state, code);
        break;
    }
    case 'o':
    case 'u':
    case 'x':
    case 'X': {
        unsigned long long value = 0;
        if (state.qual == 'l' || state.qual == 'q' || state.qual == 'j' || state.qual == 'z' || state.qual == 't') {
            value = FetchVaArg<unsigned long long>(localArgs, "_Putfld");
        } else if (state.qual == 'h') {
            value = static_cast<unsigned short>(FetchVaArg<unsigned int>(localArgs, "_Putfld"));
        } else if (state.qual == 'b') {
            value = static_cast<unsigned char>(FetchVaArg<unsigned int>(localArgs, "_Putfld"));
        } else {
            value = FetchVaArg<unsigned int>(localArgs, "_Putfld");
        }
        state.v.li = static_cast<long long>(value);
        if ((state.flags & FlagHash) != 0) {
            if ((code == 'x' || code == 'X') && value != 0) {
                const char prefix[2] = {'0', code};
                if (!CheckedCopyOut(ac, prefix, 2)) {
                    throw std::invalid_argument("_Putfld: unwritable scratch buffer");
                }
                state.n0 = 2;
            } else if (code == 'o') {
                if (value == 0 && state.prec == 0) {
                    state.prec = 1;
                }
            }
        }
        FormatInteger(state, code);
        if (code == 'o' && (state.flags & FlagHash) != 0 && value != 0 && state.nz0 == 0) {
            state.nz0 = 1;
        }
        break;
    }
    case 'a':
    case 'A':
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G': {
        long double value = state.qual == 'L'
            ? FetchVaArg<long double>(localArgs, "_Putfld")
            : static_cast<long double>(FetchVaArg<double>(localArgs, "_Putfld"));
        char sign = '\0';
        if (std::signbit(value)) {
            sign = '-';
            value = std::copysign(value, 0.0L);
        } else if ((state.flags & FlagPlus) != 0) {
            sign = '+';
        } else if ((state.flags & FlagSpace) != 0) {
            sign = ' ';
        }
        if (sign != '\0') {
            if (!CheckedCopyOut(ac, &sign, 1)) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n0 = 1;
        }
        LibcDetail::GuestLongDoubleStore(state.v.ld, value);
        FormatFloat(state, code);
        break;
    }
    case 'n': {
        void* target = FetchVaArg<void*>(localArgs, "_Putfld");
        if (state.secure != 0) {
            throw std::invalid_argument("_Putfld: %n disallowed in secure mode");
        }
        if (state.qual == 'b') {
            const auto count = static_cast<signed char>(state.nchar);
            if (!CheckedCopyOut(target, &count, sizeof(count))) {
                throw std::invalid_argument("_Putfld: unwritable %hhn target");
            }
        } else if (state.qual == 'h') {
            const auto count = static_cast<short>(state.nchar);
            if (!CheckedCopyOut(target, &count, sizeof(count))) {
                throw std::invalid_argument("_Putfld: unwritable %hn target");
            }
        } else if (state.qual == 'l' || state.qual == 'q' || state.qual == 'j' || state.qual == 'z' || state.qual == 't') {
            const auto count = static_cast<long long>(state.nchar);
            if (!CheckedCopyOut(target, &count, sizeof(count))) {
                throw std::invalid_argument("_Putfld: unwritable %lln target");
            }
        } else {
            const int count = state.nchar;
            if (!CheckedCopyOut(target, &count, sizeof(count))) {
                throw std::invalid_argument("_Putfld: unwritable %n target");
            }
        }
        break;
    }
    case 'p': {
        void* ptr = FetchVaArg<void*>(localArgs, "_Putfld");
        state.v.li = static_cast<long long>(reinterpret_cast<std::uintptr_t>(ptr));
        FormatInteger(state, 'x');
        break;
    }
    case 's': {
        if (state.qual == 'l') {
            const auto* wstr = FetchVaArg<const char16_t*>(localArgs, "_Putfld");
            if (wstr == nullptr) {
                static constexpr char NullText[] = "(null)";
                const int len = state.prec >= 0 ? std::min<int>(state.prec, 6) : 6;
                if (!CheckedCopyOut(ac, NullText, static_cast<std::size_t>(len))) {
                    throw std::invalid_argument("_Putfld: unwritable scratch buffer");
                }
                state.n1 = len;
            } else {
                std::string utf8;
                std::size_t index = 0;
                for (;;) {
                    char16_t unit = 0;
                    if (!CheckedCopyIn(&unit, wstr + index, sizeof(unit))) {
                        throw std::invalid_argument("_Putfld: unreadable wide string");
                    }
                    if (unit == 0) break;
                    ++index;
                    char32_t codePoint = unit;
                    if (unit >= 0xd800 && unit <= 0xdbff) {
                        char16_t trail = 0;
                        if (!CheckedCopyIn(&trail, wstr + index, sizeof(trail))) {
                            throw std::invalid_argument("_Putfld: unreadable wide string");
                        }
                        if (trail >= 0xdc00 && trail <= 0xdfff) {
                            codePoint = 0x10000 + ((static_cast<char32_t>(unit - 0xd800) << 10) | static_cast<char32_t>(trail - 0xdc00));
                            ++index;
                        }
                    }
                    const std::size_t before = utf8.size();
                    AppendUtf8CodePoint(utf8, codePoint);
                    if ((state.prec >= 0 && static_cast<int>(utf8.size()) > state.prec) || utf8.size() > ScratchBufferSize) {
                        utf8.resize(before);
                        break;
                    }
                }
                if (!CheckedCopyOut(ac, utf8.data(), utf8.size())) {
                    throw std::invalid_argument("_Putfld: unwritable scratch buffer");
                }
                state.n1 = static_cast<int>(utf8.size());
            }
            break;
        }
        const char* str = FetchVaArg<const char*>(localArgs, "_Putfld");
        if (str == nullptr) {
            static constexpr char NullText[] = "(null)";
            const int len = state.prec >= 0 ? std::min<int>(state.prec, 6) : 6;
            if (!CheckedCopyOut(ac, NullText, static_cast<std::size_t>(len))) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = len;
        } else {
            state.n1 = ReadGuestStringLength(str, state.prec, "_Putfld");
            state.s = const_cast<char*>(str);
        }
        break;
    }
    case 'S': {
        const auto* wstr = FetchVaArg<const char16_t*>(localArgs, "_Putfld");
        if (wstr == nullptr) {
            static constexpr char NullText[] = "(null)";
            const int len = state.prec >= 0 ? std::min<int>(state.prec, 6) : 6;
            if (!CheckedCopyOut(ac, NullText, static_cast<std::size_t>(len))) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = len;
        } else {
            std::string utf8;
            std::size_t index = 0;
            for (;;) {
                char16_t unit = 0;
                if (!CheckedCopyIn(&unit, wstr + index, sizeof(unit))) {
                    throw std::invalid_argument("_Putfld: unreadable wide string");
                }
                if (unit == 0) break;
                ++index;
                char32_t codePoint = unit;
                if (unit >= 0xd800 && unit <= 0xdbff) {
                    char16_t trail = 0;
                    if (!CheckedCopyIn(&trail, wstr + index, sizeof(trail))) {
                        throw std::invalid_argument("_Putfld: unreadable wide string");
                    }
                    if (trail >= 0xdc00 && trail <= 0xdfff) {
                        codePoint = 0x10000 + ((static_cast<char32_t>(unit - 0xd800) << 10) | static_cast<char32_t>(trail - 0xdc00));
                        ++index;
                    }
                }
                const std::size_t before = utf8.size();
                AppendUtf8CodePoint(utf8, codePoint);
                if ((state.prec >= 0 && static_cast<int>(utf8.size()) > state.prec) || utf8.size() > ScratchBufferSize) {
                    utf8.resize(before);
                    break;
                }
            }
            if (!CheckedCopyOut(ac, utf8.data(), utf8.size())) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = static_cast<int>(utf8.size());
        }
        break;
    }
    case '%': {
        const char percent = '%';
        if (!CheckedCopyOut(ac, &percent, 1)) {
            throw std::invalid_argument("_Putfld: unwritable scratch buffer");
        }
        state.n1 = 1;
        break;
    }
    default: {
        const char literal[2] = {'%', code};
        if (!CheckedCopyOut(ac, literal, 2)) {
            throw std::invalid_argument("_Putfld: unwritable scratch buffer");
        }
        state.n1 = 2;
        break;
    }
    }

    if (needsArgs && !CheckedCopyOut(pap, &localArgs, sizeof(localArgs))) {
        throw std::invalid_argument("_Putfld: unwritable va_list");
    }
    StoreState(px, state, "_Putfld");
}

int APS5_VABI _Printf_nid_postfix(DinkumPrintfProut pfn, void* arg, const char* fmt, VaList* ap, int secure) {
    if (pfn == nullptr) {
        throw std::invalid_argument("_Printf: null output callback");
    }
    const std::string format = ReadGuestFormatString(fmt, "_Printf");
    VaList localArgs{};
    bool hasArgs = false;
    if (ap != nullptr) {
        if (!CheckedCopyIn(&localArgs, ap, sizeof(localArgs))) {
            throw std::invalid_argument("_Printf: unreadable va_list");
        }
        hasArgs = true;
    }

    DinkumPrintfState state{};
    state.pfn = pfn;
    state.arg = arg;
    state.secure = secure != 0 ? 1 : 0;

    std::array<char, ScratchBufferSize> scratch{};
    std::size_t cursor = 0;

    while (cursor < format.size()) {
        const std::size_t literalStart = cursor;
        while (cursor < format.size() && format[cursor] != '%') ++cursor;
        if (cursor > literalStart) {
            if (!EmitBytes(state, format.data() + literalStart, static_cast<int>(cursor - literalStart))) {
                return -1;
            }
        }
        if (cursor >= format.size()) break;
        ++cursor;
        if (cursor >= format.size()) {
            throw std::invalid_argument("_Printf: incomplete format conversion");
        }

        state.flags = 0;
        for (; cursor < format.size(); ++cursor) {
            const char ch = format[cursor];
            if (ch == ' ') state.flags |= FlagSpace;
            else if (ch == '+') state.flags |= FlagPlus;
            else if (ch == '-') state.flags |= FlagMinus;
            else if (ch == '#') state.flags |= FlagHash;
            else if (ch == '0') state.flags |= FlagZero;
            else break;
        }

        state.width = 0;
        if (cursor < format.size() && format[cursor] == '*') {
            if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for width");
            ++cursor;
            state.width = FetchVaArg<int>(localArgs, "_Printf");
            if (state.width < 0) {
                state.flags |= FlagMinus;
                state.width = state.width == INT_MIN ? INT_MAX : -state.width;
            }
        } else {
            while (cursor < format.size() && format[cursor] >= '0' && format[cursor] <= '9') {
                const int digit = format[cursor] - '0';
                if (state.width > (INT_MAX - digit) / 10) return -1;
                state.width = state.width * 10 + digit;
                ++cursor;
            }
        }

        state.prec = -1;
        if (cursor < format.size() && format[cursor] == '.') {
            ++cursor;
            if (cursor < format.size() && format[cursor] == '*') {
                if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for precision");
                ++cursor;
                state.prec = FetchVaArg<int>(localArgs, "_Printf");
                if (state.prec < 0) state.prec = -1;
            } else {
                state.prec = 0;
                while (cursor < format.size() && format[cursor] >= '0' && format[cursor] <= '9') {
                    const int digit = format[cursor] - '0';
                    if (state.prec > (INT_MAX - digit) / 10) return -1;
                    state.prec = state.prec * 10 + digit;
                    ++cursor;
                }
            }
        }

        state.qual = '\0';
        if (cursor < format.size() && std::strchr("hljztL", format[cursor]) != nullptr) {
            const char first = format[cursor++];
            if (first == 'h' && cursor < format.size() && format[cursor] == 'h') {
                state.qual = 'b';
                ++cursor;
            } else if (first == 'l' && cursor < format.size() && format[cursor] == 'l') {
                state.qual = 'q';
                ++cursor;
            } else {
                state.qual = first;
            }
        }

        if (cursor >= format.size()) {
            throw std::invalid_argument("_Printf: incomplete format conversion");
        }
        const char code = format[cursor++];

        if (code == 'n' && state.secure != 0) {
            return -1;
        }
        if ((code == 's' && state.qual == 'l') || code == 'S') {
            if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for wide string");
            const auto* pwc = FetchVaArg<const char16_t*>(localArgs, "_Printf");
            if (PutWideStringImpl(state, pwc) < 0) return -1;
            continue;
        }
        if (code == 's' && state.secure != 0) {
            if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for string");
            VaList peek = localArgs;
            if (FetchVaArg<const char*>(peek, "_Printf") == nullptr) return -1;
        }
        if (code != '%' && std::strchr("cdiouxXaAeEfFgGnpsS", code) != nullptr && !hasArgs) {
            throw std::invalid_argument("_Printf: null va_list for conversion");
        }

        _Putfld_nid_postfix(&state, hasArgs ? &localArgs : nullptr, code, scratch.data());
        if (PutTextImpl(state, scratch.data()) < 0) return -1;
    }

    if (hasArgs && !CheckedCopyOut(ap, &localArgs, sizeof(localArgs))) {
        throw std::invalid_argument("_Printf: unwritable va_list");
    }
    return state.nchar;
}

}
