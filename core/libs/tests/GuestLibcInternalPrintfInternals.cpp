#include "prx/libSceLibcInternal/include/RuntimeInternals.hpp"
#include "prx/libc/include/GuestLongDouble.hpp"
#include <array>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr unsigned short FlagSpace = 0x01;
constexpr unsigned short FlagPlus = 0x02;
constexpr unsigned short FlagMinus = 0x04;
constexpr unsigned short FlagHash = 0x08;
constexpr unsigned short FlagZero = 0x10;

void Check(bool condition, const char* message, int line) {
    if (condition) return;
    std::fprintf(stderr, "printf internals test failed at line %d: %s\n", line, message);
    std::abort();
}

#define Require(cond, msg) Check((cond), (msg), __LINE__)

template <typename TFunc>
bool ThrowsPreservingErrno(TFunc&& fn) {
    errno = 73;
    try {
        fn();
    } catch (const std::invalid_argument&) {
        Require(errno == 73, "errno was not preserved on fault");
        return true;
    }
    return false;
}

template <typename TException, typename TFunc>
bool ThrowsTypePreservingErrno(TFunc&& fn) {
    errno = 73;
    try {
        fn();
    } catch (const TException&) {
        Require(errno == 73, "errno was not preserved on exception");
        return true;
    }
    return false;
}

struct CaptureSink {
    std::string text;
    int failAfter = -1;
    int calls = 0;
};

void* APS5_VABI CaptureCallback(void* arg, const char* data, std::size_t count) {
    auto* sink = static_cast<CaptureSink*>(arg);
    ++sink->calls;
    if (sink->failAfter >= 0 && sink->calls > sink->failAfter) {
        return nullptr;
    }
    sink->text.append(data, count);
    return sink;
}

std::string AssembleState(const DinkumPrintfState& state, const char* ac) {
    CaptureSink sink{};
    DinkumPrintfState copy = state;
    copy.pfn = CaptureCallback;
    copy.arg = &sink;
    copy.nchar = 0;
    const int rc = _Puttxt_nid_postfix(&copy, ac);
    Require(rc == 0, "AssembleState _Puttxt failed");
    Require(copy.nchar == static_cast<int>(sink.text.size()), "AssembleState nchar mismatch");
    return sink.text;
}

int APS5_VABI CallPrintf(CaptureSink* sink, int secure, const char* fmt, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, fmt);
#else
    std::va_list args;
    va_start(args, fmt);
#endif
    const int result = _Printf_nid_postfix(CaptureCallback, sink, fmt, reinterpret_cast<VaList*>(args), secure);
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

void APS5_VABI CallPutfld(DinkumPrintfState* state, char code, char* ac, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, ac);
#else
    std::va_list args;
    va_start(args, ac);
#endif
    _Putfld_nid_postfix(state, reinterpret_cast<VaList*>(args), code, ac);
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
}

void TestLitob() {
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = 123456;
        st.prec = -1;
        _Litob_nid_postfix(&st, 'd');
        Require(st.n1 == 6 && std::string(buf.data(), 6) == "123456", "_Litob decimal positive");
        Require(st.nz0 == 0, "_Litob decimal nz0");
    }
    {
        std::array<char, 64> buf{};
        buf[0] = '-';
        DinkumPrintfState st{};
        st.s = buf.data() + 1;
        st.n0 = 1;
        st.v.li = LLONG_MIN;
        st.prec = -1;
        _Litob_nid_postfix(&st, 'd');
        Require(std::string(buf.data(), static_cast<std::size_t>(st.n0 + st.n1)) == "-9223372036854775808", "_Litob LLONG_MIN");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = static_cast<long long>(0xdeadbeefULL);
        st.prec = -1;
        _Litob_nid_postfix(&st, 'x');
        Require(std::string(buf.data(), static_cast<std::size_t>(st.n1)) == "deadbeef", "_Litob lower hex");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = static_cast<long long>(0xCAFEBABEULL);
        st.prec = -1;
        _Litob_nid_postfix(&st, 'X');
        Require(std::string(buf.data(), static_cast<std::size_t>(st.n1)) == "CAFEBABE", "_Litob upper hex");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = 0755;
        st.prec = -1;
        _Litob_nid_postfix(&st, 'o');
        Require(std::string(buf.data(), static_cast<std::size_t>(st.n1)) == "755", "_Litob octal");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = 0;
        st.prec = 0;
        _Litob_nid_postfix(&st, 'd');
        Require(st.n1 == 0 && st.nz0 == 0, "_Litob zero with precision 0");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = 42;
        st.prec = 5;
        _Litob_nid_postfix(&st, 'u');
        Require(st.n1 == 2 && st.nz0 == 3, "_Litob precision zero padding");
        Require(AssembleState(st, buf.data()) == "00042", "_Litob precision assembled");
    }
    {
        std::array<char, 64> buf{};
        buf[0] = '+';
        DinkumPrintfState st{};
        st.s = buf.data() + 1;
        st.n0 = 1;
        st.v.li = 42;
        st.prec = -1;
        st.width = 6;
        st.flags = FlagZero;
        _Litob_nid_postfix(&st, 'd');
        Require(st.nz0 == 3, "_Litob width zero padding");
        Require(AssembleState(st, buf.data()) == "+00042", "_Litob width zero assembled");
    }
    {
        std::array<char, 64> buf{};
        DinkumPrintfState st{};
        st.s = buf.data();
        st.v.li = 42;
        st.prec = -1;
        st.width = 6;
        st.flags = FlagZero | FlagMinus;
        _Litob_nid_postfix(&st, 'd');
        Require(st.nz0 == 0, "_Litob left align suppresses zero padding");
        Require(AssembleState(st, buf.data()) == "42    ", "_Litob left align assembled");
    }
}

