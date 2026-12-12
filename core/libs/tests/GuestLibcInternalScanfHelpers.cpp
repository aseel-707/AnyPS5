#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libSceLibcInternal/include/ScanfHelpers.hpp"
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "libc internal scanf helpers test failed: %s\n", message);
    std::abort();
}

template <typename TBody>
bool ThrowsInvalidArgument(TBody&& body) {
    try {
        body();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

class GuardPages {
    char* allocation = nullptr;
    std::size_t pageSize = 0;
    std::size_t totalBytes = 0;
public:
    GuardPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        totalBytes = pageSize * 3;
        allocation = static_cast<char*>(VirtualAlloc(nullptr, totalBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(allocation != nullptr, "allocate guard pages");
        DWORD previous = 0;
        Require(VirtualProtect(allocation + pageSize, pageSize, PAGE_READONLY, &previous) != 0, "protect readonly page");
        Require(VirtualProtect(allocation + pageSize * 2, pageSize, PAGE_NOACCESS, &previous) != 0, "protect guard page");
#else
        const long page = sysconf(_SC_PAGESIZE);
        Require(page > 0, "page size");
        pageSize = static_cast<std::size_t>(page);
        totalBytes = pageSize * 3;
        void* mapped = mmap(nullptr, totalBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "allocate guard pages");
        allocation = static_cast<char*>(mapped);
        Require(mprotect(allocation + pageSize, pageSize, PROT_READ) == 0, "protect readonly page");
        Require(mprotect(allocation + pageSize * 2, pageSize, PROT_NONE) == 0, "protect guard page");
#endif
    }

    ~GuardPages() {
#ifdef _WIN32
        Require(VirtualFree(allocation, 0, MEM_RELEASE) != 0, "release guard pages");
#else
        Require(munmap(allocation, totalBytes) == 0, "release guard pages");
#endif
    }

    GuardPages(const GuardPages&) = delete;
    GuardPages& operator=(const GuardPages&) = delete;

    char* WritablePage() { return allocation; }
    char* ReadOnlyPage() { return allocation + pageSize; }
    char* NoAccessPage() { return allocation + pageSize * 2; }
    std::size_t PageSize() const { return pageSize; }
};

struct StringSource {
    const char* data;
    std::size_t length;
    std::size_t pos;
    int ungetCalls;
    int lastUngetChar;
};

int APS5_VABI StringScanCallback(void* arg, int ch, int getFlag) {
    auto* src = static_cast<StringSource*>(arg);
    if (getFlag != 0) {
        if (src->pos >= src->length) {
            return EOF;
        }
        return static_cast<unsigned char>(src->data[src->pos++]);
    }
    ++src->ungetCalls;
    src->lastUngetChar = ch;
    if (ch != EOF && src->pos > 0) {
        --src->pos;
    }
    return ch;
}

struct FakeVaStorage {
    std::array<std::uint64_t, 6> gpSlots{};
    std::vector<std::uint64_t> overflowSlots;
    VaList va{};

    void Init(std::initializer_list<std::uint64_t> args) {
        gpSlots.fill(0);
        overflowSlots.clear();
        std::size_t index = 0;
        for (const std::uint64_t value : args) {
            if (index < gpSlots.size()) {
                gpSlots[index] = value;
            } else {
                overflowSlots.push_back(value);
            }
            ++index;
        }
        va.gp_offset = 0;
        va.fp_offset = 48;
        va.reg_save_area = gpSlots.data();
        va.overflow_arg_area = overflowSlots.empty() ? nullptr : overflowSlots.data();
    }
};

std::uint64_t PtrArg(const void* ptr) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(ptr));
}

DinkumScanfState MakeState(StringSource& src, FakeVaStorage& vaStorage, const char* fmt) {
    DinkumScanfState st{};
    st.pfn = &StringScanCallback;
    st.arg = &src;
    st.va = vaStorage.va;
    st.s = fmt;
    st.nchar = 0;
    st.nget = std::numeric_limits<int>::max();
    st.width = 0;
    st.prec = 0;
    st.noconv = '\0';
    st.qual = '\0';
    st.stored = 0;
    st.secure = 0;
    st.sep = '\0';
    return st;
}

void TestStructLayout() {
    Require(sizeof(DinkumScanfState) == 80, "sizeof(DinkumScanfState) == 80");
    Require(offsetof(DinkumScanfState, pfn) == 0, "offsetof pfn");
    Require(offsetof(DinkumScanfState, arg) == 8, "offsetof arg");
    Require(offsetof(DinkumScanfState, va) == 16, "offsetof va");
    Require(offsetof(DinkumScanfState, s) == 40, "offsetof s");
    Require(offsetof(DinkumScanfState, nchar) == 48, "offsetof nchar");
    Require(offsetof(DinkumScanfState, nget) == 52, "offsetof nget");
    Require(offsetof(DinkumScanfState, width) == 56, "offsetof width");
    Require(offsetof(DinkumScanfState, prec) == 64, "offsetof prec");
    Require(offsetof(DinkumScanfState, noconv) == 72, "offsetof noconv");
    Require(offsetof(DinkumScanfState, qual) == 73, "offsetof qual");
    Require(offsetof(DinkumScanfState, stored) == 74, "offsetof stored");
    Require(offsetof(DinkumScanfState, secure) == 75, "offsetof secure");
    Require(offsetof(DinkumScanfState, sep) == 76, "offsetof sep");
}

void TestGetInt() {
    {
        const char input[] = "-42rest";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int32_t out = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "d");
        const int rc = _Getint_nid_postfix(&st);
        Require(rc == 1 && st.stored == 1 && out == -42 && st.nchar == 3 && src.pos == 3, "_Getint %d negative");
    }

    {
        const char input[] = "0x1aF 0755 987";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int32_t vHex = 0;
        std::int32_t vOct = 0;
        std::int32_t vDec = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&vHex), PtrArg(&vOct), PtrArg(&vDec)});
        DinkumScanfState st = MakeState(src, va, "i");
        Require(_Getint_nid_postfix(&st) == 1 && vHex == 0x1af, "_Getint %i hex");
        src.pos += 1;
        st.nget = std::numeric_limits<int>::max();
        st.stored = 0;
        Require(_Getint_nid_postfix(&st) == 1 && vOct == 0755, "_Getint %i octal");
        src.pos += 1;
        st.nget = std::numeric_limits<int>::max();
        st.stored = 0;
        Require(_Getint_nid_postfix(&st) == 1 && vDec == 987, "_Getint %i decimal");
    }

    {
        const char input[] = "-128 -32768 -2147483648 9223372036854775807 -9223372036854775808 42 77 -99";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int8_t vB = 0;
        std::int16_t vH = 0;
        std::int32_t vI = 0;
        std::int64_t vL = 0;
        std::int64_t vLL = 0;
        std::int64_t vJ = 0;
        std::int64_t vZ = 0;
        std::int64_t vT = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&vB), PtrArg(&vH), PtrArg(&vI), PtrArg(&vL), PtrArg(&vLL), PtrArg(&vJ), PtrArg(&vZ), PtrArg(&vT)});
        DinkumScanfState st = MakeState(src, va, "hhd");
        const char* specs[] = {"hhd", "hd", "d", "ld", "lld", "jd", "zd", "td"};
        for (const char* spec : specs) {
            st.s = spec;
            Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1, "_Getfld signed modifiers");
        }
        Require(vB == -128 && vH == -32768 && vI == std::numeric_limits<std::int32_t>::min(), "hh/h/default signed values");
        Require(vL == std::numeric_limits<std::int64_t>::max(), "l signed max");
        Require(vLL == std::numeric_limits<std::int64_t>::min(), "ll signed min");
        Require(vJ == 42 && vZ == 77 && vT == -99, "j/z/t signed values");
    }

    {
        const char input[] = "377 65535 deadbeef 0x123456789abcdef0 -1";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::uint8_t vOct = 0;
        std::uint16_t vU = 0;
        std::uint32_t vX = 0;
        void* vPtr = nullptr;
        std::uint64_t vNegU = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&vOct), PtrArg(&vU), PtrArg(&vX), PtrArg(&vPtr), PtrArg(&vNegU)});
        DinkumScanfState st = MakeState(src, va, "hho");
        const char* specs[] = {"hho", "hu", "x", "p", "llu"};
        for (const char* spec : specs) {
            st.s = spec;
            Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1, "_Getfld unsigned/pointer");
        }
        Require(vOct == 0377 && vU == 65535 && vX == 0xdeadbeefU, "o/u/x values");
        Require(reinterpret_cast<std::uintptr_t>(vPtr) == 0x123456789abcdef0ULL, "%p value");
        Require(vNegU == std::numeric_limits<std::uint64_t>::max(), "negative unsigned wrap");
    }

    {
        const char input[] = "0xz";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::uint32_t out = 0x55;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "x");
        const int rc = _Getint_nid_postfix(&st);
        Require(rc == 0 && st.stored == 0 && out == 0x55 && src.pos == 2, "dangling 0x matching failure");
    }

    {
        const char input[] = "123456";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int32_t out = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "3d");
        const int rc = _Getfld_nid_postfix(&st);
        Require(rc == 1 && out == 123 && src.pos == 3, "_Getfld width limit on int");
    }

    {
        const char input[] = "999999999999999999999999999999";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int64_t out = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "lld");
        *__error_nid_postfix() = 0;
        const int rc = _Getfld_nid_postfix(&st);
        Require(rc == 1 && out == std::numeric_limits<std::int64_t>::max() && *__error_nid_postfix() == 34, "signed int64 overflow clamps and sets ERANGE");
    }

    {
        const char input[] = "";
        StringSource src{input, 0, 0, 0, 0};
        std::int32_t out = 99;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "d");
        Require(_Getint_nid_postfix(&st) == EOF && out == 99, "_Getint empty input returns EOF");
    }

    {
        const char input[] = "-";
        StringSource src{input, 1, 0, 0, 0};
        std::int32_t out = 99;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "d");
        Require(_Getint_nid_postfix(&st) == 0 && out == 99, "_Getint lone minus at EOF is matching failure");
    }
}

