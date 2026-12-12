#include "prx/libcurl/src/CurlHost.hpp"
#include "prx/libcurl/libcurl.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/FileStream.hpp"

#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <source_location>
#include <stdexcept>
#include <string>

static void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "Require failed at %s:%u\n", location.file_name(), location.line());
        std::abort();
    }
}

template <class TCall>
static bool ThrowsRuntimeError(TCall&& call) {
    try {
        call();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

static int APS5_VABI CallVsnprintf(char* buffer, size_t maxLength, const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvsnprintf_nid_postfix(buffer, maxLength, format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

static int APS5_VABI CallVsprintf(char* buffer, const char* format, ...) {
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

static char* APS5_VABI CallVaprintf(const char* format, ...) {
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

static int APS5_VABI CallVfprintf(std::FILE* stream, const char* format, ...) {
#ifdef _WIN32
    __builtin_sysv_va_list args;
    __builtin_sysv_va_start(args, format);
#else
    std::va_list args;
    va_start(args, format);
#endif
    const int result = curl_mvfprintf_nid_postfix(stream, format, reinterpret_cast<VaList*>(args));
#ifdef _WIN32
    __builtin_sysv_va_end(args);
#else
    va_end(args);
#endif
    return result;
}

static int APS5_VABI CallVprintf(const char* format, ...) {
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

static void TestBasicFormatting() {
    char buffer[256]{};
    int len = curl_msprintf_nid_postfix(buffer, "hello %s %d %u %x %X %#x %#o %c %%",
        "world", -42, 123u, 0xabu, 0xCDu, 0x1fu, 075u, 'Z');
    const std::string expected = "hello world -42 123 ab CD 0x1f 075 Z %";
    Require(len == static_cast<int>(expected.size()));
    Require(std::string(buffer) == expected);

    len = CallVsprintf(buffer, "%+05d %-5d %.3d", 7, 7, 7);
    Require(len == 15);
    Require(std::string(buffer) == "+0007 7     007");

    len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "%s|%S|%#s|%.3s",
        static_cast<const char*>(nullptr), "quoted", "alt", static_cast<const char*>(nullptr));
    Require(std::string(buffer) == "(nil)|\"quoted\"|\"alt\"|");
    Require(len == static_cast<int>(std::strlen(buffer)));

    void* ptr = reinterpret_cast<void*>(std::uintptr_t{0x1234abcd});
    len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "%p|%p",
        static_cast<void*>(nullptr), ptr);
    Require(std::string(buffer) == "(nil)|0x1234abcd");
    Require(len == 16);

    len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "%.2f|%.1e|%.1E|%g|%f|%f",
        3.14159, 1234.0, 1234.0, 12.5, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN());
    Require(len > 0);
    const std::string floatOut(buffer);
    Require(floatOut.starts_with("3.14|1.2e+03|1.2E+03|12.5|"));
}

static void TestLp64AndCountWrites() {
    char buffer[256]{};
    const std::int64_t bigSigned = -0x123456789abcLL;
    const std::uint64_t bigUnsigned = 0x123456789abcdef0ULL;
    const int len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "%ld|%lu|%lx|%lld|%zu|%Od",
        bigSigned, bigUnsigned, bigUnsigned, bigSigned, std::size_t{9876543210ULL}, bigSigned);
    const std::string expected = "-20015998343868|1311768467463790320|123456789abcdef0|-20015998343868|9876543210|-20015998343868";
    Require(len == static_cast<int>(expected.size()));
    Require(std::string(buffer) == expected);

    std::int16_t shortCount = -1;
    std::int32_t intCount = -1;
    std::int64_t longCount = -1;
    std::int64_t longLongCount = -1;
    const int countLen = curl_msprintf_nid_postfix(buffer, "ab%hncd%nef%lngh%lln!",
        &shortCount, &intCount, &longCount, &longLongCount);
    Require(countLen == 9);
    Require(std::string(buffer) == "abcdefgh!");
    Require(shortCount == 2);
    Require(intCount == 4);
    Require(longCount == 6);
    Require(longLongCount == 8);
}

static void TestPositionalAndDynamicWidthPrecision() {
    char buffer[256]{};
    int len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "%2$s=%1$d", 42, "answer");
    Require(len == 9);
    Require(std::string(buffer) == "answer=42");

    len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "[%*.*s]", 6, 3, "abcdef");
    Require(len == 8);
    Require(std::string(buffer) == "[   abc]");

    len = curl_msnprintf_nid_postfix(buffer, sizeof(buffer), "[%*d]", -5, 12);
    Require(len == 7);
    Require(std::string(buffer) == "[12   ]");

    std::string tooMany;
    for (int i = 0; i < 129; ++i) tooMany += "%d";
    Require(curl_msnprintf_nid_postfix(buffer, sizeof(buffer), tooMany.c_str()) == -1);
}

static void TestSnprintfTruncation() {
    char guard[8];
    std::memset(guard, 'X', sizeof(guard));
    Require(curl_msnprintf_nid_postfix(guard, 0, "hello") == 0);
    Require(guard[0] == 'X');
    Require(curl_msnprintf_nid_postfix(nullptr, 0, "hello") == 0);

    Require(curl_msnprintf_nid_postfix(guard, 1, "hello") == 0);
    Require(guard[0] == '\0');
    Require(guard[1] == 'X');

    Require(curl_msnprintf_nid_postfix(guard, 5, "hello") == 4);
    Require(std::string(guard) == "hell");
    Require(guard[5] == 'X');

    Require(CallVsnprintf(guard, 5, "hi") == 2);
    Require(std::string(guard) == "hi");

    std::int32_t untouched = 99;
    Require(curl_msnprintf_nid_postfix(guard, 3, "abcdef%n", &untouched) == 2);
    Require(std::string(guard) == "ab");
    Require(untouched == 99);
}

static std::size_t customMallocCalls = 0;
static std::size_t customFreeCalls = 0;

static void* APS5_VABI CustomMalloc(size_t size) {
    ++customMallocCalls;
    return std::malloc(size);
}

static void APS5_VABI CustomFree(void* ptr) {
    ++customFreeCalls;
    std::free(ptr);
}

static void* APS5_VABI CustomRealloc(void* ptr, size_t size) {
    return std::realloc(ptr, size);
}

static char* APS5_VABI CustomStrdup(const char* text) {
    const std::size_t len = std::strlen(text) + 1;
    auto* out = static_cast<char*>(std::malloc(len));
    if (out) std::memcpy(out, text, len);
    return out;
}

static void* APS5_VABI CustomCalloc(size_t count, size_t size) {
    return std::calloc(count, size);
}

static void TestAprintfAndCustomAllocator() {
    Require(curl_global_init_mem_nid_postfix(CURL_GLOBAL_DEFAULT, CustomMalloc, CustomFree, CustomRealloc, CustomStrdup, CustomCalloc) == CURLE_OK);
    const std::size_t allocsBefore = customMallocCalls;
    const std::size_t freesBefore = customFreeCalls;

    char* text = curl_maprintf_nid_postfix("key=%s,num=%ld", "val", std::int64_t{0x100000001LL});
    Require(text != nullptr);
    Require(std::string(text) == "key=val,num=4294967297");
    Require(customMallocCalls > allocsBefore);
    curl_free(text);
    Require(customFreeCalls > freesBefore);

    char* empty = CallVaprintf("");
    Require(empty != nullptr);
    Require(std::string(empty).empty());
    curl_free(empty);

    char* vtext = CallVaprintf("%2$s:%1$d", 7, "port");
    Require(vtext != nullptr);
    Require(std::string(vtext) == "port:7");
    curl_free(vtext);

    std::string tooMany;
    for (int i = 0; i < 129; ++i) tooMany += "%d";
    Require(curl_maprintf_nid_postfix(tooMany.c_str()) == nullptr);
    curl_global_cleanup_nid_postfix();
}

static void TestStreamFunctions() {
    const std::string guestPath = "/anyps5-curl-mprintf-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".txt";
    FileStream* stream = fopen_nid_postfix(guestPath.c_str(), "w+b");
    Require(stream != nullptr);

    const int first = curl_mfprintf_nid_postfix(reinterpret_cast<std::FILE*>(stream), "line1:%d\n", 10);
    Require(first == 9);
    const int second = CallVfprintf(reinterpret_cast<std::FILE*>(stream), "line2:%s\n", "ok");
    Require(second == 9);
    Require(fflush_nid_postfix(stream) == 0);
    Require(fseek_nid_postfix(stream, 0, 0) == 0);

    char readBack[64]{};
    const size_t readCount = fread_nid_postfix(readBack, 1, sizeof(readBack) - 1, stream);
    Require(readCount == 18);
    Require(std::string(readBack, readCount) == "line1:10\nline2:ok\n");
    Require(fclose_nid_postfix(stream) == 0);
    Require(remove_nid_postfix(guestPath.c_str()) == 0);

    const int p1 = curl_mprintf_nid_postfix("out:%d;", 5);
    const int p2 = CallVprintf("vout:%s\n", "yes");
    Require(p1 == 6);
    Require(p2 == 9);
    Require(fflush_nid_postfix(&_Stdout_nid_postfix) == 0);
}

static void TestErrorPaths() {
    char buffer[32]{};
    auto* const unmapped = reinterpret_cast<char*>(std::uintptr_t{1});
    auto* const unmappedInt = reinterpret_cast<int*>(std::uintptr_t{1});
    auto* const unmappedVa = reinterpret_cast<VaList*>(std::uintptr_t{1});

    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(nullptr, "x"); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(unmapped, "x"); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(buffer, nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(buffer, unmapped); }));
    Require(ThrowsRuntimeError([&] { curl_msnprintf_nid_postfix(nullptr, 4, "x"); }));
    Require(ThrowsRuntimeError([&] { curl_msnprintf_nid_postfix(unmapped, 4, "x"); }));
    Require(ThrowsRuntimeError([&] { curl_mvsnprintf_nid_postfix(buffer, sizeof(buffer), "x", nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_mvsnprintf_nid_postfix(buffer, sizeof(buffer), "x", unmappedVa); }));
    Require(ThrowsRuntimeError([&] { curl_maprintf_nid_postfix(nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_mvaprintf_nid_postfix("x", nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_mfprintf_nid_postfix(nullptr, "x"); }));
    Require(ThrowsRuntimeError([&] { curl_mvfprintf_nid_postfix(nullptr, "x", unmappedVa); }));
    Require(ThrowsRuntimeError([&] { curl_mprintf_nid_postfix(nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_mvprintf_nid_postfix("x", nullptr); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(buffer, "%s", unmapped); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(buffer, "%n", static_cast<int*>(nullptr)); }));
    Require(ThrowsRuntimeError([&] { curl_msprintf_nid_postfix(buffer, "%n", unmappedInt); }));
}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestBasicFormatting();
    TestLp64AndCountWrites();
    TestPositionalAndDynamicWidthPrecision();
    TestSnprintfTruncation();
    TestAprintfAndCustomAllocator();
    TestStreamFunctions();
    TestErrorPaths();
    return 0;
}
