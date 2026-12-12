#include "prx/libSceIcu/libSceIcu.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr std::int32_t ZeroError = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t FileAccess = 4;
constexpr std::int32_t IndexOutOfBounds = 8;
constexpr std::int32_t TruncatedCharFound = 11;
constexpr std::int32_t IllegalCharFound = 12;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t StringNotTerminatedWarning = -124;
constexpr std::int32_t SafeCloneAllocatedWarning = -126;

constexpr std::int32_t TypeLatin1 = 3;
constexpr std::int32_t TypeUtf8 = 4;
constexpr std::int32_t TypeUtf16Be = 5;
constexpr std::int32_t TypeUtf16Le = 6;
constexpr std::int32_t TypeUtf32Be = 7;
constexpr std::int32_t TypeUtf32Le = 8;
constexpr std::int32_t TypeUsAscii = 26;
constexpr std::int32_t PlatformIbm = 0;

struct GuestToUnicodeArgs {
    std::uint16_t size;
    std::int8_t flush;
    UConverter* converter;
    const char* source;
    const char* sourceLimit;
    char16_t* target;
    const char16_t* targetLimit;
    std::int32_t* offsets;
};

void Require(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "failed: %s\n", what);
    std::abort();
}

template <class TFunction>
void RequireAnyThrow(TFunction function, const char* what) {
    try {
        function();
    } catch (...) {
        return;
    }
    Require(false, what);
}

struct GuardedPages {
    char* begin = nullptr;
    std::size_t size = 0;

    GuardedPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        begin = static_cast<char*>(VirtualAlloc(nullptr, size * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        Require(begin != nullptr, "VirtualAlloc");
#else
        size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        auto* mapped = mmap(nullptr, size * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED, "mmap");
        begin = static_cast<char*>(mapped);
#endif
    }

    ~GuardedPages() {
#ifdef _WIN32
        VirtualFree(begin, 0, MEM_RELEASE);
#else
        munmap(begin, size * 2);
#endif
    }

    void Protect(std::size_t page, bool writable, bool readable = true) {
#ifdef _WIN32
        DWORD previous = 0;
        const DWORD protection = readable ? (writable ? PAGE_READWRITE : PAGE_READONLY) : PAGE_NOACCESS;
        Require(VirtualProtect(begin + page * size, size, protection, &previous) != 0, "VirtualProtect");
#else
        const int protection = readable ? (writable ? PROT_READ | PROT_WRITE : PROT_READ) : PROT_NONE;
        Require(mprotect(begin + page * size, size, protection) == 0, "mprotect");
#endif
    }
};

struct CustomToUContext {
    int calls = 0;
    bool useSub = false;
};

void APS5_VABI CustomToUCallback(const void* context, Icu::ConverterToUnicodeArgs* args, const char*,
                                 std::int32_t, std::int32_t reason, std::int32_t* err) {
    if (reason > 2) return;
    auto* state = const_cast<CustomToUContext*>(static_cast<const CustomToUContext*>(context));
    state->calls++;
    *err = ZeroError;
    if (state->useSub) {
        ucnv_cbToUWriteSub_nid_postfix(args, 0, err);
    } else {
        const char16_t replacement[] = {u'!', u'?'};
        ucnv_cbToUWriteUChars_nid_postfix(args, replacement, 2, 0, err);
    }
}

void TestOpenCloseAndMetadata() {
    std::int32_t status = ZeroError;
    UConverter* utf8 = ucnv_open("UTF-8", &status);
    Require(status == ZeroError && utf8 != nullptr, "open UTF-8");
    const char* name = ucnv_getName(utf8, &status);
    Require(status == ZeroError && name != nullptr && std::strcmp(name, "UTF-8") == 0, "getName UTF-8");
    Require(ucnv_getType_nid_postfix(utf8) == TypeUtf8, "getType UTF-8");
    Require(ucnv_getMinCharSize_nid_postfix(utf8) == 1, "minCharSize UTF-8");
    Require(ucnv_getMaxCharSize_nid_postfix(utf8) == 3, "maxCharSize UTF-8");
    Require(ucnv_getCCSID_nid_postfix(utf8, &status) == 1208 && status == ZeroError, "getCCSID UTF-8");
    Require(ucnv_getPlatform_nid_postfix(utf8, &status) == PlatformIbm && status == ZeroError, "getPlatform UTF-8");
    Require(ucnv_isAmbiguous_nid_postfix(utf8) == 0, "isAmbiguous UTF-8");
    Require(ucnv_isFixedWidth_nid_postfix(utf8, &status) == 0 && status == ZeroError, "isFixedWidth UTF-8");

    std::int8_t starters[256]{};
    status = ZeroError;
    ucnv_getStarters_nid_postfix(utf8, starters, &status);
    Require(status == IllegalArgument, "getStarters UTF-8 illegal argument");

    status = ZeroError;
    std::int32_t cloneSize = 0;
    UConverter* preflightClone = ucnv_safeClone_nid_postfix(utf8, nullptr, &cloneSize, &status);
    Require(preflightClone == nullptr && status == ZeroError && cloneSize > 0, "safeClone preflight");

    status = ZeroError;
    UConverter* cloned = ucnv_safeClone_nid_postfix(utf8, nullptr, &cloneSize, &status);
    Require(cloned != nullptr && (status == ZeroError || status == SafeCloneAllocatedWarning), "safeClone allocate");
    status = ZeroError;
    Require(std::strcmp(ucnv_getName(cloned, &status), "UTF-8") == 0 && status == ZeroError, "cloned getName");
    ucnv_close(cloned);

    ucnv_close(utf8);
    ucnv_close(nullptr);

    status = ZeroError;
    UConverter* utf16le = ucnv_openU_nid_postfix(u"UTF-16LE", &status);
    Require(status == ZeroError && utf16le != nullptr, "openU UTF-16LE");
    Require(ucnv_getType_nid_postfix(utf16le) == TypeUtf16Le, "getType UTF-16LE");
    Require(ucnv_getMinCharSize_nid_postfix(utf16le) == 2, "minCharSize UTF-16LE");
    Require(ucnv_getMaxCharSize_nid_postfix(utf16le) == 2, "maxCharSize UTF-16LE");
    ucnv_close(utf16le);

    status = ZeroError;
    UConverter* utf32be = ucnv_open("UTF-32BE", &status);
    Require(status == ZeroError && utf32be != nullptr, "open UTF-32BE");
    Require(ucnv_getType_nid_postfix(utf32be) == TypeUtf32Be, "getType UTF-32BE");
    Require(ucnv_isFixedWidth_nid_postfix(utf32be, &status) == 1 && status == ZeroError, "isFixedWidth UTF-32BE");
    ucnv_close(utf32be);

    status = ZeroError;
    UConverter* ascii = ucnv_open("US-ASCII", &status);
    Require(status == ZeroError && ascii != nullptr, "open US-ASCII");
    Require(ucnv_getType_nid_postfix(ascii) == TypeUsAscii, "getType US-ASCII");
    Require(ucnv_isFixedWidth_nid_postfix(ascii, &status) == 1 && status == ZeroError, "isFixedWidth US-ASCII");
    ucnv_close(ascii);

    status = ZeroError;
    UConverter* ccsid = ucnv_openCCSID_nid_postfix(1208, PlatformIbm, &status);
    if (ccsid) {
        ucnv_close(ccsid);
    } else {
        Require(status == FileAccess, "openCCSID without cnvalias reports file access");
    }

    status = ZeroError;
    UConverter* def = ucnv_open(nullptr, &status);
    Require(status == ZeroError && def != nullptr, "open default converter");
    ucnv_close(def);

    status = IllegalArgument;
    Require(ucnv_open("UTF-8", &status) == nullptr && status == IllegalArgument, "prefailed open");
    Require(ucnv_open("UTF-8", nullptr) == nullptr, "null status open");
    Require(ucnv_openU_nid_postfix(u"UTF-8", nullptr) == nullptr, "null status openU");
    Require(ucnv_openCCSID_nid_postfix(1208, PlatformIbm, nullptr) == nullptr, "null status openCCSID");
    Require(ucnv_getName(nullptr, nullptr) == nullptr, "null status getName");

    RequireAnyThrow([] { ucnv_getType_nid_postfix(nullptr); }, "getType null faults");
    RequireAnyThrow([] { ucnv_getMinCharSize_nid_postfix(nullptr); }, "getMinCharSize null faults");
    RequireAnyThrow([] { ucnv_getMaxCharSize_nid_postfix(nullptr); }, "getMaxCharSize null faults");
    RequireAnyThrow([] { ucnv_usesFallback_nid_postfix(nullptr); }, "usesFallback null faults");
    RequireAnyThrow([] { ucnv_isAmbiguous_nid_postfix(nullptr); }, "isAmbiguous null faults");
    RequireAnyThrow([] { ucnv_setFallback(nullptr, 1); }, "setFallback null faults");
}

void TestFallbackAndSubstitution() {
    std::int32_t status = ZeroError;
    UConverter* latin1 = ucnv_open("ISO-8859-1", &status);
    Require(status == ZeroError && latin1 != nullptr, "open ISO-8859-1");
    Require(ucnv_getType_nid_postfix(latin1) == TypeLatin1, "getType Latin1");

    ucnv_setFallback(latin1, 1);
    Require(ucnv_usesFallback_nid_postfix(latin1) == 1, "usesFallback true");
    ucnv_setFallback(latin1, 0);
    Require(ucnv_usesFallback_nid_postfix(latin1) == 0, "usesFallback false");

    ucnv_setSubstChars(latin1, "?", 1, &status);
    Require(status == ZeroError, "setSubstChars ?");
    char subBuf[8]{};
    std::int8_t subLen = sizeof(subBuf);
    ucnv_getSubstChars_nid_postfix(latin1, subBuf, &subLen, &status);
    Require(status == ZeroError && subLen == 1 && subBuf[0] == '?', "getSubstChars ?");

    ucnv_setSubstString_nid_postfix(latin1, u"*", -1, &status);
    Require(status == ZeroError, "setSubstString *");
    subLen = sizeof(subBuf);
    ucnv_getSubstChars_nid_postfix(latin1, subBuf, &subLen, &status);
    Require(status == ZeroError && subLen == 1 && subBuf[0] == '*', "getSubstChars *");

    std::int8_t tooSmall = 0;
    ucnv_getSubstChars_nid_postfix(latin1, subBuf, &tooSmall, &status);
    Require(status == IndexOutOfBounds && tooSmall == 0, "getSubstChars overflow");

    status = ZeroError;
    char out[8]{};
    const char16_t src[] = {u'A', 0x2603, u'B'};
    const std::int32_t len = ucnv_fromUChars_nid_postfix(latin1, out, sizeof(out), src, 3, &status);
    Require(status == ZeroError && len == 3 && std::strcmp(out, "A*B") == 0, "fromUChars with subst");

    ucnv_close(latin1);
}

void TestStreamingPendingInvalidAndNextUChar() {
    std::int32_t status = ZeroError;
    UConverter* utf8 = ucnv_open("UTF-8", &status);
    Require(status == ZeroError && utf8 != nullptr, "open UTF-8 streaming");

    const char16_t input[] = {u'H', u'i', 0x00E9, 0xD83D, 0xDE00};
    char encoded[32]{};
    std::int32_t offsets[32]{};
    char* tgt = encoded;
    const char16_t* src = input;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, input + 5, offsets, 1, &status);
    Require(status == ZeroError, "fromUnicode streaming");
    Require(src == input + 5, "fromUnicode consumed all");
    const std::size_t encLen = static_cast<std::size_t>(tgt - encoded);
    Require(encLen == 8, "fromUnicode byte count");
    Require(offsets[0] == 0 && offsets[1] == 1 && offsets[2] == 2 && offsets[4] == 3, "fromUnicode offsets");