void TestGenld() {
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "12345", 5);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 4;
        _Genld_nid_postfix(&st, 'f', buf.data(), 5, 1);
        Require(AssembleState(st, buf.data()) == "12.3450", "_Genld fixed interior point");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "123", 3);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 5;
        _Genld_nid_postfix(&st, 'f', buf.data(), 3, -3);
        Require(AssembleState(st, buf.data()) == "0.00123", "_Genld fixed negative exponent");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "123", 3);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 2;
        _Genld_nid_postfix(&st, 'f', buf.data(), 3, 4);
        Require(AssembleState(st, buf.data()) == "12300.00", "_Genld fixed large positive exponent");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "1234", 4);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 5;
        _Genld_nid_postfix(&st, 'e', buf.data(), 4, 5);
        Require(AssembleState(st, buf.data()) == "1.23400e+05", "_Genld scientific lowercase");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "1234", 4);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 3;
        _Genld_nid_postfix(&st, 'E', buf.data(), 4, -12);
        Require(AssembleState(st, buf.data()) == "1.234E-12", "_Genld scientific uppercase negative exp");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "12000", 5);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 5;
        _Genld_nid_postfix(&st, 'g', buf.data(), 5, 1);
        Require(AssembleState(st, buf.data()) == "12", "_Genld g strips trailing zeros");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "12000", 5);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 5;
        st.flags = FlagHash;
        _Genld_nid_postfix(&st, 'g', buf.data(), 5, 1);
        Require(AssembleState(st, buf.data()) == "12.000", "_Genld #g preserves trailing zeros");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "5", 1);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = 4;
        _Genld_nid_postfix(&st, 'G', buf.data(), 1, -5);
        Require(AssembleState(st, buf.data()) == "5E-05", "_Genld G threshold below -4 uses exponent");
    }
    {
        std::array<char, 64> buf{};
        std::memcpy(buf.data(), "1", 1);
        DinkumPrintfState st{};
        st.s = buf.data();
        st.prec = INT_MAX;
        st.flags = FlagHash;
        Require(ThrowsTypePreservingErrno<std::overflow_error>([&] {
            _Genld_nid_postfix(&st, 'g', buf.data(), 1, -4);
        }), "_Genld fixed %#.*g overflow throws std::overflow_error");
    }
}

