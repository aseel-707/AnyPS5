#include "prx/libSceLibcInternal/include/RuntimeInternals.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestLongDouble.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr unsigned short FlagSpace = 0x01;
constexpr unsigned short FlagPlus = 0x02;
constexpr unsigned short FlagMinus = 0x04;
constexpr unsigned short FlagHash = 0x08;
constexpr unsigned short FlagZero = 0x10;

constexpr std::size_t PadChunkSize = 32;
constexpr std::size_t ScratchBufferSize = 512;
constexpr int MaxGeneratedDigits = 480;
constexpr std::size_t MaxSpecifierScanSteps = 1024;
constexpr int MaxPreSinkScanBytes = 16 * 1024 * 1024;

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

template <typename T>
std::size_t ReadGuestBlock(T* destination, const T* source, std::size_t maxUnits) {
    if (maxUnits == 0 || source == nullptr) return 0;
    const auto addr = reinterpret_cast<std::uintptr_t>(source);
    const std::size_t maxSafeUnits = (std::numeric_limits<std::uintptr_t>::max() - addr) / sizeof(T);
    std::size_t attempt = std::min(maxUnits, maxSafeUnits);
    while (attempt > 0) {
        if (CheckedCopyIn(destination, source, attempt * sizeof(T))) {
            return attempt;
        }
        attempt /= 2;
    }
    return 0;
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
    const auto* conv = localeconv_nid_no_patch();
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
    if (state.nchar < 0 || state.nchar > INT_MAX - count) return false;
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
    if (maxLen == 0) return 0;
    const bool checkBudget = maxLen < 0 || maxLen > MaxPreSinkScanBytes;
    const int scanLimit = checkBudget ? (MaxPreSinkScanBytes + 1) : maxLen;
    std::array<char, 256> chunk{};
    int length = 0;
    while (length < scanLimit) {
        const int remaining = scanLimit - length;
        const std::size_t want = static_cast<std::size_t>(std::min<int>(remaining, static_cast<int>(chunk.size())));
        const std::size_t got = ReadGuestBlock(chunk.data(), guestStr + length, want);
        if (got == 0) {
            throw std::invalid_argument(std::string(caller) + ": unreadable string argument");
        }
        if (const void* nul = std::memchr(chunk.data(), '\0', got)) {
            length += static_cast<int>(static_cast<const char*>(nul) - chunk.data());
            return length;
        }
        length += static_cast<int>(got);
    }
    if (checkBudget) {
        throw std::overflow_error(std::string(caller) + ": string scan exceeds budget");
    }
    return length;
}

class GuestCharReader {
public:
    GuestCharReader(const char* ptr, const char* caller) : cursor_(ptr), caller_(caller) {
        if (ptr == nullptr) {
            throw std::invalid_argument(std::string(caller_) + ": null format string");
        }
    }

    char Peek() {
        if (pos_ == len_ && !Refill()) {
            throw std::invalid_argument(std::string(caller_) + ": unreadable format string");
        }
        return buf_[pos_];
    }

    char Next() {
        const char ch = Peek();
        ++pos_;
        return ch;
    }

    bool EmitLiteralsUntilPercentOrEnd(DinkumPrintfState& state, bool& hitPercent) {
        hitPercent = false;
        for (;;) {
            if (pos_ == len_ && !Refill()) {
                throw std::invalid_argument(std::string(caller_) + ": unreadable format string");
            }
            const std::size_t start = pos_;
            while (pos_ < len_ && buf_[pos_] != '\0' && buf_[pos_] != '%') {
                ++pos_;
            }
            if (pos_ > start) {
                if (!EmitBytes(state, buf_.data() + start, static_cast<int>(pos_ - start))) {
                    return false;
                }
            }
            if (pos_ < len_) {
                if (buf_[pos_] == '%') {
                    ++pos_;
                    hitPercent = true;
                }
                return true;
            }
        }
    }

private:
    bool Refill() {
        const std::size_t got = ReadGuestBlock(buf_.data(), cursor_, buf_.size());
        if (got == 0) return false;
        cursor_ += got;
        pos_ = 0;
        len_ = got;
        return true;
    }