    char16_t decoded[16]{};
    std::int32_t decOffsets[16]{};
    char16_t* dTgt = decoded;
    const char* dSrc = encoded;
    ucnv_toUnicode(utf8, &dTgt, decoded + 16, &dSrc, encoded + encLen, decOffsets, 1, &status);
    Require(status == ZeroError && dTgt == decoded + 5 && dSrc == encoded + encLen, "toUnicode streaming");
    Require(std::memcmp(decoded, input, sizeof(input)) == 0, "toUnicode roundtrip");

    ucnv_reset(utf8);
    const char16_t leadOnly[] = {0xD83D};
    tgt = encoded;
    src = leadOnly;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, leadOnly + 1, nullptr, 0, &status);
    Require(status == ZeroError && tgt == encoded, "fromUnicode lead surrogate pending");
    Require(ucnv_fromUCountPending_nid_postfix(utf8, &status) == 1 && status == ZeroError, "fromUCountPending == 1");
    ucnv_resetFromUnicode_nid_postfix(utf8);
    Require(ucnv_fromUCountPending_nid_postfix(utf8, &status) == 0 && status == ZeroError, "resetFromUnicode clears pending");

    const char partialUtf8[] = {'\xE2', '\x82'};
    dTgt = decoded;
    dSrc = partialUtf8;
    ucnv_toUnicode(utf8, &dTgt, decoded + 16, &dSrc, partialUtf8 + 2, nullptr, 0, &status);
    Require(status == ZeroError && dTgt == decoded, "toUnicode partial UTF-8 pending");
    Require(ucnv_toUCountPending_nid_postfix(utf8, &status) == 2 && status == ZeroError, "toUCountPending == 2");
    ucnv_resetToUnicode_nid_postfix(utf8);
    Require(ucnv_toUCountPending_nid_postfix(utf8, &status) == 0 && status == ZeroError, "resetToUnicode clears pending");

    ucnv_setToUCallBack(utf8, UCNV_TO_U_CALLBACK_STOP_nid_postfix, nullptr, nullptr, nullptr, &status);
    Require(status == ZeroError, "setToUCallBack STOP");
    const char badBytes[] = {'\xFF'};
    dTgt = decoded;
    dSrc = badBytes;
    ucnv_toUnicode(utf8, &dTgt, decoded + 16, &dSrc, badBytes + 1, nullptr, 1, &status);
    Require(status == IllegalCharFound, "toUnicode STOP illegal byte");
    status = ZeroError;
    char invBytes[8]{};
    std::int8_t invLen = sizeof(invBytes);
    ucnv_getInvalidChars_nid_postfix(utf8, invBytes, &invLen, &status);
    Require(status == ZeroError && invLen == 1 && static_cast<unsigned char>(invBytes[0]) == 0xFF, "getInvalidChars");

    ucnv_setFromUCallBack(utf8, UCNV_FROM_U_CALLBACK_STOP_nid_postfix, nullptr, nullptr, nullptr, &status);
    Require(status == ZeroError, "setFromUCallBack STOP");
    const char16_t badU16[] = {0xD800};
    tgt = encoded;
    src = badU16;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, badU16 + 1, nullptr, 1, &status);
    Require(status == TruncatedCharFound || status == IllegalCharFound, "fromUnicode STOP lone surrogate");
    status = ZeroError;
    char16_t invU16[8]{};
    std::int8_t invULen = 8;
    ucnv_getInvalidUChars_nid_postfix(utf8, invU16, &invULen, &status);
    Require(status == ZeroError && invULen == 1 && invU16[0] == 0xD800, "getInvalidUChars");

    ucnv_reset(utf8);
    const char* nextSrc = encoded;
    const char* nextLimit = encoded + encLen;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, input + 5, nullptr, 1, &status);
    ucnv_reset(utf8);
    status = ZeroError;
    tgt = encoded;
    src = input;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, input + 5, nullptr, 1, &status);
    Require(status == ZeroError, "re-encode for getNextUChar");
    nextSrc = encoded;
    nextLimit = tgt;
    Require(ucnv_getNextUChar_nid_postfix(utf8, &nextSrc, nextLimit, &status) == 'H' && status == ZeroError, "getNextUChar H");
    Require(ucnv_getNextUChar_nid_postfix(utf8, &nextSrc, nextLimit, &status) == 'i' && status == ZeroError, "getNextUChar i");
    Require(ucnv_getNextUChar_nid_postfix(utf8, &nextSrc, nextLimit, &status) == 0x00E9 && status == ZeroError, "getNextUChar e-acute");
    Require(ucnv_getNextUChar_nid_postfix(utf8, &nextSrc, nextLimit, &status) == 0x1F600 && status == ZeroError, "getNextUChar emoji");
    Require(nextSrc == nextLimit, "getNextUChar exhausted");

    ucnv_close(utf8);
}

