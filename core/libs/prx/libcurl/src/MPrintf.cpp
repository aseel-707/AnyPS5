/* Derived from lib/mprintf.c@801bd5138ce31aa0d906fa4e2eabfc599d74e793 */
/***************************************************************************
 *                                  _   _ ____  _
 *  Project                     ___| | | |  _ \| |
 *                             / __| | | | |_) | |
 *                            | (__| |_| |  _ <| |___
 *                             \___|\___/|_| \_\_____|
 *
 * Copyright (C) 1999 - 2021, Daniel Stenberg, <daniel@haxx.se>, et al.
 *
 * This software is licensed as described in the file COPYING, which
 * you should have received as part of this distribution. The terms
 * are also available at https://curl.se/docs/copyright.html.
 *
 * You may opt to use, copy, modify, merge, publish, distribute and/or sell
 * copies of the Software, and permit persons to whom the Software is
 * furnished to do so, under the terms of the COPYING file.
 *
 * This software is distributed on an "AS IS" basis, WITHOUT WARRANTY OF ANY
 * KIND, either express or implied.
 *
 ***************************************************************************/

#include "prx/libcurl/src/CurlHost.hpp"
#include "prx/libcurl/include/InventoryExports.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/FileStream.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

extern "C" {
extern curl_malloc_callback Curl_cmalloc;
extern curl_free_callback Curl_cfree;
}

namespace {

constexpr int MaxParameters = 128;
constexpr std::size_t WorkBufferSize = 326;
constexpr std::size_t MaxAprintfLength = 8000000;

constexpr char LowerDigits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
constexpr char UpperDigits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";

enum class FormatType {
    Unknown = 0,
    String,
    Pointer,
    Int,
    IntPtr,
    Double,
    Width
};

enum FormatFlags : unsigned int {
    FlagsNew = 0,
    FlagsSpace = 1u << 0,
    FlagsShowSign = 1u << 1,
    FlagsLeft = 1u << 2,
    FlagsAlt = 1u << 3,
    FlagsShort = 1u << 4,
    FlagsLong = 1u << 5,
    FlagsLongLong = 1u << 6,
    FlagsLongDouble = 1u << 7,
    FlagsPadNil = 1u << 8,
    FlagsUnsigned = 1u << 9,
    FlagsOctal = 1u << 10,
    FlagsHex = 1u << 11,
    FlagsUpper = 1u << 12,
    FlagsWidth = 1u << 13,
    FlagsWidthParam = 1u << 14,
    FlagsPrec = 1u << 15,
    FlagsPrecParam = 1u << 16,
    FlagsChar = 1u << 17,
    FlagsFloatE = 1u << 18,
    FlagsFloatG = 1u << 19
};

struct VaStack {
    FormatType type = FormatType::Unknown;
    unsigned int flags = FlagsNew;
    std::int64_t width = 0;
    std::int64_t precision = 0;
    union {
        const char* str;
        void* ptr;
        union {
            std::int64_t asSigned;
            std::uint64_t asUnsigned;
        } num;
        double dnum;
    } data{};
};

class GuestVaReader {
public:
    GuestVaReader(const VaList* source, const char* caller) : caller(caller) {
        if (!source) throw std::runtime_error(caller);
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&args, source, sizeof(args));
        errno = savedErrno;
        if (!copied) throw std::runtime_error(caller);
    }

    template <class T>
    T Fetch() {
        const void* address = nullptr;
        if constexpr (std::is_same_v<T, double>) {
            if (args.fp_offset < 176) {
                address = static_cast<const char*>(args.reg_save_area) + args.fp_offset;
                args.fp_offset += 16;
            } else {
                address = args.overflow_arg_area;
                args.overflow_arg_area = static_cast<char*>(args.overflow_arg_area) + 8;
            }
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
        T value{};
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&value, address, sizeof(value));
        errno = savedErrno;
        if (!copied) throw std::runtime_error(caller);
        return value;
    }

private:
    VaList args{};
    const char* caller;
};