    const char* cursor_;
    const char* caller_;
    std::array<char, 256> buf_{};
    std::size_t pos_ = 0;
    std::size_t len_ = 0;
};

class GuestWideReader {
public:
    GuestWideReader(const char16_t* ptr, const char* caller) : cursor_(ptr), caller_(caller) {}

    char16_t Peek() {
        if (pos_ == len_ && !Refill()) {
            throw std::invalid_argument(std::string(caller_) + ": unreadable wide string");
        }
        return buf_[pos_];
    }

    char16_t Next() {
        const char16_t unit = Peek();
        ++pos_;
        return unit;
    }

private:
    bool Refill() {
        const std::size_t got = ReadGuestBlock(buf_.data(), cursor_, buf_.size());
        if (got == 0) return false;
        cursor_ += got;
        pos_ = 0;
        len_ = got;
        return true;
    }

    const char16_t* cursor_;
    const char* caller_;
    std::array<char16_t, 128> buf_{};
    std::size_t pos_ = 0;
    std::size_t len_ = 0;
};

int EncodeUtf8CodePoint(char (&out)[4], char32_t code) {
    if (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) code = 0xfffd;
    if (code < 0x80) {
        out[0] = static_cast<char>(code);
        return 1;
    }
    if (code < 0x800) {
        out[0] = static_cast<char>(0xc0 | (code >> 6));
        out[1] = static_cast<char>(0x80 | (code & 0x3f));
        return 2;
    }
    if (code < 0x10000) {
        out[0] = static_cast<char>(0xe0 | (code >> 12));
        out[1] = static_cast<char>(0x80 | ((code >> 6) & 0x3f));
        out[2] = static_cast<char>(0x80 | (code & 0x3f));
        return 3;
    }
    out[0] = static_cast<char>(0xf0 | (code >> 18));
    out[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3f));
    out[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3f));
    out[3] = static_cast<char>(0x80 | (code & 0x3f));
    return 4;
}

template <typename TCallback>
bool ForEachWideUtf8(const char16_t* pwc, int limit, const char* caller, TCallback&& onBytes) {
    if (limit == 0) return true;
    GuestWideReader reader(pwc, caller);
    long long total = 0;
    for (;;) {
        if (limit >= 0 && total >= limit) break;
        const char16_t unit = reader.Next();
        if (unit == 0) break;
        char32_t codePoint = unit;
        if (unit >= 0xd800 && unit <= 0xdbff) {
            if (limit >= 0 && total + 3 > limit) break;
            const char16_t trail = reader.Peek();
            if (trail >= 0xdc00 && trail <= 0xdfff) {
                reader.Next();
                codePoint = 0x10000 + ((static_cast<char32_t>(unit - 0xd800) << 10) | static_cast<char32_t>(trail - 0xdc00));
            }
        }
        char encoded[4];
        const int encLen = EncodeUtf8CodePoint(encoded, codePoint);
        if (limit >= 0 && total + encLen > limit) break;
        total += encLen;
        if (!onBytes(encoded, encLen)) return false;
    }
    return true;
}

void ApplyZeroWidthPad(DinkumPrintfState& state) {
    if ((state.flags & (FlagZero | FlagMinus)) != FlagZero) return;
    const long long total = static_cast<long long>(state.n0) + state.nz0 + state.n1 + state.nz1 + state.n2 + state.nz2;
    const long long pad = static_cast<long long>(state.width) - total;
    if (pad > 0 && pad <= static_cast<long long>(INT_MAX) - state.nz0) {
        state.nz0 += static_cast<int>(pad);
    }
}

struct ExactDecimalResult {
    std::string digits;
    int exponent = 0;
};