void TestBulkAlgorithmicAndConvertEx() {
    std::int32_t status = ZeroError;
    UConverter* utf8 = ucnv_open("UTF-8", &status);
    UConverter* utf16be = ucnv_open("UTF-16BE", &status);
    Require(status == ZeroError && utf8 != nullptr && utf16be != nullptr, "open UTF-8 and UTF-16BE");

    const char* utf8Text = "Hello\xC3\xA9";
    const std::int32_t preflightU = ucnv_toUChars(utf8, nullptr, 0, utf8Text, -1, &status);
    Require(status == BufferOverflow && preflightU == 6, "toUChars preflight");

    status = ZeroError;
    char16_t uBuf[6]{};
    const std::int32_t exactU = ucnv_toUChars(utf8, uBuf, 6, utf8Text, -1, &status);
    Require(status == StringNotTerminatedWarning && exactU == 6, "toUChars exact capacity");
    Require(uBuf[0] == u'H' && uBuf[5] == 0x00E9, "toUChars exact content");

    status = ZeroError;
    char16_t uBufNull[8]{};
    const std::int32_t fullU = ucnv_toUChars(utf8, uBufNull, 8, utf8Text, -1, &status);
    Require(status == ZeroError && fullU == 6 && uBufNull[6] == 0, "toUChars NUL terminated");

    status = ZeroError;
    const std::int32_t preflightB = ucnv_fromUChars_nid_postfix(utf8, nullptr, 0, uBufNull, fullU, &status);
    Require(status == BufferOverflow && preflightB == 7, "fromUChars preflight");

    status = ZeroError;
    char bBuf[16]{};
    const std::int32_t fullB = ucnv_fromUChars_nid_postfix(utf8, bBuf, sizeof(bBuf), uBufNull, fullU, &status);
    Require(status == ZeroError && fullB == 7 && std::strcmp(bBuf, utf8Text) == 0, "fromUChars roundtrip");

    status = ZeroError;
    char beBuf[32]{};
    const std::int32_t beLen = ucnv_convert_nid_postfix("UTF-16BE", "UTF-8", beBuf, sizeof(beBuf), utf8Text, 7, &status);
    Require(status == ZeroError && beLen == 12, "ucnv_convert UTF-8 -> UTF-16BE");
    Require(beBuf[0] == 0 && beBuf[1] == 'H' && beBuf[10] == 0 && static_cast<unsigned char>(beBuf[11]) == 0xE9,
            "ucnv_convert content");

    status = ZeroError;
    char exTarget[32]{};
    char* exTgt = exTarget;
    const char* exSrc = utf8Text;
    char16_t pivot[4]{};
    char16_t* pSrc = pivot;
    char16_t* pTgt = pivot;
    ucnv_convertEx(utf16be, utf8, &exTgt, exTarget + sizeof(exTarget), &exSrc, utf8Text + 7,
                   pivot, &pSrc, &pTgt, pivot + 4, 1, 1, &status);
    Require(status == ZeroError && (exTgt - exTarget) == 12 && std::memcmp(exTarget, beBuf, 12) == 0,
            "ucnv_convertEx with pivot");

    status = ZeroError;
    exTgt = exTarget;
    exSrc = utf8Text;
    ucnv_convertEx(utf16be, utf8, &exTgt, exTarget + sizeof(exTarget), &exSrc, utf8Text + 7,
                   nullptr, nullptr, nullptr, nullptr, 1, 1, &status);
    Require(status == ZeroError && (exTgt - exTarget) == 12 && std::memcmp(exTarget, beBuf, 12) == 0,
            "ucnv_convertEx without pivot");

    status = ZeroError;
    char algoOut[32]{};
    const std::int32_t algoTo = ucnv_toAlgorithmic_nid_postfix(TypeUtf16Be, utf8, algoOut, sizeof(algoOut), utf8Text, 7, &status);
    Require(status == ZeroError && algoTo == 12 && std::memcmp(algoOut, beBuf, 12) == 0, "ucnv_toAlgorithmic");

    status = ZeroError;
    char algoBack[32]{};
    const std::int32_t algoFrom = ucnv_fromAlgorithmic_nid_postfix(utf8, TypeUtf16Be, algoBack, sizeof(algoBack), algoOut, algoTo, &status);
    Require(status == ZeroError && algoFrom == 7 && std::memcmp(algoBack, utf8Text, 7) == 0, "ucnv_fromAlgorithmic");

    ucnv_close(utf16be);
    ucnv_close(utf8);
}