std::string CopyGuestString(const char* source, const char* caller, bool bounded = false, std::size_t maxLength = 0) {
    if (!source) throw std::runtime_error(caller);
    std::string result;
    std::array<char, 256> chunk{};
    constexpr std::uintptr_t pageSize = 4096;
    std::size_t consumed = 0;
    for (;;) {
        if (bounded && result.size() >= maxLength) break;
        const auto address = reinterpret_cast<std::uintptr_t>(source) + consumed;
        std::size_t count = (std::min)(chunk.size(), static_cast<std::size_t>(pageSize - address % pageSize));
        if (bounded) count = (std::min)(count, maxLength - result.size());
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(chunk.data(), reinterpret_cast<const char*>(address), count);
        errno = savedErrno;
        if (!copied) throw std::runtime_error(caller);
        const void* nul = std::memchr(chunk.data(), '\0', count);
        if (nul) {
            const auto length = static_cast<std::size_t>(static_cast<const char*>(nul) - chunk.data());
            result.append(chunk.data(), length);
            break;
        }
        result.append(chunk.data(), count);
        consumed += count;
    }
    return result;
}

bool IsAsciiDigit(char value) {
    return value >= '0' && value <= '9';
}

std::int64_t ParseDollarString(const char* input, const char** end) {
    int number = 0;
    while (IsAsciiDigit(*input)) {
        if (number < MaxParameters) {
            number = number * 10 + (*input - '0');
        }
        ++input;
    }
    if (number > 0 && number <= MaxParameters && *input == '$') {
        *end = input + 1;
        return number;
    }
    return 0;
}

bool IsQualifierNoDollar(const char* fmt) {
    switch (*fmt) {
    case '-': case '+': case ' ': case '#': case '.':
    case '0': case '1': case '2': case '3': case '4':
    case '5': case '6': case '7': case '8': case '9':
    case 'h': case 'l': case 'L': case 'z': case 'q':
    case '*': case 'O':
        return true;
    default:
        return false;
    }
}