std::string WordsToDecimal(std::vector<std::uint32_t> words) {
    std::string text;
    while (!words.empty()) {
        std::uint64_t remainder = 0;
        for (std::size_t index = words.size(); index-- > 0;) {
            const std::uint64_t current = (remainder << 32) | words[index];
            words[index] = static_cast<std::uint32_t>(current / 1000000000u);
            remainder = current % 1000000000u;
        }
        while (!words.empty() && words.back() == 0) words.pop_back();
        std::string chunk = std::to_string(remainder);
        if (!words.empty()) chunk.insert(0, 9 - chunk.size(), '0');
        text.insert(0, chunk);
    }
    return text;
}

ExactDecimalResult FormatExactDecimalDigits(long double value, char lower, int prec) {
    int binExp = 0;
    const long double norm = std::frexp(value, &binExp);
    const auto mantissa = static_cast<std::uint64_t>(std::ldexp(norm, 64));
    const int tz = std::countr_zero(mantissa);
    const std::uint64_t sig = mantissa >> tz;
    const int exp2 = binExp - 64 + tz;

    if (lower == 'f' && binExp < 0) {
        const long long approxDecExp = static_cast<long long>(binExp) * 30103 / 100000;
        if (approxDecExp < -static_cast<long long>(prec) - 2) {
            return {};
        }
    }

    const int maxNeeded = std::min<int>(
        MaxGeneratedDigits,
        lower == 'e' ? (prec >= MaxGeneratedDigits ? MaxGeneratedDigits : prec + 1)
                     : (lower == 'g' ? prec : MaxGeneratedDigits));

    std::string digits;
    int decExp = 0;
    bool hasMoreNonZero = false;

    if (exp2 >= 0) {
        const auto word = static_cast<std::size_t>(exp2) / 32;
        const auto bit = static_cast<unsigned>(exp2) % 32;
        std::vector<std::uint32_t> words(word + 3, 0);
        for (std::size_t part = 0; part < 2; ++part) {
            const std::uint64_t shifted = ((sig >> (32 * part)) & 0xffffffffu) << bit;
            words[word + part] |= static_cast<std::uint32_t>(shifted);
            words[word + part + 1] |= static_cast<std::uint32_t>(shifted >> 32);
        }
        while (!words.empty() && words.back() == 0) words.pop_back();
        digits = WordsToDecimal(std::move(words));
        if (digits.empty()) return {};
        decExp = static_cast<int>(digits.size()) - 1;
    } else {
        const auto shift = static_cast<std::size_t>(-exp2);
        const std::uint64_t whole = shift >= 64 ? 0 : (sig >> shift);
        const std::string integer = whole != 0 ? std::to_string(whole) : std::string();
        const std::uint64_t remainder = shift >= 64 ? sig : (sig & ((std::uint64_t{1} << shift) - 1));
        std::vector<std::uint32_t> words(shift / 32 + 2, 0);
        words[0] = static_cast<std::uint32_t>(remainder);
        words[1] = static_cast<std::uint32_t>(remainder >> 32);
        const std::size_t top = shift / 32;
        const auto bit = static_cast<unsigned>(shift % 32);
        std::string fraction;
        bool remaining = remainder != 0;
        std::size_t firstNonZero = std::string::npos;
        const std::size_t targetSig = static_cast<std::size_t>(maxNeeded) + 2;
        while (remaining) {
            std::size_t sigSoFar = 0;
            if (!integer.empty()) {
                sigSoFar = integer.size() + fraction.size();
            } else if (firstNonZero != std::string::npos) {
                sigSoFar = fraction.size() - firstNonZero;
            }
            if (sigSoFar >= targetSig) break;
            std::uint64_t carry = 0;
            for (auto& word : words) {
                const std::uint64_t product = static_cast<std::uint64_t>(word) * 1000000000u + carry;
                word = static_cast<std::uint32_t>(product);
                carry = product >> 32;
            }
            const std::uint64_t window = (static_cast<std::uint64_t>(words[top + 1]) << 32) | words[top];
            const auto chunkVal = static_cast<std::uint32_t>(window >> bit);
            words[top + 1] = 0;
            words[top] &= bit == 0 ? 0 : (std::uint32_t{1} << bit) - 1;
            const std::string chunk = std::to_string(chunkVal);
            const std::size_t prevSize = fraction.size();
            fraction.append(9 - chunk.size(), '0');
            fraction.append(chunk);
            if (integer.empty() && firstNonZero == std::string::npos && chunkVal != 0) {
                firstNonZero = fraction.find_first_not_of('0', prevSize);
            }
            remaining = std::any_of(words.begin(), words.end(), [](std::uint32_t w) { return w != 0; });
        }
        hasMoreNonZero = remaining;
        if (!integer.empty()) {
            decExp = static_cast<int>(integer.size()) - 1;
            digits = integer + fraction;
        } else if (firstNonZero != std::string::npos) {
            decExp = -static_cast<int>(firstNonZero) - 1;
            digits = fraction.substr(firstNonZero);
        } else {
            return {};
        }
    }

    const long long want = lower == 'g'
        ? static_cast<long long>(prec)
        : (lower == 'e' ? static_cast<long long>(prec) + 1 : static_cast<long long>(decExp) + 1 + prec);

    if (want < 0) {
        return {};
    }
    const auto hasNonZeroAfter = [&](std::size_t start) {
        if (hasMoreNonZero) return true;
        for (std::size_t index = start; index < digits.size(); ++index) {
            if (digits[index] != '0') return true;
        }
        return false;
    };
    if (want == 0) {
        if (digits[0] > '5' || (digits[0] == '5' && hasNonZeroAfter(1))) {
            return {"1", decExp + 1};
        }
        return {};
    }
    const long long effectiveWant = std::min<long long>(want, MaxGeneratedDigits);
    if (effectiveWant < static_cast<long long>(digits.size())) {
        const auto cut = static_cast<std::size_t>(effectiveWant);
        const bool roundUp = digits[cut] > '5' ||
            (digits[cut] == '5' && (hasNonZeroAfter(cut + 1) || (((digits[cut - 1] - '0') & 1) != 0)));
        digits.resize(cut);
        if (roundUp) {
            bool carry = true;
            for (std::size_t index = digits.size(); index-- > 0;) {
                if (digits[index] != '9') {
                    ++digits[index];
                    carry = false;
                    break;
                }
                digits[index] = '0';
            }
            if (carry) {
                digits.insert(digits.begin(), '1');
                digits.pop_back();
                ++decExp;
            }
        }
    }

    while (digits.size() > 1 && digits.back() == '0') {
        digits.pop_back();
    }
    return {std::move(digits), decExp};
}