std::string FormatPowerOfFiveMultiple(std::uint32_t multiplier, int power) {
    constexpr std::uint64_t kBase = 1000000000ULL;
    constexpr std::uint64_t kFivePow13 = 1220703125ULL;
    std::vector<std::uint32_t> limbs{multiplier};
    auto multiplyBy = [&](std::uint64_t factor) {
        std::uint64_t carry = 0;
        for (std::uint32_t& limb : limbs) {
            const std::uint64_t prod = static_cast<std::uint64_t>(limb) * factor + carry;
            limb = static_cast<std::uint32_t>(prod % kBase);
            carry = prod / kBase;
        }
        while (carry > 0) {
            limbs.push_back(static_cast<std::uint32_t>(carry % kBase));
            carry /= kBase;
        }
    };
    int remaining = power;
    while (remaining >= 13) {
        multiplyBy(kFivePow13);
        remaining -= 13;
    }
    while (remaining > 0) {
        multiplyBy(5ULL);
        --remaining;
    }
    std::string out = std::to_string(limbs.back());
    char buf[16];
    for (std::size_t i = limbs.size() - 1; i > 0; --i) {
        std::snprintf(buf, sizeof(buf), "%09u", limbs[i - 1]);
        out.append(buf);
    }
    return out;
}

void TestGetFloat() {
    {
        const char input[] = "3.25 -1.5e2 0x1.8p+1";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        float vf = 0.0f;
        double vd = 0.0;
        long double vld = 0.0L;
        FakeVaStorage va;
        va.Init({PtrArg(&vf), PtrArg(&vd), PtrArg(&vld)});
        DinkumScanfState st = MakeState(src, va, "f");
        Require(_Getfld_nid_postfix(&st) == 1 && vf == 3.25f, "_Getfloat float");
        st.s = "le";
        Require(_Getfld_nid_postfix(&st) == 1 && vd == -150.0, "_Getfloat double sci");
        st.s = "La";
        Require(_Getfld_nid_postfix(&st) == 1 && vld == 3.0L, "_Getfloat long double hex");
    }

    {
        const char input[] = "INF -infinity NaN nan(abc_123) -0.0 0x0.000002p-126";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        float vInf = 0.0f;
        double vNegInf = 0.0;
        float vNan = 0.0f;
        double vNanPayload = 0.0;
        double vNegZero = 1.0;
        float vSubnormal = 0.0f;
        FakeVaStorage va;
        va.Init({PtrArg(&vInf), PtrArg(&vNegInf), PtrArg(&vNan), PtrArg(&vNanPayload), PtrArg(&vNegZero), PtrArg(&vSubnormal)});
        DinkumScanfState st = MakeState(src, va, "f");
        Require(_Getfld_nid_postfix(&st) == 1 && std::isinf(vInf) && !std::signbit(vInf), "INF");
        st.s = "lf";
        Require(_Getfld_nid_postfix(&st) == 1 && std::isinf(vNegInf) && std::signbit(vNegInf), "-infinity");
        st.s = "f";
        Require(_Getfld_nid_postfix(&st) == 1 && std::isnan(vNan), "NaN");
        st.s = "lf";
        Require(_Getfld_nid_postfix(&st) == 1 && std::isnan(vNanPayload), "nan(payload)");
        st.s = "lf";
        Require(_Getfld_nid_postfix(&st) == 1 && vNegZero == 0.0 && std::signbit(vNegZero), "-0.0");
        st.s = "a";
        Require(_Getfld_nid_postfix(&st) == 1 && vSubnormal > 0.0f && vSubnormal < std::numeric_limits<float>::min(), "hex subnormal");
    }

    {
        std::string hugeLeadingZeros(6000, '0');
        hugeLeadingZeros += "12.5";
        StringSource src{hugeLeadingZeros.c_str(), hugeLeadingZeros.size(), 0, 0, 0};
        double out = 0.0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "lf");
        Require(_Getfld_nid_postfix(&st) == 1 && out == 12.5, "huge leading zeros bounded");
    }

    {
        const char input[] = "1e999999999999999999999999";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        double out = 0.0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "lf");
        Require(_Getfld_nid_postfix(&st) == 1 && std::isinf(out) && !std::signbit(out), "huge exponent clamps safely to inf");
    }

    {
        const char* badInputs[] = {"1.5e", "1.5e+", "0x1p", "0x.", "infi", "nan(abc"};
        for (const char* bad : badInputs) {
            StringSource src{bad, std::strlen(bad), 0, 0, 0};
            double out = 7.0;
            FakeVaStorage va;
            va.Init({PtrArg(&out)});
            DinkumScanfState st = MakeState(src, va, "lf");
            Require(_Getfld_nid_postfix(&st) == 0 && out == 7.0, "malformed float fails matching");
        }
    }

    {
        std::string longFraction = "0.";
        longFraction.append(1000000, '0');
        longFraction.append("1e1000000");
        StringSource src{longFraction.c_str(), longFraction.size(), 0, 0, 0};
        double out = 0.0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "lf");
        Require(_Getfld_nid_postfix(&st) == 1 && out == 0.1, "1000000 fractional zeros + 1e1000000 parses as 0.1");
    }

    {
        for (const std::uint32_t mult : {3U, 5U}) {
            std::string midpoint = FormatPowerOfFiveMultiple(mult, 16446);
            midpoint.append("e-16446");
            const long double expected = strtold_nid_postfix(midpoint.c_str(), nullptr);
            StringSource src{midpoint.c_str(), midpoint.size(), 0, 0, 0};
            long double out = -1.0L;
            FakeVaStorage va;
            va.Init({PtrArg(&out)});
            DinkumScanfState st = MakeState(src, va, "Lf");
            Require(_Getfld_nid_postfix(&st) == 1 && out == expected, "exact long double decimal midpoint matches strtold");
        }
    }

    {
        const char input[] = "";
        StringSource src{input, 0, 0, 0, 0};
        float out = 1.0f;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, nullptr);
        Require(_Getfloat_nid_postfix(&st) == EOF && out == 1.0f, "_Getfloat empty input returns EOF with null s");
    }
}