void TestLdtob() {
    const auto formatLd = [](long double val, char code, int prec, unsigned short flags = 0, int width = 0, char sign = '\0') {
        std::array<char, 512> buf{};
        DinkumPrintfState st{};
        st.prec = prec;
        st.flags = flags;
        st.width = width;
        if (sign != '\0') {
            buf[0] = sign;
            st.n0 = 1;
        }
        st.s = buf.data() + st.n0;
        LibcDetail::GuestLongDoubleStore(st.v.ld, val);
        _Ldtob_nid_postfix(&st, code);
        return AssembleState(st, buf.data());
    };

    Require(formatLd(0.0L, 'f', 2) == "0.00", "_Ldtob 0.00");
    Require(formatLd(0.0L, 'f', 2, 0, 0, '-') == "-0.00", "_Ldtob -0.00");
    Require(formatLd(3.14159265L, 'f', 4) == "3.1416", "_Ldtob rounding f");
    Require(formatLd(9.999L, 'f', 2) == "10.00", "_Ldtob carry-out rounding");
    Require(formatLd(1234.5L, 'e', 3) == "1.234e+03", "_Ldtob e format round to even");
    Require(formatLd(1235.5L, 'e', 3) == "1.236e+03", "_Ldtob e format round odd tie up");
    Require(formatLd(1234.5L, 'E', 2) == "1.23E+03", "_Ldtob E format");
    Require(formatLd(0.000123L, 'g', 4) == "0.000123", "_Ldtob g fixed");
    Require(formatLd(0.0000123L, 'g', 4) == "1.23e-05", "_Ldtob g scientific");
    Require(formatLd(1.5L, 'a', -1) == "0x1.8p+0", "_Ldtob hex float 1.5");
    Require(formatLd(1.5L, 'a', -1, FlagZero, 11, '-') == "-0x001.8p+0", "_Ldtob negative hex float zero pad");
    Require(formatLd(1.5L, 'A', 3) == "0X1.800P+0", "_Ldtob hex float uppercase precision");
    Require(formatLd(0.0L, 'a', -1) == "0x0p+0", "_Ldtob hex float 0");
    Require(formatLd(1.75L, 'a', 0) == "0x1p+1", "_Ldtob hex float round carry");
    Require(formatLd(std::numeric_limits<long double>::quiet_NaN(), 'f', -1) == "nan", "_Ldtob nan");
    Require(formatLd(std::numeric_limits<long double>::quiet_NaN(), 'F', -1) == "NAN", "_Ldtob NAN");
    Require(formatLd(std::numeric_limits<long double>::infinity(), 'e', -1) == "inf", "_Ldtob inf");
    Require(formatLd(std::numeric_limits<long double>::infinity(), 'E', -1, 0, 0, '-') == "-INF", "_Ldtob -INF");
    Require(formatLd(0x1p-65L, 'f', 65) == "0.00000000000000000002710505431213761085018632002174854278564453125", "_Ldtob exact 0x1p-65 %.65f");
    {
        const std::string p1000 = formatLd(0x1p1000L, 'f', 6);
        Require(p1000.size() == 309, "_Ldtob 0x1p1000 %f length");
        Require(p1000.substr(0, 20) == "10715086071862673209", "_Ldtob 0x1p1000 %f prefix");
        Require(p1000.substr(p1000.size() - 15) == "68069376.000000", "_Ldtob 0x1p1000 %f exact suffix");
    }
    {
        const std::string p1600 = formatLd(0x1p1600L, 'f', 6);
        Require(p1600.size() == 489, "_Ldtob 0x1p1600 %f length");
        Require(p1600.substr(p1600.size() - 14) == "4645400.000000", "_Ldtob 0x1p1600 rounds at 480-digit cap");
    }
}