void TestToUCallbackWriteHelpers() {
    std::int32_t status = ZeroError;
    UConverter* utf8 = ucnv_open("UTF-8", &status);
    Require(status == ZeroError && utf8 != nullptr, "open UTF-8 for callback");

    CustomToUContext ctx{};
    ctx.useSub = false;
    ucnv_setToUCallBack(utf8, CustomToUCallback, &ctx, nullptr, nullptr, &status);
    Require(status == ZeroError, "setToUCallBack custom");

    const char badInput[] = {'A', '\xFF', 'B'};
    char16_t out[8]{};
    char16_t* tgt = out;
    const char* src = badInput;
    ucnv_toUnicode(utf8, &tgt, out + 8, &src, badInput + 3, nullptr, 1, &status);
    Require(status == ZeroError && ctx.calls == 1 && (tgt - out) == 4, "cbToUWriteUChars via callback");
    Require(out[0] == u'A' && out[1] == u'!' && out[2] == u'?' && out[3] == u'B', "cbToUWriteUChars output");

    ctx.calls = 0;
    ctx.useSub = true;
    ucnv_reset(utf8);
    tgt = out;
    src = badInput;
    ucnv_toUnicode(utf8, &tgt, out + 8, &src, badInput + 3, nullptr, 1, &status);
    Require(status == ZeroError && ctx.calls == 1 && (tgt - out) == 3, "cbToUWriteSub via callback");
    Require(out[0] == u'A' && out[1] == 0xFFFD && out[2] == u'B', "cbToUWriteSub output");

    char16_t directOut[4]{};
    std::int32_t directOffsets[4]{};
    GuestToUnicodeArgs directArgs{};
    directArgs.size = sizeof(directArgs);
    directArgs.converter = utf8;
    directArgs.target = directOut;
    directArgs.targetLimit = directOut + 4;
    directArgs.offsets = directOffsets;
    const char16_t directChars[] = {u'X', u'Y'};
    status = ZeroError;
    ucnv_cbToUWriteUChars_nid_postfix(reinterpret_cast<Icu::ConverterToUnicodeArgs*>(&directArgs),
                                      directChars, 2, 7, &status);
    Require(status == ZeroError && directArgs.target == directOut + 2 && directOut[0] == u'X' && directOut[1] == u'Y',
            "direct cbToUWriteUChars");
    Require(directOffsets[0] == 7 && directOffsets[1] == 7, "direct cbToUWriteUChars offsets");

    ucnv_cbToUWriteSub_nid_postfix(reinterpret_cast<Icu::ConverterToUnicodeArgs*>(&directArgs), 9, &status);
    Require(status == ZeroError && directArgs.target == directOut + 3 && directOut[2] == 0xFFFD && directOffsets[2] == 9,
            "direct cbToUWriteSub");

    ucnv_close(utf8);
}