void TestGetStr() {
    {
        const char input[] = " abcd";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        char buf[6] = {'X', 'X', 'X', 'X', 'X', 'X'};
        FakeVaStorage va;
        va.Init({PtrArg(buf)});
        DinkumScanfState st = MakeState(src, va, "3c");
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1, "%3c succeeds");
        Require(buf[0] == ' ' && buf[1] == 'a' && buf[2] == 'b' && buf[3] == 'X', "%3c preserves whitespace and no NUL");
    }

    {
        const char input[] = "ab";
        StringSource src{input, 2, 0, 0, 0};
        char buf[4] = {'X', 'X', 'X', 'X'};
        FakeVaStorage va;
        va.Init({PtrArg(buf)});
        DinkumScanfState st = MakeState(src, va, "4c");
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1, "%4c short EOF stores read chars");
        Require(buf[0] == 'a' && buf[1] == 'b' && buf[2] == 'X' && buf[3] == 'X', "%4c short EOF preserves unwritten tail");
    }

    {
        const char input[] = "   hello world";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        char buf[16] = {};
        FakeVaStorage va;
        va.Init({PtrArg(buf)});
        DinkumScanfState st = MakeState(src, va, "4s");
        Require(_Getfld_nid_postfix(&st) == 1 && std::strcmp(buf, "hell") == 0 && src.pos == 7, "%4s width limit");
    }

    {
        const char input[] = "]abc-def!xyz";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        char buf1[16] = {};
        char buf2[16] = {};
        FakeVaStorage va;
        va.Init({PtrArg(buf1), PtrArg(buf2)});
        DinkumScanfState st = MakeState(src, va, "[]a-f-]");
        Require(_Getfld_nid_postfix(&st) == 1 && *st.s == ']' && std::strcmp(buf1, "]abc-def") == 0, "scanset with leading ] and range");
        st.s = "[^z]";
        Require(_Getfld_nid_postfix(&st) == 1 && *st.s == ']' && std::strcmp(buf2, "!xy") == 0, "negated scanset");
    }

    {
        const char input[] = "abc";
        StringSource src{input, 3, 0, 0, 0};
        char buf[8] = {};
        FakeVaStorage va;
        va.Init({PtrArg(buf)});
        DinkumScanfState st = MakeState(src, va, "[abc");
        Require(_Getfld_nid_postfix(&st) == 0, "unterminated scanset returns 0");
    }

    {
        const char input[] = "Hi!";
        StringSource src{input, 3, 0, 0, 0};
        std::uint16_t wideBuf[8] = {};
        FakeVaStorage va;
        va.Init({PtrArg(wideBuf)});
        DinkumScanfState st = MakeState(src, va, "ls");
        Require(_Getfld_nid_postfix(&st) == 1 && wideBuf[0] == 'H' && wideBuf[1] == 'i' && wideBuf[2] == '!' && wideBuf[3] == 0, "%ls wide string");
    }

    {
        const char input[] = "toolong";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        char buf[4] = {'Z', 'Z', 'Z', 'Z'};
        FakeVaStorage va;
        va.Init({PtrArg(buf), static_cast<std::uint64_t>(sizeof(buf))});
        DinkumScanfState st = MakeState(src, va, "s");
        st.secure = 1;
        Require(_Getfld_nid_postfix(&st) == 0 && buf[0] == '\0' && st.prec == sizeof(buf), "secure capacity overflow fails and NUL-terminates");
    }

    {
        const char input[] = "";
        StringSource src{input, 0, 0, 0, 0};
        char buf[4] = {};
        FakeVaStorage va;
        va.Init({PtrArg(buf), PtrArg(buf)});
        DinkumScanfState st = MakeState(src, va, nullptr);
        Require(_Getstr_nid_postfix(&st, 0) == EOF, "_Getstr %c on empty returns EOF");
        Require(_Getstr_nid_postfix(&st, 1) == EOF, "_Getstr %s on empty returns EOF");
    }
}