void TestPutfld() {
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.flags = FlagPlus;
        st.prec = -1;
        CallPutfld(&st, 'd', buf.data(), 42);
        Require(AssembleState(st, buf.data()) == "+42", "_Putfld %+d");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.flags = FlagHash;
        st.prec = -1;
        CallPutfld(&st, 'x', buf.data(), 0x2au);
        Require(AssembleState(st, buf.data()) == "0x2a", "_Putfld %#x");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.flags = FlagHash;
        st.prec = 0;
        CallPutfld(&st, 'o', buf.data(), 0u);
        Require(AssembleState(st, buf.data()) == "0", "_Putfld %#.0o with 0");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.flags = FlagHash;
        st.prec = 4;
        CallPutfld(&st, 'o', buf.data(), 7u);
        Require(AssembleState(st, buf.data()) == "0007", "_Putfld %#.4o with 7");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.flags = FlagHash;
        st.prec = -1;
        CallPutfld(&st, 'o', buf.data(), 7u);
        Require(AssembleState(st, buf.data()) == "07", "_Putfld %#o with 7");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = 3;
        CallPutfld(&st, 's', buf.data(), "abcdef");
        Require(AssembleState(st, buf.data()) == "abc", "_Putfld %.3s");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        st.nchar = 17;
        int written = 0;
        CallPutfld(&st, 'n', buf.data(), &written);
        Require(written == 17, "_Putfld %n");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        CallPutfld(&st, 'p', buf.data(), reinterpret_cast<void*>(0x1234abcdULL));
        Require(AssembleState(st, buf.data()) == "1234abcd", "_Putfld %p");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        st.qual = 'l';
        CallPutfld(&st, 'c', buf.data(), 0xd800u);
        Require(AssembleState(st, buf.data()) == "\xEF\xBF\xBD", "_Putfld %lc lone surrogate becomes U+FFFD");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        st.secure = 1;
        const char* nullStr = nullptr;
        Require(ThrowsPreservingErrno([&] { CallPutfld(&st, 's', buf.data(), nullStr); }), "_Putfld secure null %s");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        st.qual = 'l';
        st.secure = 1;
        const char16_t* nullWstr = nullptr;
        Require(ThrowsPreservingErrno([&] { CallPutfld(&st, 's', buf.data(), nullWstr); }), "_Putfld secure null %ls");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        st.secure = 1;
        const char16_t* nullWstr = nullptr;
        Require(ThrowsPreservingErrno([&] { CallPutfld(&st, 'S', buf.data(), nullWstr); }), "_Putfld secure null %S");
    }
    {
        std::array<char, 512> buf{};
        std::vector<char16_t> longWide(600, u'x');
        longWide.push_back(0);
        DinkumPrintfState st{};
        st.prec = -1;
        st.qual = 'l';
        Require(ThrowsPreservingErrno([&] { CallPutfld(&st, 's', buf.data(), longWide.data()); }), "_Putfld %ls rejects scratch overflow");
    }
    {
        std::array<char, 512> buf{};
        std::vector<char16_t> longWide(600, u'y');
        longWide.push_back(0);
        DinkumPrintfState st{};
        st.prec = -1;
        Require(ThrowsPreservingErrno([&] { CallPutfld(&st, 'S', buf.data(), longWide.data()); }), "_Putfld %S rejects scratch overflow");
    }
    {
        std::array<char, 128> buf{};
        DinkumPrintfState st{};
        st.prec = -1;
        _Putfld_nid_postfix(&st, nullptr, '\0', buf.data());
        Require(st.n0 == 0 && st.n1 == 2 && st.s == buf.data(), "_Putfld NUL code with null va_list");
        Require(buf[0] == '%' && buf[1] == '\0', "_Putfld NUL code literal output");
    }
}