int FormatPass1(const char* format, std::array<VaStack, MaxParameters>& vto, std::vector<const char*>& endpos, GuestVaReader& reader) {
    const char* fmt = format;
    int paramNum = 0;
    std::int64_t maxParam = 0;

    while (*fmt) {
        if (*fmt++ != '%') continue;
        if (*fmt == '%') {
            ++fmt;
            continue;
        }

        unsigned int flags = FlagsNew;
        ++paramNum;

        std::int64_t thisParam = ParseDollarString(fmt, &fmt);
        if (thisParam == 0) thisParam = paramNum;
        if (thisParam > maxParam) maxParam = thisParam;

        std::int64_t width = 0;
        std::int64_t precision = 0;

        while (IsQualifierNoDollar(fmt)) {
            switch (*fmt++) {
            case ' ':
                flags |= FlagsSpace;
                break;
            case '+':
                flags |= FlagsShowSign;
                break;
            case '-':
                flags |= FlagsLeft;
                flags &= ~FlagsPadNil;
                break;
            case '#':
                flags |= FlagsAlt;
                break;
            case '.':
                if (*fmt == '*') {
                    flags |= FlagsPrecParam;
                    ++fmt;
                    ++paramNum;
                    const std::int64_t index = ParseDollarString(fmt, &fmt);
                    precision = index ? index : paramNum;
                    if (precision > maxParam) maxParam = precision;
                } else {
                    flags |= FlagsPrec;
                    char* parsedEnd = nullptr;
                    precision = std::strtoll(fmt, &parsedEnd, 10);
                    fmt = parsedEnd;
                }
                break;
            case 'h':
                flags |= FlagsShort;
                break;
            case 'l':
                if (flags & FlagsLong) flags |= FlagsLongLong;
                else flags |= FlagsLong;
                break;
            case 'L':
                flags |= FlagsLongDouble;
                break;
            case 'q':
            case 'z':
            case 'O':
                flags |= FlagsLongLong;
                break;
            case '0':
                if (!(flags & FlagsLeft)) flags |= FlagsPadNil;
                [[fallthrough]];
            case '1': case '2': case '3': case '4':
            case '5': case '6': case '7': case '8': case '9': {
                flags |= FlagsWidth;
                char* parsedEnd = nullptr;
                width = std::strtoll(fmt - 1, &parsedEnd, 10);
                fmt = parsedEnd;
                break;
            }
            case '*': {
                flags |= FlagsWidthParam;
                ++paramNum;
                const std::int64_t index = ParseDollarString(fmt, &fmt);
                width = index ? index : paramNum;
                if (width > maxParam) maxParam = width;
                break;
            }
            case '\0':
                --fmt;
                break;
            default:
                break;
            }
        }

        const std::int64_t slot = thisParam - 1;
        if (slot < 0 || slot >= MaxParameters) return 1;

        switch (*fmt) {
        case 'S':
            flags |= FlagsAlt;
            [[fallthrough]];
        case 's':
            vto[static_cast<std::size_t>(slot)].type = FormatType::String;
            break;
        case 'n':
            vto[static_cast<std::size_t>(slot)].type = FormatType::IntPtr;
            break;
        case 'p':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Pointer;
            break;
        case 'd':
        case 'i':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            break;
        case 'u':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            flags |= FlagsUnsigned;
            break;
        case 'o':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            flags |= FlagsOctal;
            break;
        case 'x':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            flags |= FlagsHex | FlagsUnsigned;
            break;
        case 'X':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            flags |= FlagsHex | FlagsUpper | FlagsUnsigned;
            break;
        case 'c':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Int;
            flags |= FlagsChar;
            break;
        case 'f':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Double;
            break;
        case 'e':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Double;
            flags |= FlagsFloatE;
            break;
        case 'E':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Double;
            flags |= FlagsFloatE | FlagsUpper;
            break;
        case 'g':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Double;
            flags |= FlagsFloatG;
            break;
        case 'G':
            vto[static_cast<std::size_t>(slot)].type = FormatType::Double;
            flags |= FlagsFloatG | FlagsUpper;
            break;
        default:
            vto[static_cast<std::size_t>(slot)].type = FormatType::Unknown;
            break;
        }

        vto[static_cast<std::size_t>(slot)].flags = flags;
        vto[static_cast<std::size_t>(slot)].width = width;
        vto[static_cast<std::size_t>(slot)].precision = precision;

        if (flags & FlagsWidthParam) {
            const std::int64_t widthSlot = width - 1;
            if (widthSlot < 0 || widthSlot >= MaxParameters) return 1;
            vto[static_cast<std::size_t>(slot)].width = widthSlot;
            vto[static_cast<std::size_t>(widthSlot)].type = FormatType::Width;
            vto[static_cast<std::size_t>(widthSlot)].flags = FlagsNew;
            vto[static_cast<std::size_t>(widthSlot)].width = 0;
            vto[static_cast<std::size_t>(widthSlot)].precision = 0;
        }
        if (flags & FlagsPrecParam) {
            const std::int64_t precSlot = precision - 1;
            if (precSlot < 0 || precSlot >= MaxParameters) return 1;
            vto[static_cast<std::size_t>(slot)].precision = precSlot;
            vto[static_cast<std::size_t>(precSlot)].type = FormatType::Width;
            vto[static_cast<std::size_t>(precSlot)].flags = FlagsNew;
            vto[static_cast<std::size_t>(precSlot)].width = 0;
            vto[static_cast<std::size_t>(precSlot)].precision = 0;
        }
        endpos.push_back(fmt + (*fmt == '\0' ? 0 : 1));
    }

    for (std::int64_t i = 0; i < maxParam; ++i) {
        auto& item = vto[static_cast<std::size_t>(i)];
        if (item.flags & FlagsWidthParam) {
            vto[static_cast<std::size_t>(item.width)].data.num.asSigned = reader.Fetch<std::int32_t>();
        }
        if (item.flags & FlagsPrecParam) {
            vto[static_cast<std::size_t>(item.precision)].data.num.asSigned = reader.Fetch<std::int32_t>();
        }

        switch (item.type) {
        case FormatType::String:
            item.data.str = reader.Fetch<const char*>();
            break;
        case FormatType::IntPtr:
        case FormatType::Unknown:
        case FormatType::Pointer:
            item.data.ptr = reader.Fetch<void*>();
            break;
        case FormatType::Int:
            if (item.flags & (FlagsLong | FlagsLongLong)) {
                if (item.flags & FlagsUnsigned) item.data.num.asUnsigned = reader.Fetch<std::uint64_t>();
                else item.data.num.asSigned = reader.Fetch<std::int64_t>();
            } else {
                if (item.flags & FlagsUnsigned) item.data.num.asUnsigned = reader.Fetch<std::uint32_t>();
                else item.data.num.asSigned = reader.Fetch<std::int32_t>();
            }
            break;
        case FormatType::Double:
            item.data.dnum = reader.Fetch<double>();
            break;
        case FormatType::Width:
            item.type = FormatType::Int;
            break;
        default:
            break;
        }
    }

    return 0;
}