void TestGetFldProtocol() {
    {
        const char input[] = "  %  123  skipme  4.5";
        StringSource src{input, sizeof(input) - 1, 0, 0, 0};
        std::int32_t vInt = 0;
        std::int32_t vN = -1;
        double vDbl = 0.0;
        FakeVaStorage va;
        va.Init({PtrArg(&vInt), PtrArg(&vN), PtrArg(&vDbl)});
        DinkumScanfState st = MakeState(src, va, "%");

        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 0, "%% skips space and matches %");
        st.s = "d";
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1 && vInt == 123, "%d after %%");
        st.s = "*s";
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 0, "%*s suppresses assignment");
        st.s = "n";
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 0 && vN == st.nchar && vN == 16, "%n records nchar without setting stored");
        st.s = "lf";
        Require(_Getfld_nid_postfix(&st) == 1 && st.stored == 1 && vDbl == 4.5, "%lf after %n");
    }

    {
        const char input[] = "42";
        StringSource src{input, 2, 0, 0, 0};
        std::int32_t out = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&out)});
        DinkumScanfState st = MakeState(src, va, "999999999999999999999d");
        Require(_Getfld_nid_postfix(&st) == 1 && out == 42 && st.width == std::numeric_limits<int>::max(), "huge width clamps safely");
    }

    {
        const char input[] = "7";
        StringSource src{input, 1, 0, 0, 0};
        std::int32_t vInt = 0;
        std::int32_t vN = 0;
        FakeVaStorage va;
        va.Init({PtrArg(&vInt), PtrArg(&vN)});
        DinkumScanfState st = MakeState(src, va, "d");
        st.nchar = std::numeric_limits<int>::max() - 1;
        Require(_Getfld_nid_postfix(&st) == 1 && vInt == 7 && st.nchar == std::numeric_limits<int>::max(), "nchar INT_MAX-1 + digit + EOF saturates cleanly");
        st.s = "n";
        Require(_Getfld_nid_postfix(&st) == 1 && vN == std::numeric_limits<int>::max(), "%n after INT_MAX saturation stores INT_MAX");
    }

    {
        const char input[] = "abc";
        StringSource src{input, 3, 0, 0, 0};
        FakeVaStorage va;
        va.Init({});
        DinkumScanfState st = MakeState(src, va, "");
        Require(_Getfld_nid_postfix(&st) == 0 && src.pos == 0, "empty format specifier returns 0 without reading");
        st.s = "q";
        Require(_Getfld_nid_postfix(&st) == 0, "unknown specifier returns 0");
    }
}