void TestPutstr() {
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        st.width = 8;
        const char16_t wide[] = u"hi";
        Require(_Putstr_nid_postfix(&st, wide) == 0, "_Putstr right pad");
        Require(sink.text == "      hi" && st.nchar == 8, "_Putstr right pad output");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        st.width = 6;
        st.flags = FlagMinus;
        const char16_t wide[] = u"ok";
        Require(_Putstr_nid_postfix(&st, wide) == 0, "_Putstr left pad");
        Require(sink.text == "ok    " && st.nchar == 6, "_Putstr left pad output");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = 4;
        const char16_t wide[] = {u'A', 0x00E9, 0xD83D, 0xDE00, 0};
        Require(_Putstr_nid_postfix(&st, wide) == 0, "_Putstr UTF-8 boundary");
        Require(sink.text == "A\xC3\xA9" && st.nchar == 3, "_Putstr does not split 4-byte surrogate");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        Require(_Putstr_nid_postfix(&st, nullptr) == 0, "_Putstr null non-secure");
        Require(sink.text == "(null)", "_Putstr null text");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        st.secure = 1;
        Require(_Putstr_nid_postfix(&st, nullptr) == -1, "_Putstr null secure fails");
    }
    {
        CaptureSink sink{};
        sink.failAfter = 0;
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        const char16_t wide[] = u"abc";
        Require(_Putstr_nid_postfix(&st, wide) == -1, "_Putstr callback failure");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        const char16_t loneHigh[] = {0xD800, 0};
        Require(_Putstr_nid_postfix(&st, loneHigh) == 0, "_Putstr lone high surrogate");
        Require(sink.text == "\xEF\xBF\xBD", "_Putstr lone high surrogate replaced with U+FFFD");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        const char16_t loneLow[] = {0xDC00, u'A', 0};
        Require(_Putstr_nid_postfix(&st, loneLow) == 0, "_Putstr lone low surrogate");
        Require(sink.text == "\xEF\xBF\xBD" "A", "_Putstr lone low surrogate replaced with U+FFFD");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        const char16_t validPair[] = {0xD83D, 0xDE00, 0};
        Require(_Putstr_nid_postfix(&st, validPair) == 0, "_Putstr valid surrogate pair");
        Require(sink.text == "\xF0\x9F\x98\x80", "_Putstr valid surrogate pair decoded");
    }
    {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = 0;
        st.width = 3;
        Require(_Putstr_nid_postfix(&st, reinterpret_cast<const char16_t*>(0x10)) == 0, "_Putstr %.0ls does not read pointer");
        Require(sink.text == "   " && st.nchar == 3, "_Putstr %.0ls width padding");
    }
    {
        std::vector<char16_t> longWide(1024, u'Z');
        longWide.push_back(0);
        const std::string expected(1024, 'Z');
        {
            CaptureSink sink{};
            DinkumPrintfState st{};
            st.pfn = CaptureCallback;
            st.arg = &sink;
            st.prec = -1;
            Require(_Putstr_nid_postfix(&st, longWide.data()) == 0, "_Putstr long unpadded");
            Require(sink.text == expected && st.nchar == 1024, "_Putstr long unpadded output");
        }
        {
            CaptureSink sink{};
            DinkumPrintfState st{};
            st.pfn = CaptureCallback;
            st.arg = &sink;
            st.prec = -1;
            st.width = 1028;
            Require(_Putstr_nid_postfix(&st, longWide.data()) == 0, "_Putstr long right pad");
            Require(sink.text == "    " + expected && st.nchar == 1028, "_Putstr long right pad output");
        }
        {
            CaptureSink sink{};
            DinkumPrintfState st{};
            st.pfn = CaptureCallback;
            st.arg = &sink;
            st.prec = -1;
            st.width = 1028;
            st.flags = FlagMinus;
            Require(_Putstr_nid_postfix(&st, longWide.data()) == 0, "_Putstr long left pad");
            Require(sink.text == expected + "    " && st.nchar == 1028, "_Putstr long left pad output");
        }
    }
}

void TestPuttxt() {
    {
        CaptureSink sink{};
        std::array<char, 32> ac{};
        std::memcpy(ac.data(), "-1.2e+03", 8);
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = ac.data() + 1;
        st.n0 = 1;
        st.nz0 = 2;
        st.n1 = 3;
        st.nz1 = 1;
        st.n2 = 4;
        st.nz2 = 0;
        st.width = 13;
        Require(_Puttxt_nid_postfix(&st, ac.data()) == 0, "_Puttxt all segments");
        Require(sink.text == "  -001.20e+03" && st.nchar == 13, "_Puttxt all segments output");
    }
    {
        CaptureSink sink{};
        const char prefix[] = "-0x";
        const char body[] = "1.8p+2";
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = const_cast<char*>(body);
        st.n0 = 3;
        st.nz0 = 2;
        st.n1 = 3;
        st.nz1 = 1;
        st.n2 = 3;
        st.nz2 = 0;
        st.width = 14;
        Require(_Puttxt_nid_postfix(&st, prefix) == 0, "_Puttxt distinct ac and px->s buffers");
        Require(sink.text == "  -0x001.80p+2" && st.nchar == 14, "_Puttxt distinct ac and px->s output");
    }
    {
        CaptureSink sink{};
        const char body[] = "xy";
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = const_cast<char*>(body);
        st.n0 = 0;
        st.n1 = 2;
        Require(_Puttxt_nid_postfix(&st, nullptr) == 0, "_Puttxt null ac allowed when n0 is 0");
        Require(sink.text == "xy" && st.nchar == 2, "_Puttxt null ac output");
    }
    {
        CaptureSink sink{};
        const char prefix[] = "-";
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = nullptr;
        st.n0 = 1;
        st.nz0 = 2;
        Require(_Puttxt_nid_postfix(&st, prefix) == 0, "_Puttxt null s allowed when n1 and n2 are 0");
        Require(sink.text == "-00" && st.nchar == 3, "_Puttxt null s output");
    }
    {
        CaptureSink sink{};
        sink.failAfter = 1;
        std::array<char, 16> ac{};
        std::memcpy(ac.data(), "+99", 3);
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = ac.data() + 1;
        st.n0 = 1;
        st.n1 = 2;
        Require(_Puttxt_nid_postfix(&st, ac.data()) == -1, "_Puttxt callback failure");
    }
    {
        CaptureSink sink{};
        std::array<char, 16> ac{};
        std::memcpy(ac.data(), "abcd", 4);
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = ac.data();
        st.nchar = INT_MAX - 2;
        st.n1 = 4;
        Require(_Puttxt_nid_postfix(&st, ac.data()) == -1, "_Puttxt rejects overflow before callback");
        Require(sink.calls == 0, "_Puttxt overflow did not invoke callback");
    }
    {
        CaptureSink sink{};
        std::array<char, 16> ac{};
        std::memcpy(ac.data(), "0.", 2);
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = ac.data();
        st.n1 = 2;
        st.nz1 = INT_MAX;
        Require(_Puttxt_nid_postfix(&st, ac.data()) == -1, "_Puttxt rejects total > INT_MAX before callback");
        Require(sink.calls == 0, "_Puttxt total overflow did not invoke callback");
    }
    {
        CaptureSink sink{};
        std::array<char, 16> ac{};
        std::memcpy(ac.data(), "x", 1);
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.s = ac.data();
        st.nchar = INT_MAX - 2;
        st.n1 = 1;
        st.width = 5;
        Require(_Puttxt_nid_postfix(&st, ac.data()) == -1, "_Puttxt rejects width overflow before callback");
        Require(sink.calls == 0, "_Puttxt width overflow did not invoke callback");
    }
}