template <class TEmit>
int FormatCore(TEmit&& emit, const char* format, GuestVaReader& reader, const char* caller) {
    std::array<VaStack, MaxParameters> vto{};
    std::vector<const char*> endpos;
    if (FormatPass1(format, vto, endpos, reader) != 0) return -1;

    int done = 0;
    const auto outChar = [&](char value) -> bool {
        if (done == INT_MAX) return false;
        if (emit(static_cast<unsigned char>(value)) == -1) return false;
        ++done;
        return true;
    };

    std::size_t endIndex = 0;
    std::int64_t paramNum = 0;
    const char* f = format;
    char work[WorkBufferSize]{};
    char* const workend = &work[sizeof(work) - 2];

    while (*f != '\0') {
        if (*f != '%') {
            do {
                if (!outChar(*f)) return done;
            } while (*++f && *f != '%');
            continue;
        }

        ++f;
        if (*f == '%') {
            ++f;
            if (!outChar('%')) return done;
            continue;
        }

        std::int64_t param = ParseDollarString(f, &f);
        if (param == 0) param = paramNum;
        else --param;
        ++paramNum;

        VaStack* p = &vto[static_cast<std::size_t>(param)];

        std::int64_t width = 0;
        if (p->flags & FlagsWidthParam) {
            width = vto[static_cast<std::size_t>(p->width)].data.num.asSigned;
            ++paramNum;
            if (width < 0) {
                width = -width;
                p->flags |= FlagsLeft;
                p->flags &= ~FlagsPadNil;
            }
        } else {
            width = p->width;
        }

        std::int64_t prec = -1;
        if (p->flags & FlagsPrecParam) {
            prec = vto[static_cast<std::size_t>(p->precision)].data.num.asSigned;
            ++paramNum;
            if (prec < 0) prec = -1;
        } else if (p->flags & FlagsPrec) {
            prec = p->precision;
        }

        int isAlt = (p->flags & FlagsAlt) ? 1 : 0;
        const char* digits = LowerDigits;
        int isNeg = 0;
        unsigned int base = 10;
        std::uint64_t num = 0;

        auto emitNumber = [&]() -> bool {
            if (prec == -1) prec = 1;
            char* w = workend;
            while (num > 0) {
                *w-- = digits[num % base];
                num /= base;
            }
            const auto digitCount = static_cast<std::int64_t>(workend - w);
            width -= digitCount;
            prec -= digitCount;

            if (isAlt && base == 8 && prec <= 0) {
                *w-- = '0';
                --width;
            }

            if (prec > 0) {
                width -= prec;
                while (prec-- > 0 && w >= work) *w-- = '0';
            }

            if (isAlt && base == 16) width -= 2;
            if (isNeg || (p->flags & FlagsShowSign) || (p->flags & FlagsSpace)) --width;

            if (!(p->flags & FlagsLeft) && !(p->flags & FlagsPadNil)) {
                while (width-- > 0) {
                    if (!outChar(' ')) return false;
                }
            }

            if (isNeg) {
                if (!outChar('-')) return false;
            } else if (p->flags & FlagsShowSign) {
                if (!outChar('+')) return false;
            } else if (p->flags & FlagsSpace) {
                if (!outChar(' ')) return false;
            }

            if (isAlt && base == 16) {
                if (!outChar('0')) return false;
                if (!outChar((p->flags & FlagsUpper) ? 'X' : 'x')) return false;
            }

            if (!(p->flags & FlagsLeft) && (p->flags & FlagsPadNil)) {
                while (width-- > 0) {
                    if (!outChar('0')) return false;
                }
            }

            while (++w <= workend) {
                if (!outChar(*w)) return false;
            }

            if (p->flags & FlagsLeft) {
                while (width-- > 0) {
                    if (!outChar(' ')) return false;
                }
            }
            return true;
        };

        switch (p->type) {
        case FormatType::Int:
            num = p->data.num.asUnsigned;
            if (p->flags & FlagsChar) {
                if (!(p->flags & FlagsLeft)) {
                    while (--width > 0) {
                        if (!outChar(' ')) return done;
                    }
                }
                if (!outChar(static_cast<char>(num))) return done;
                if (p->flags & FlagsLeft) {
                    while (--width > 0) {
                        if (!outChar(' ')) return done;
                    }
                }
                break;
            }
            if (p->flags & FlagsOctal) {
                base = 8;
                isNeg = 0;
            } else if (p->flags & FlagsHex) {
                digits = (p->flags & FlagsUpper) ? UpperDigits : LowerDigits;
                base = 16;
                isNeg = 0;
            } else if (p->flags & FlagsUnsigned) {
                base = 10;
                isNeg = 0;
            } else {
                base = 10;
                isNeg = p->data.num.asSigned < 0 ? 1 : 0;
                if (isNeg) {
                    std::int64_t signedNum = p->data.num.asSigned + 1;
                    signedNum = -signedNum;
                    num = static_cast<std::uint64_t>(signedNum) + 1;
                }
            }
            if (!emitNumber()) return done;
            break;

        case FormatType::String: {
            static constexpr char NullText[] = "(nil)";
            std::string copied;
            const char* str = nullptr;
            std::size_t len = 0;

            if (!p->data.str) {
                if (prec == -1 || prec >= static_cast<std::int64_t>(sizeof(NullText) - 1)) {
                    str = NullText;
                    len = sizeof(NullText) - 1;
                    p->flags &= ~FlagsAlt;
                } else {
                    str = "";
                    len = 0;
                }
            } else if (prec != -1) {
                copied = CopyGuestString(p->data.str, caller, true, static_cast<std::size_t>(prec));
                str = copied.c_str();
                len = copied.size();
            } else {
                copied = CopyGuestString(p->data.str, caller);
                str = copied.c_str();
                len = copied.size();
            }

            width -= static_cast<std::int64_t>(len);

            if (p->flags & FlagsAlt) {
                if (!outChar('"')) return done;
            }
            if (!(p->flags & FlagsLeft)) {
                while (width-- > 0) {
                    if (!outChar(' ')) return done;
                }
            }
            for (std::size_t idx = 0; idx < len; ++idx) {
                if (!outChar(str[idx])) return done;
            }
            if (p->flags & FlagsLeft) {
                while (width-- > 0) {
                    if (!outChar(' ')) return done;
                }
            }
            if (p->flags & FlagsAlt) {
                if (!outChar('"')) return done;
            }
            break;
        }

        case FormatType::Pointer: {
            void* ptr = p->data.ptr;
            if (ptr) {
                base = 16;
                digits = (p->flags & FlagsUpper) ? UpperDigits : LowerDigits;
                isAlt = 1;
                num = reinterpret_cast<std::uintptr_t>(ptr);
                isNeg = 0;
                if (!emitNumber()) return done;
            } else {
                static constexpr char StrNil[] = "(nil)";
                width -= static_cast<std::int64_t>(sizeof(StrNil) - 1);
                if (p->flags & FlagsLeft) {
                    while (width-- > 0) {
                        if (!outChar(' ')) return done;
                    }
                }
                for (const char* point = StrNil; *point != '\0'; ++point) {
                    if (!outChar(*point)) return done;
                }
                if (!(p->flags & FlagsLeft)) {
                    while (width-- > 0) {
                        if (!outChar(' ')) return done;
                    }
                }
            }
            break;
        }

        case FormatType::Double: {
            char formatbuf[64] = "%";
            char* fptr = &formatbuf[1];
            std::size_t left = sizeof(formatbuf) - 1;

            std::int64_t floatWidth = -1;
            if (p->flags & FlagsWidth) floatWidth = p->width;
            else if (p->flags & FlagsWidthParam) floatWidth = vto[static_cast<std::size_t>(p->width)].data.num.asSigned;

            std::int64_t floatPrec = -1;
            if (p->flags & FlagsPrec) floatPrec = p->precision;
            else if (p->flags & FlagsPrecParam) floatPrec = vto[static_cast<std::size_t>(p->precision)].data.num.asSigned;

            if (p->flags & FlagsLeft) { *fptr++ = '-'; --left; }
            if (p->flags & FlagsShowSign) { *fptr++ = '+'; --left; }
            if (p->flags & FlagsSpace) { *fptr++ = ' '; --left; }
            if (p->flags & FlagsAlt) { *fptr++ = '#'; --left; }
            *fptr = '\0';

            if (floatWidth >= 0) {
                if (floatWidth >= static_cast<std::int64_t>(sizeof(work))) floatWidth = static_cast<std::int64_t>(sizeof(work) - 1);
                const int written = std::snprintf(fptr, left, "%lld", static_cast<long long>(floatWidth));
                if (written > 0 && static_cast<std::size_t>(written) < left) {
                    fptr += written;
                    left -= static_cast<std::size_t>(written);
                }
            }
            if (floatPrec >= 0) {
                std::size_t maxprec = sizeof(work) - 2;
                double val = std::fabs(p->data.dnum);
                if (floatWidth > 0 && floatPrec <= floatWidth && static_cast<std::size_t>(floatWidth) < maxprec) {
                    maxprec -= static_cast<std::size_t>(floatWidth);
                }
                if (std::isfinite(val)) {
                    while (val >= 10.0 && maxprec > 1) {
                        val /= 10.0;
                        --maxprec;
                    }
                }
                if (floatPrec > static_cast<std::int64_t>(maxprec)) floatPrec = static_cast<std::int64_t>(maxprec) - 1;
                if (floatPrec < 0) floatPrec = 0;
                const int written = std::snprintf(fptr, left, ".%lld", static_cast<long long>(floatPrec));
                if (written > 0 && static_cast<std::size_t>(written) < left) {
                    fptr += written;
                    left -= static_cast<std::size_t>(written);
                }
            }
            if (left > 2 && (p->flags & FlagsLong)) {
                *fptr++ = 'l';
                --left;
            }
            if (left > 1) {
                if (p->flags & FlagsFloatE) *fptr++ = (p->flags & FlagsUpper) ? 'E' : 'e';
                else if (p->flags & FlagsFloatG) *fptr++ = (p->flags & FlagsUpper) ? 'G' : 'g';
                else *fptr++ = 'f';
                *fptr = '\0';
            }

            const int written = std::snprintf(work, sizeof(work), formatbuf, p->data.dnum);
            if (written > 0) {
                const std::size_t count = (std::min)(static_cast<std::size_t>(written), sizeof(work) - 1);
                for (std::size_t idx = 0; idx < count; ++idx) {
                    if (!outChar(work[idx])) return done;
                }
            }
            break;
        }

        case FormatType::IntPtr: {
            if (!p->data.ptr) throw std::runtime_error(caller);
            bool copied = false;
            const int savedErrno = errno;
            if (p->flags & (FlagsLongLong | FlagsLong)) {
                const std::int64_t value = done;
                copied = GuestCopyOut_nid_no_patch(p->data.ptr, &value, sizeof(value));
            } else if (p->flags & FlagsShort) {
                const auto value = static_cast<std::int16_t>(done);
                copied = GuestCopyOut_nid_no_patch(p->data.ptr, &value, sizeof(value));
            } else {
                const std::int32_t value = done;
                copied = GuestCopyOut_nid_no_patch(p->data.ptr, &value, sizeof(value));
            }
            errno = savedErrno;
            if (!copied) throw std::runtime_error(caller);
            break;
        }

        default:
            break;
        }

        f = endpos[endIndex++];
    }

    return done;
}

} // namespace