void TestInvalidGuestPointers() {
    GuardPages pages;

    errno = 17;
    Require(ThrowsInvalidArgument([] { _Getfld_nid_postfix(nullptr); }), "_Getfld null state");
    Require(errno == 17, "_Getfld null preserves errno");
    Require(ThrowsInvalidArgument([] { _Getfloat_nid_postfix(nullptr); }), "_Getfloat null state");
    Require(ThrowsInvalidArgument([] { _Getint_nid_postfix(nullptr); }), "_Getint null state");
    Require(ThrowsInvalidArgument([] { _Getstr_nid_postfix(nullptr, 1); }), "_Getstr null state");

    auto* noAccessState = reinterpret_cast<DinkumScanfState*>(pages.NoAccessPage());
    auto* readOnlyState = reinterpret_cast<DinkumScanfState*>(pages.ReadOnlyPage());
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(noAccessState); }), "_Getfld unreadable state");
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(readOnlyState); }), "_Getfld unwritable state");
    Require(errno == 17, "unreadable/unwritable state preserves errno");

    const char input[] = "123";
    StringSource src{input, 3, 0, 0, 0};
    FakeVaStorage va;
    va.Init({PtrArg(pages.ReadOnlyPage())});
    DinkumScanfState st = MakeState(src, va, "d");
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getint unwritable destination throws");
    Require(errno == 17, "unwritable destination preserves errno");

    src.pos = 0;
    va.Init({0});
    st = MakeState(src, va, "d");
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getint null destination throws");

    src.pos = 0;
    va.Init({PtrArg(pages.WritablePage())});
    st = MakeState(src, va, pages.NoAccessPage());
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getfld unreadable format string throws");

    src.pos = 0;
    st = MakeState(src, va, "d");
    st.pfn = nullptr;
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getfld null callback throws");

    src.pos = 0;
    st = MakeState(src, va, "d");
    st.va.gp_offset = 0;
    st.va.reg_save_area = pages.NoAccessPage();
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getint unreadable va_list reg_save_area throws");

    src.pos = 0;
    st = MakeState(src, va, "d");
    st.va.gp_offset = 48;
    st.va.overflow_arg_area = pages.NoAccessPage();
    Require(ThrowsInvalidArgument([&] { _Getfld_nid_postfix(&st); }), "_Getint unreadable va_list overflow_arg_area throws");
}

}

int main() {
    TestStructLayout();
    TestGetInt();
    TestGetFloat();
    TestGetStr();
    TestGetFldProtocol();
    TestInvalidGuestPointers();
    return 0;
}