void TestPrintf() {
    {
        CaptureSink sink{};
        int countAt = 0;
        const char16_t wide[] = u"W";
        const int rc = CallPrintf(&sink, 0, "A=%+05d B=%#x C=%.2f D=%*.*s E=%ls F=%% %nG=%lld",
            7, 0x1au, 2.5, -5, 2, "hello", wide, &countAt, -9000000000LL);
        Require(rc == static_cast<int>(sink.text.size()), "_Printf return count");
        Require(sink.text == "A=+0007 B=0x1a C=2.50 D=he    E=W F=% G=-9000000000", "_Printf full format output");
        Require(countAt == 38, "_Printf %n count");
    }
    {
        CaptureSink sink{};
        const int rc = CallPrintf(&sink, 0, "a=%a g=%.3g ld=%.2Lf hh=%hhd h=%hu",
            1.5, 12345.0, 3.25L, static_cast<int>(0x1ff), static_cast<unsigned int>(0x10005u));
        Require(rc == static_cast<int>(sink.text.size()), "_Printf float and short qualifiers return count");
        Require(sink.text == "a=0x1.8p+0 g=1.23e+04 ld=3.25 hh=-1 h=5", "_Printf float and short qualifiers output");
    }
    {
        CaptureSink sink{};
        int count = -1;
        const int rc = CallPrintf(&sink, 0, "abc%5n", &count);
        Require(rc == 3, "_Printf abc%5n return count");
        Require(sink.text == "abc", "_Printf abc%5n does not emit width padding");
        Require(count == 3, "_Printf abc%5n stores 3");
    }
    {
        CaptureSink sink{};
        int dummy = 0;
        Require(CallPrintf(&sink, 1, "x%n", &dummy) == -1, "_Printf secure rejects %n");
    }
    {
        CaptureSink sink{};
        const char* nullStr = nullptr;
        Require(CallPrintf(&sink, 1, "%s", nullStr) == -1, "_Printf secure rejects null %s");
    }
    {
        CaptureSink sink{};
        sink.failAfter = 0;
        Require(CallPrintf(&sink, 0, "hello") == -1, "_Printf callback failure");
    }
    {
        CaptureSink sink{};
        const int rc = CallPrintf(&sink, 0, "%.65f", 0x1p-65);
        Require(rc == 67, "_Printf 0x1p-65 %.65f length");
        Require(sink.text == "0.00000000000000000002710505431213761085018632002174854278564453125", "_Printf 0x1p-65 %.65f exact");
    }
    {
        CaptureSink sink{};
        const int rc = CallPrintf(&sink, 0, "%f", 0x1p1000);
        Require(rc == 309, "_Printf 0x1p1000 %f length");
        Require(sink.text.size() == 309 && sink.text.substr(sink.text.size() - 15) == "68069376.000000", "_Printf 0x1p1000 %f ends in 68069376.000000");
    }
    {
        CaptureSink sink{};
        const int rc = CallPrintf(&sink, 0, "%Lf", 0x1p1600L);
        Require(rc == 489, "_Printf 0x1p1600L %Lf length");
        Require(sink.text.size() == 489 && sink.text.substr(sink.text.size() - 14) == "4645400.000000", "_Printf 0x1p1600L %Lf rounds at cap");
    }
    {
        CaptureSink sink{};
        const std::string manyFlags = "%" + std::string(1100, '+') + "d";
        Require(CallPrintf(&sink, 0, manyFlags.c_str(), 1) == -1, "_Printf rejects excessive repeated flags");
        Require(sink.calls == 0, "_Printf excessive repeated flags did not invoke callback");
    }
    {
        CaptureSink sink{};
        const std::string manyPrecZeros = "%." + std::string(1100, '0') + "d";
        Require(CallPrintf(&sink, 0, manyPrecZeros.c_str(), 1) == -1, "_Printf rejects excessive precision zeros");
        Require(sink.calls == 0, "_Printf excessive precision zeros did not invoke callback");
    }
    {
        CaptureSink sink{};
        std::string hugeNarrow(16u * 1024u * 1024u + 16u, 'a');
        Require(CallPrintf(&sink, 0, "%s", hugeNarrow.c_str()) == -1, "_Printf rejects narrow %s exceeding pre-sink scan budget");
        Require(sink.calls == 0, "_Printf oversized narrow %s did not invoke callback");
    }
    {
        CaptureSink sink{};
        std::u16string hugeWide(16u * 1024u * 1024u + 16u, u'a');
        Require(CallPrintf(&sink, 0, "%20000000ls", hugeWide.c_str()) == -1, "_Printf rejects right-aligned %ls exceeding pre-sink scan budget");
        Require(sink.calls == 0, "_Printf oversized right-aligned %ls did not invoke callback");
    }
    {
        CaptureSink sink{};
        Require(CallPrintf(&sink, 0, "%+0.*f", INT_MAX, 0.0) == -1, "_Printf %+0.*f INT_MAX returns -1");
        Require(sink.calls == 0, "_Printf %+0.*f INT_MAX did not invoke callback");
    }
    {
        CaptureSink sink{};
        Require(CallPrintf(&sink, 0, "%+0.*a", INT_MAX, 0.0) == -1, "_Printf %+0.*a INT_MAX returns -1");
        Require(sink.calls == 0, "_Printf %+0.*a INT_MAX did not invoke callback");
    }
    {
        CaptureSink sink{};
        Require(CallPrintf(&sink, 0, "%#.*g", INT_MAX, 1e-4) == -1, "_Printf %#.*g INT_MAX returns -1");
        Require(sink.calls == 0, "_Printf %#.*g INT_MAX did not invoke callback");
    }
#ifndef _WIN32
    {
        const long pageSizeLong = sysconf(_SC_PAGESIZE);
        Require(pageSizeLong > 0, "valid page size");
        const auto pageSize = static_cast<std::size_t>(pageSizeLong);
        void* region = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(region != MAP_FAILED, "mmap guard region");
        Require(mprotect(static_cast<char*>(region) + pageSize, pageSize, PROT_NONE) == 0, "mprotect guard page");

        char* narrowEnd = static_cast<char*>(region) + pageSize - 4;
        std::memcpy(narrowEnd, "abc", 4);
        {
            CaptureSink sink{};
            const int rc = CallPrintf(&sink, 0, "%s", narrowEnd);
            Require(rc == 3 && sink.text == "abc", "_Printf narrow %s at page boundary");
        }
        {
            char* exactFmt = static_cast<char*>(region) + pageSize - 3;
            std::memcpy(exactFmt, "hi", 3);
            CaptureSink sink{};
            const int rc = CallPrintf(&sink, 0, exactFmt);
            Require(rc == 2 && sink.text == "hi", "_Printf format string at page boundary");
        }
        {
            auto* wideExact = reinterpret_cast<char16_t*>(static_cast<char*>(region) + pageSize - 4);
            wideExact[0] = u'A';
            wideExact[1] = u'B';
            CaptureSink sink{};
            const int rc = CallPrintf(&sink, 0, "%.2ls", wideExact);
            Require(rc == 2 && sink.text == "AB", "_Printf %.2ls at page boundary without NUL");
        }
        {
            auto* wideExact = reinterpret_cast<char16_t*>(static_cast<char*>(region) + pageSize - 4);
            wideExact[0] = u'A';
            wideExact[1] = 0x00E9;
            CaptureSink sink{};
            const int rc = CallPrintf(&sink, 0, "%.3ls", wideExact);
            Require(rc == 3 && sink.text == "A\xC3\xA9", "_Printf %.3ls multi-byte at page boundary without NUL");
        }
        Require(munmap(region, pageSize * 2) == 0, "munmap guard region");
    }
#endif
}