void TestIoHelpers() {
    std::int32_t status = ZeroError;
    const std::uint16_t count = ucnv_io_countKnownConverters_nid_postfix(&status);
    Require(status == ZeroError || status == FileAccess, "io_countKnownConverters status");
    if (status == ZeroError) Require(count > 0, "io_countKnownConverters positive");

    status = ZeroError;
    std::int8_t containsOption = 0;
    const char* resolved = ucnv_io_getConverterName_nid_postfix("UTF-8", &containsOption, &status);
    Require(status == ZeroError || status == FileAccess, "io_getConverterName status");
    if (status == ZeroError && resolved != nullptr) Require(containsOption == 0, "io_getConverterName no option");

    Require(ucnv_io_countKnownConverters_nid_postfix(nullptr) == 0, "io_countKnownConverters null status");
    Require(ucnv_io_getConverterName_nid_postfix("UTF-8", nullptr, nullptr) == nullptr, "io_getConverterName null status");
}

void TestGuestPointerSafetyAndErrno() {
    GuardedPages pages;
    pages.Protect(0, false);
    pages.Protect(1, false, false);
    auto* unmapped = pages.begin + pages.size;
    auto* readOnlyStatus = reinterpret_cast<std::int32_t*>(pages.begin);

    errno = 42;
    std::int32_t status = ZeroError;
    UConverter* utf8 = ucnv_open("UTF-8", &status);
    Require(status == ZeroError && utf8 != nullptr && errno == 42, "errno preserved on open");

    RequireAnyThrow([&] { ucnv_open(unmapped, &status); }, "open unreadable name faults");
    RequireAnyThrow([&] { ucnv_open("UTF-8", reinterpret_cast<std::int32_t*>(unmapped)); }, "open unreadable status faults");
    RequireAnyThrow([&] { ucnv_open("no-such-converter-xyz", readOnlyStatus); }, "open unwritable status faults");
    RequireAnyThrow([&] { ucnv_openU_nid_postfix(reinterpret_cast<const char16_t*>(unmapped), &status); },
                    "openU unreadable name faults");

    char16_t uOut[4]{};
    RequireAnyThrow([&] { ucnv_toUChars(utf8, uOut, 4, unmapped, 2, &status); }, "toUChars unreadable src faults");
    RequireAnyThrow([&] { ucnv_toUChars(utf8, reinterpret_cast<char16_t*>(pages.begin), 4, "ab", 2, &status); },
                    "toUChars read-only dest faults");
    RequireAnyThrow([&] { ucnv_fromUChars_nid_postfix(utf8, pages.begin, 4, u"ab", 2, &status); },
                    "fromUChars read-only dest faults");

    char* badTarget = pages.begin;
    const char16_t* goodSrc = u"ab";
    RequireAnyThrow([&] { ucnv_fromUnicode(utf8, &badTarget, badTarget + 4, &goodSrc, goodSrc + 2, nullptr, 1, &status); },
                    "fromUnicode read-only target faults");
    char16_t* badUTarget = reinterpret_cast<char16_t*>(pages.begin);
    const char* goodBSrc = "ab";
    RequireAnyThrow([&] { ucnv_toUnicode(utf8, &badUTarget, badUTarget + 4, &goodBSrc, goodBSrc + 2, nullptr, 1, &status); },
                    "toUnicode read-only target faults");

    Require(errno == 42, "errno preserved across guest faults");
    ucnv_close(utf8);
}

}

int main() {
    TestOpenCloseAndMetadata();
    TestFallbackAndSubstitution();
    TestStreamingPendingInvalidAndNextUChar();
    TestBulkAlgorithmicAndConvertEx();
    TestToUCallbackWriteHelpers();
    TestIoHelpers();
    TestGuestPointerSafetyAndErrno();
}