extern "C" {

int APS5_VABI curl_mvsnprintf_nid_postfix(char* buffer, size_t maxlength, const char* format, VaList* args) {
    if (maxlength > 0 && !buffer) throw std::runtime_error(__func__);
    const std::string hostFormat = CopyGuestString(format, __func__);
    GuestVaReader reader(args, __func__);

    std::string out;
    const int retcode = FormatCore([&](int ch) -> int {
        if (out.size() < maxlength) {
            out.push_back(static_cast<char>(ch));
            return ch;
        }
        return -1;
    }, hostFormat.c_str(), reader, __func__);

    if (retcode != -1 && maxlength > 0) {
        int result = retcode;
        if (out.size() == maxlength) {
            out.pop_back();
            --result;
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(buffer, out.c_str(), out.size() + 1);
        errno = savedErrno;
        if (!copied) throw std::runtime_error(__func__);
        return result;
    }
    return retcode;
}

int APS5_VABI curl_msnprintf_nid_postfix(char* buffer, size_t maxlength, const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvsnprintf_nid_postfix(buffer, maxlength, format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

int APS5_VABI curl_mvsprintf_nid_postfix(char* buffer, const char* format, VaList* args) {
    if (!buffer) throw std::runtime_error(__func__);
    const std::string hostFormat = CopyGuestString(format, __func__);
    GuestVaReader reader(args, __func__);

    std::string out;
    const int retcode = FormatCore([&](int ch) -> int {
        out.push_back(static_cast<char>(ch));
        return ch;
    }, hostFormat.c_str(), reader, __func__);

    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(buffer, out.c_str(), out.size() + 1);
    errno = savedErrno;
    if (!copied) throw std::runtime_error(__func__);
    return retcode;
}

int APS5_VABI curl_msprintf_nid_postfix(char* buffer, const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvsprintf_nid_postfix(buffer, format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

char* APS5_VABI curl_mvaprintf_nid_postfix(const char* format, VaList* args) {
    const std::string hostFormat = CopyGuestString(format, __func__);
    GuestVaReader reader(args, __func__);

    std::string out;
    bool failed = false;
    const int retcode = FormatCore([&](int ch) -> int {
        if (out.size() >= MaxAprintfLength) {
            failed = true;
            return -1;
        }
        try {
            out.push_back(static_cast<char>(ch));
        } catch (const std::bad_alloc&) {
            failed = true;
            return -1;
        }
        return ch;
    }, hostFormat.c_str(), reader, __func__);

    if (retcode == -1 || failed) return nullptr;
    auto* result = static_cast<char*>(Curl_cmalloc(out.size() + 1));
    if (!result) return nullptr;
    std::memcpy(result, out.c_str(), out.size() + 1);
    return result;
}

char* APS5_VABI curl_maprintf_nid_postfix(const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    char* result = curl_mvaprintf_nid_postfix(format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

int APS5_VABI curl_mvfprintf_nid_postfix(std::FILE* whereto, const char* format, VaList* args) {
    if (!whereto) throw std::runtime_error(__func__);
    const std::string hostFormat = CopyGuestString(format, __func__);
    GuestVaReader reader(args, __func__);

    auto* const stream = reinterpret_cast<FileStream*>(whereto);
    return FormatCore([&](int ch) -> int {
        return fputc_nid_postfix(ch, stream);
    }, hostFormat.c_str(), reader, __func__);
}

int APS5_VABI curl_mfprintf_nid_postfix(std::FILE* whereto, const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvfprintf_nid_postfix(whereto, format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

int APS5_VABI curl_mvprintf_nid_postfix(const char* format, VaList* args) {
    return curl_mvfprintf_nid_postfix(reinterpret_cast<std::FILE*>(&_Stdout_nid_postfix), format, args);
}

int APS5_VABI curl_mprintf_nid_postfix(const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvprintf_nid_postfix(format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

}