void TestFaultGuards() {
    auto* invalidPtr = reinterpret_cast<void*>(0x10);

    Require(ThrowsPreservingErrno([&] { _Litob_nid_postfix(nullptr, 'd'); }), "_Litob null state");
    Require(ThrowsPreservingErrno([&] { _Litob_nid_postfix(static_cast<DinkumPrintfState*>(invalidPtr), 'd'); }), "_Litob invalid state");
    Require(ThrowsPreservingErrno([&] {
        DinkumPrintfState st{};
        st.s = static_cast<char*>(invalidPtr);
        st.v.li = 5;
        st.prec = -1;
        _Litob_nid_postfix(&st, 'd');
    }), "_Litob invalid output buffer");

    Require(ThrowsPreservingErrno([&] { _Genld_nid_postfix(nullptr, 'f', nullptr, 1, 0); }), "_Genld null state");
    Require(ThrowsPreservingErrno([&] {
        DinkumPrintfState st{};
        _Genld_nid_postfix(&st, 'f', static_cast<char*>(invalidPtr), 1, 0);
    }), "_Genld invalid digit buffer");

    Require(ThrowsPreservingErrno([&] { _Ldtob_nid_postfix(nullptr, 'f'); }), "_Ldtob null state");
    Require(ThrowsPreservingErrno([&] {
        DinkumPrintfState st{};
        st.s = static_cast<char*>(invalidPtr);
        _Ldtob_nid_postfix(&st, 'f');
    }), "_Ldtob invalid output buffer");

    Require(ThrowsPreservingErrno([&] { _Putfld_nid_postfix(nullptr, nullptr, 'd', nullptr); }), "_Putfld null state");
    Require(ThrowsPreservingErrno([&] {
        DinkumPrintfState st{};
        std::array<char, 32> ac{};
        _Putfld_nid_postfix(&st, static_cast<VaList*>(invalidPtr), 'd', ac.data());
    }), "_Putfld invalid va_list");

    Require(ThrowsPreservingErrno([&] { _Putstr_nid_postfix(nullptr, u"x"); }), "_Putstr null state");
    Require(ThrowsPreservingErrno([&] {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.prec = -1;
        _Putstr_nid_postfix(&st, static_cast<const char16_t*>(invalidPtr));
    }), "_Putstr invalid wide string");

    Require(ThrowsPreservingErrno([&] { _Puttxt_nid_postfix(nullptr, nullptr); }), "_Puttxt null state");
    Require(ThrowsPreservingErrno([&] {
        CaptureSink sink{};
        DinkumPrintfState st{};
        st.pfn = CaptureCallback;
        st.arg = &sink;
        st.n1 = 4;
        st.s = static_cast<char*>(invalidPtr);
        _Puttxt_nid_postfix(&st, static_cast<const char*>(invalidPtr));
    }), "_Puttxt invalid segment pointer");

    Require(ThrowsPreservingErrno([&] { _Printf_nid_postfix(nullptr, nullptr, "hi", nullptr, 0); }), "_Printf null callback");
    Require(ThrowsPreservingErrno([&] {
        CaptureSink sink{};
        _Printf_nid_postfix(CaptureCallback, &sink, nullptr, nullptr, 0);
    }), "_Printf null format");
    Require(ThrowsPreservingErrno([&] {
        CaptureSink sink{};
        _Printf_nid_postfix(CaptureCallback, &sink, static_cast<const char*>(invalidPtr), nullptr, 0);
    }), "_Printf invalid format");
}

}

int main() {
    TestLitob();
    TestGenld();
    TestLdtob();
    TestPutfld();
    TestPutstr();
    TestPuttxt();
    TestPrintf();
    TestFaultGuards();
    return 0;
}