void FormatHexFloat(DinkumPrintfState& state, char code, long double value) {
    const bool upper = code == 'A';
    const char* hexDigits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    const char prefix[2] = {'0', upper ? 'X' : 'x'};
    if (!CheckedCopyOut(state.s, prefix, 2)) {
        throw std::invalid_argument("_Ldtob: unwritable buffer");
    }
    state.s += 2;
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
    if (!CheckedCopyOut(state.s, combined.data(), combined.size())) {
        throw std::invalid_argument("_Ldtob: unwritable buffer");
    }

    state.n1 = static_cast<int>(body.size());
    state.nz1 = extraZeros;
    state.n2 = static_cast<int>(expText.size());
    state.nz2 = 0;
    ApplyZeroWidthPad(state);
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
        long long fracPrecLong = isG ? (static_cast<long long>(prec) - 1 - xexp) : static_cast<long long>(prec);
        if (isG && !alternate) {
            while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
            const long long needed = static_cast<long long>(digits.size()) - 1 - xexp;
            fracPrecLong = std::max(0LL, std::min(fracPrecLong, needed));
        }
        if (fracPrecLong < 0 || fracPrecLong > INT_MAX) {
            throw std::overflow_error("_Genld: precision exceeds int range");
        }
        const int fracPrec = static_cast<int>(fracPrecLong);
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

    ApplyZeroWidthPad(state);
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
    if (!CheckedCopyOut(state.s, buffer.data() + index, static_cast<std::size_t>(state.n1))) {
        throw std::invalid_argument("_Litob: unwritable output buffer");
    }
    if (state.n1 < state.prec) {
        state.nz0 = state.prec - state.n1;
    }
    if (state.prec < 0 && (state.flags & (FlagZero | FlagMinus)) == FlagZero) {
        const long long pad = static_cast<long long>(state.width) - state.n0 - state.nz0 - state.n1;
        if (pad > 0 && pad <= static_cast<long long>(INT_MAX) - state.nz0) {
            state.nz0 += static_cast<int>(pad);
        }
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
        if (!CheckedCopyOut(state.s, text, 3)) {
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
        if (!CheckedCopyOut(state.s, text, 3)) {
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
        if (!CheckedCopyOut(state.s, &zero, 1)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        ApplyGenld(state, code, state.s, 1, 0);
        return;
    }

    const char lower = static_cast<char>(code | 0x20);
    const ExactDecimalResult rounded = FormatExactDecimalDigits(std::fabs(ldval), lower, state.prec);
    if (rounded.digits.empty()) {
        const char zero = '0';
        if (!CheckedCopyOut(state.s, &zero, 1)) {
            throw std::invalid_argument("_Ldtob: unwritable output buffer");
        }
        ApplyGenld(state, code, state.s, 1, 0);
        return;
    }

    const short nsig = static_cast<short>(std::min<std::size_t>(rounded.digits.size(), MaxGeneratedDigits));
    const short xexp = static_cast<short>(rounded.exponent);
    if (!CheckedCopyOut(state.s, rounded.digits.data(), static_cast<std::size_t>(nsig))) {
        throw std::invalid_argument("_Ldtob: unwritable output buffer");
    }
    ApplyGenld(state, code, state.s, nsig, xexp);
}

void FormatWideFieldIntoScratch(DinkumPrintfState& state, const char16_t* wstr, char* ac) {
    if (wstr == nullptr) {
        if (state.secure != 0) {
            throw std::invalid_argument("_Putfld: null wide string in secure mode");
        }
        static constexpr char NullText[] = "(null)";
        const int len = state.prec >= 0 ? std::min<int>(state.prec, 6) : 6;
        if (!CheckedCopyOut(ac, NullText, static_cast<std::size_t>(len))) {
            throw std::invalid_argument("_Putfld: unwritable scratch buffer");
        }
        state.n1 = len;
        return;
    }
    std::array<char, ScratchBufferSize> scratch{};
    std::size_t length = 0;
    const bool fit = ForEachWideUtf8(wstr, state.prec, "_Putfld", [&](const char* encoded, int encLen) {
        if (length + static_cast<std::size_t>(encLen) > ScratchBufferSize) {
            return false;
        }
        std::memcpy(scratch.data() + length, encoded, static_cast<std::size_t>(encLen));
        length += static_cast<std::size_t>(encLen);
        return true;
    });
    if (!fit) {
        throw std::invalid_argument("_Putfld: wide string exceeds scratch buffer");
    }
    if (!CheckedCopyOut(ac, scratch.data(), length)) {
        throw std::invalid_argument("_Putfld: unwritable scratch buffer");
    }
    state.n1 = static_cast<int>(length);
}

int PutWideStringImpl(DinkumPrintfState& state, const char16_t* pwc) {
    if (state.pfn == nullptr) {
        throw std::invalid_argument("_Putstr: null output callback");
    }
    const int limit = state.prec;
    if (pwc == nullptr) {
        if (state.secure != 0) return -1;
        static constexpr char NullText[] = "(null)";
        const int len = limit >= 0 ? std::min<int>(limit, 6) : 6;
        const long long fieldWidth = std::max<long long>(len, state.width);
        if (state.nchar < 0 || fieldWidth > static_cast<long long>(INT_MAX) - state.nchar) return -1;
        const int pad = state.width > len ? state.width - len : 0;
        if ((state.flags & FlagMinus) == 0 && pad > 0) {
            if (!EmitRepeated(state, ' ', pad)) return -1;
        }
        if (len > 0) {
            if (!EmitBytes(state, NullText, len)) return -1;
        }
        if ((state.flags & FlagMinus) != 0 && pad > 0) {
            if (!EmitRepeated(state, ' ', pad)) return -1;
        }
        return 0;
    }

    if ((state.flags & FlagMinus) == 0 && state.width > 0) {
        if (state.nchar < 0 || state.width > INT_MAX - state.nchar) return -1;
        int measured = 0;
        bool budgetExceeded = false;
        ForEachWideUtf8(pwc, limit, "_Putstr", [&](const char*, int encLen) {
            if (measured >= state.width) return false;
            if (encLen > MaxPreSinkScanBytes - measured) {
                budgetExceeded = true;
                return false;
            }
            measured += encLen;
            return measured < state.width;
        });
        if (budgetExceeded) return -1;
        if (measured < state.width) {
            const int pad = state.width - measured;
            if (!EmitRepeated(state, ' ', pad)) return -1;
        }
    }

    std::array<char, 256> outChunk{};
    int chunkLen = 0;
    long long emitted = 0;
    const auto flush = [&]() -> bool {
        if (chunkLen == 0) return true;
        if (!EmitBytes(state, outChunk.data(), chunkLen)) return false;
        chunkLen = 0;
        return true;
    };
    const bool ok = ForEachWideUtf8(pwc, limit, "_Putstr", [&](const char* encoded, int encLen) {
        if (state.nchar < 0 || encLen > INT_MAX - state.nchar - chunkLen) return false;
        if (chunkLen + encLen > static_cast<int>(outChunk.size())) {
            if (!flush()) return false;
        }
        std::memcpy(outChunk.data() + chunkLen, encoded, static_cast<std::size_t>(encLen));
        chunkLen += encLen;
        emitted += encLen;
        return true;
    });
    if (!ok || !flush()) return -1;

    if ((state.flags & FlagMinus) != 0 && emitted < state.width) {
        const int pad = static_cast<int>(state.width - emitted);
        if (state.nchar < 0 || pad > INT_MAX - state.nchar) return -1;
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
    const long long fieldWidth = std::max<long long>(total, state.width);
    if (state.nchar < 0 || fieldWidth > static_cast<long long>(INT_MAX) - state.nchar) {
        return -1;
    }
    const int pad = total < state.width ? static_cast<int>(state.width - total) : 0;

    if ((state.flags & FlagMinus) == 0 && pad > 0) {
        if (!EmitRepeated(state, ' ', pad)) return -1;
    }

    if (state.n0 > 0) {
        if (!EmitGuestBytes(state, ac, state.n0, "_Puttxt")) return -1;
    }
    if (state.nz0 > 0) {
        if (!EmitRepeated(state, '0', state.nz0)) return -1;
    }
    if (state.n1 > 0) {
        if (!EmitGuestBytes(state, state.s, state.n1, "_Puttxt")) return -1;
    }
    if (state.nz1 > 0) {
        if (!EmitRepeated(state, '0', state.nz1)) return -1;
    }
    if (state.n2 > 0) {
        const char* n2Ptr = state.s != nullptr ? state.s + state.n1 : nullptr;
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
    const bool needsArgs = code != '\0' && code != '%' && std::strchr("cdiouxXaAeEfFgGnpsS", code) != nullptr;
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
            char utf8[4];
            const int len = EncodeUtf8CodePoint(utf8, static_cast<char16_t>(wc));
            if (!CheckedCopyOut(ac, utf8, static_cast<std::size_t>(len))) {
                throw std::invalid_argument("_Putfld: unwritable scratch buffer");
            }
            state.n1 = len;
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
        state.s = ac + state.n0;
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
        state.s = ac + state.n0;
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
        state.s = ac + state.n0;
        FormatFloat(state, code);
        break;
    }
    case 'n': {
        void* target = FetchVaArg<void*>(localArgs, "_Putfld");
        if (state.secure != 0) {
            throw std::invalid_argument("_Putfld: %n disallowed in secure mode");
        }
        state.width = 0;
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
            FormatWideFieldIntoScratch(state, wstr, ac);
            break;
        }
        const char* str = FetchVaArg<const char*>(localArgs, "_Putfld");
        if (str == nullptr) {
            if (state.secure != 0) {
                throw std::invalid_argument("_Putfld: null string in secure mode");
            }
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
        FormatWideFieldIntoScratch(state, wstr, ac);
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
    GuestCharReader reader(fmt, "_Printf");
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

    for (;;) {
        bool hitPercent = false;
        if (!reader.EmitLiteralsUntilPercentOrEnd(state, hitPercent)) {
            return -1;
        }
        if (!hitPercent) break;

        if (reader.Peek() == '\0') {
            throw std::invalid_argument("_Printf: incomplete format conversion");
        }

        std::size_t specSteps = 0;
        state.flags = 0;
        for (;;) {
            const char ch = reader.Peek();
            if (ch == ' ') state.flags |= FlagSpace;
            else if (ch == '+') state.flags |= FlagPlus;
            else if (ch == '-') state.flags |= FlagMinus;
            else if (ch == '#') state.flags |= FlagHash;
            else if (ch == '0') state.flags |= FlagZero;
            else break;
            if (++specSteps > MaxSpecifierScanSteps) return -1;
            reader.Next();
        }

        state.width = 0;
        if (reader.Peek() == '*') {
            if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for width");
            reader.Next();
            state.width = FetchVaArg<int>(localArgs, "_Printf");
            if (state.width < 0) {
                state.flags |= FlagMinus;
                state.width = state.width == INT_MIN ? INT_MAX : -state.width;
            }
        } else {
            while (reader.Peek() >= '0' && reader.Peek() <= '9') {
                if (++specSteps > MaxSpecifierScanSteps) return -1;
                const int digit = reader.Next() - '0';
                if (state.width > (INT_MAX - digit) / 10) return -1;
                state.width = state.width * 10 + digit;
            }
        }

        state.prec = -1;
        if (reader.Peek() == '.') {
            reader.Next();
            if (reader.Peek() == '*') {
                if (!hasArgs) throw std::invalid_argument("_Printf: null va_list for precision");
                reader.Next();
                state.prec = FetchVaArg<int>(localArgs, "_Printf");
                if (state.prec < 0) state.prec = -1;
            } else {
                state.prec = 0;
                while (reader.Peek() >= '0' && reader.Peek() <= '9') {
                    if (++specSteps > MaxSpecifierScanSteps) return -1;
                    const int digit = reader.Next() - '0';
                    if (state.prec > (INT_MAX - digit) / 10) return -1;
                    state.prec = state.prec * 10 + digit;
                }
            }
        }

        state.qual = '\0';
        {
            const char first = reader.Peek();
            if (first != '\0' && std::strchr("hljztL", first) != nullptr) {
                reader.Next();
                if (first == 'h' && reader.Peek() == 'h') {
                    state.qual = 'b';
                    reader.Next();
                } else if (first == 'l' && reader.Peek() == 'l') {
                    state.qual = 'q';
                    reader.Next();
                } else {
                    state.qual = first;
                }
            }
        }

        if (reader.Peek() == '\0') {
            throw std::invalid_argument("_Printf: incomplete format conversion");
        }
        const char code = reader.Next();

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
        if (code != '\0' && code != '%' && std::strchr("cdiouxXaAeEfFgGnpsS", code) != nullptr && !hasArgs) {
            throw std::invalid_argument("_Printf: null va_list for conversion");
        }

        try {
            _Putfld_nid_postfix(&state, hasArgs ? &localArgs : nullptr, code, scratch.data());
        } catch (const std::overflow_error&) {
            return -1;
        }
        if (PutTextImpl(state, scratch.data()) < 0) return -1;
    }

    if (hasArgs && !CheckedCopyOut(ap, &localArgs, sizeof(localArgs))) {
        throw std::invalid_argument("_Printf: unwritable va_list");
    }
    return state.nchar;
}

}
