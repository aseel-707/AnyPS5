#include "prx/libSceIcu/libSceIcu.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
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
    int closeCalls = 0;
    int cloneCalls = 0;
    bool useSub = false;
    bool mutateErrno = false;
    bool replaceOnClone = false;
    bool writeTwoOnError = false;
};

void APS5_VABI ClonedReplacementToUCallback(const void* context, Icu::ConverterToUnicodeArgs* args, const char*,
                                            std::int32_t, std::int32_t reason, std::int32_t* err) {
    auto* state = const_cast<CustomToUContext*>(static_cast<const CustomToUContext*>(context));
    if (reason == 4) {
        state->closeCalls++;
        return;
    }
    if (reason > 2) return;
    state->calls++;
    *err = ZeroError;
    const char16_t replacement[] = {u'Z'};
    ucnv_cbToUWriteUChars_nid_postfix(args, replacement, 1, 0, err);
}

void APS5_VABI CustomToUCallback(const void* context, Icu::ConverterToUnicodeArgs* args, const char*,
                                 std::int32_t, std::int32_t reason, std::int32_t* err) {
    auto* state = const_cast<CustomToUContext*>(static_cast<const CustomToUContext*>(context));
    if (state->mutateErrno) errno = 99;
    if (reason == 4) {
        state->closeCalls++;
        return;
    }
    if (reason == 5) {
        state->cloneCalls++;
        if (state->replaceOnClone) {
            auto* nativeArgs = reinterpret_cast<GuestToUnicodeArgs*>(args);
            std::int32_t cbStatus = ZeroError;
            ucnv_setToUCallBack(nativeArgs->converter, ClonedReplacementToUCallback, context, nullptr, nullptr, &cbStatus);
        }
        return;
    }
    if (reason > 2) return;
    state->calls++;
    *err = ZeroError;
    if (state->useSub) {
        ucnv_cbToUWriteSub_nid_postfix(args, 0, err);
    } else if (state->writeTwoOnError) {
        const char16_t replacement[] = {u'P', u'Q'};
        ucnv_cbToUWriteUChars_nid_postfix(args, replacement, 2, 0, err);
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
    status = ZeroError;
    tgt = encoded;
    src = input;
    ucnv_fromUnicode(utf8, &tgt, encoded + sizeof(encoded), &src, input + 5, nullptr, 1, &status);
    Require(status == ZeroError, "re-encode for getNextUChar");
    const char* nextSrc = encoded;
    const char* nextLimit = tgt;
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

void TestReviewEdgeCases() {
    std::int32_t status = ZeroError;

    {
        UConverter* orig = ucnv_open("UTF-8", &status);
        Require(status == ZeroError && orig != nullptr, "open for close/clone callback");
        CustomToUContext ctx{};
        ctx.mutateErrno = true;
        ucnv_setToUCallBack(orig, CustomToUCallback, &ctx, nullptr, nullptr, &status);
        Require(status == ZeroError, "install custom ToU");

        std::int32_t cloneSize = 0;
        UConverter* cloned = ucnv_safeClone_nid_postfix(orig, nullptr, &cloneSize, &status);
        Require(cloned == nullptr && status == ZeroError && cloneSize > 0, "safeClone sizing");
        cloned = ucnv_safeClone_nid_postfix(orig, nullptr, &cloneSize, &status);
        Require(cloned != nullptr && (status == ZeroError || status == SafeCloneAllocatedWarning), "safeClone create");
        Require(ctx.cloneCalls == 1, "safeClone invoked UCNV_CLONE");

        status = ZeroError;
        ucnv_setToUCallBack(orig, UCNV_TO_U_CALLBACK_STOP_nid_postfix, nullptr, nullptr, nullptr, &status);
        Require(status == ZeroError, "replace orig callback");
        errno = 77;
        ucnv_close(orig);
        Require(errno == 77, "errno preserved across ucnv_close");

        const char badInput[] = {'\xFF'};
        char16_t out[4]{};
        char16_t* tgt = out;
        const char* src = badInput;
        errno = 77;
        ucnv_toUnicode(cloned, &tgt, out + 4, &src, badInput + 1, nullptr, 1, &status);
        Require(status == ZeroError && (tgt - out) == 2 && out[0] == u'!' && out[1] == u'?',
                "clone retains independent callback after orig replaced and closed");
        Require(errno == 77, "errno preserved across ucnv_toUnicode callback");

        ucnv_close(cloned);
        Require(ctx.closeCalls == 1, "clone close delivered UCNV_CLOSE");
        Require(errno == 77, "errno preserved across clone close callback");
    }

    {
        status = ZeroError;
        UConverter* orig = ucnv_open("UTF-8", &status);
        Require(status == ZeroError && orig != nullptr, "open for clone-replace callback");
        CustomToUContext ctx{};
        ctx.replaceOnClone = true;
        ucnv_setToUCallBack(orig, CustomToUCallback, &ctx, nullptr, nullptr, &status);
        Require(status == ZeroError, "install clone-replacing ToU");

        UConverter* cloned = ucnv_safeClone_nid_postfix(orig, nullptr, nullptr, &status);
        Require(cloned != nullptr && (status == ZeroError || status == SafeCloneAllocatedWarning), "safeClone replace");
        Require(ctx.cloneCalls == 1, "clone-replace saw UCNV_CLONE");

        status = ZeroError;
        const char badInput[] = {'\xFF'};
        char16_t out[4]{};
        char16_t* tgt = out;
        const char* src = badInput;
        ucnv_toUnicode(cloned, &tgt, out + 4, &src, badInput + 1, nullptr, 1, &status);
        Require(status == ZeroError && (tgt - out) == 1 && out[0] == u'Z',
                "safeClone preserved callback installed during UCNV_CLONE");

        ucnv_close(cloned);
        ucnv_close(orig);
        Require(ctx.closeCalls == 2, "both orig and clone delivered UCNV_CLOSE");
    }

    {
        status = ZeroError;
        UConverter* utf8 = ucnv_open("UTF-8", &status);
        Require(status == ZeroError && utf8 != nullptr, "open UTF-8 null/null drain");
        CustomToUContext ctx{};
        ctx.writeTwoOnError = true;
        ucnv_setToUCallBack(utf8, CustomToUCallback, &ctx, nullptr, nullptr, &status);
        Require(status == ZeroError, "setToUCallBack two-char");

        const char badByte[] = {'\xFF'};
        char16_t singleOut[1]{};
        char16_t* tgt = singleOut;
        const char* src = badByte;
        ucnv_toUnicode(utf8, &tgt, singleOut + 1, &src, badByte + 1, nullptr, 0, &status);
        Require(status == BufferOverflow && singleOut[0] == u'P', "buffered second replacement unit");

        status = ZeroError;
        const char* nullSrc = nullptr;
        const std::int32_t drained = ucnv_getNextUChar_nid_postfix(utf8, &nullSrc, nullptr, &status);
        Require(status == ZeroError && drained == u'Q' && nullSrc == nullptr, "getNextUChar null/null drains overflow");

        status = ZeroError;
        const char* mismatchSrc = nullptr;
        Require(ucnv_getNextUChar_nid_postfix(utf8, &mismatchSrc, badByte + 1, &status) == 0xffff &&
                status == IllegalArgument, "getNextUChar mismatched null/nonnull rejected");

        status = ZeroError;
        char16_t drainBuf[2]{};
        tgt = drainBuf;
        nullSrc = nullptr;
        ucnv_toUnicode(utf8, &tgt, drainBuf + 2, &nullSrc, nullptr, nullptr, 0, &status);
        Require(status == ZeroError && tgt == drainBuf, "toUnicode null/null accepted");

        status = ZeroError;
        char byteBuf[4]{};
        char* bTgt = byteBuf;
        const char16_t* nullU16 = nullptr;
        ucnv_fromUnicode(utf8, &bTgt, byteBuf + 4, &nullU16, nullptr, nullptr, 0, &status);
        Require(status == ZeroError && bTgt == byteBuf, "fromUnicode null/null accepted");

        status = ZeroError;
        const char16_t someU16[] = {u'A'};
        nullU16 = nullptr;
        ucnv_fromUnicode(utf8, &bTgt, byteBuf + 4, &nullU16, someU16 + 1, nullptr, 0, &status);
        Require(status == IllegalArgument, "fromUnicode mismatched null/nonnull rejected");

        ucnv_close(utf8);
    }

    {
        status = ZeroError;
        UConverter* utf8 = ucnv_open("UTF-8", &status);
        UConverter* ascii = ucnv_open("US-ASCII", &status);
        Require(status == ZeroError && utf8 != nullptr && ascii != nullptr, "open for convertEx edge cases");

        const char* nulTermSrc = "Hello";
        char out[16];
        std::memset(out, 0x5A, sizeof(out));
        char* tgt = out;
        const char* src = nulTermSrc;
        ucnv_convertEx(ascii, utf8, &tgt, out + sizeof(out), &src, nullptr,
                       nullptr, nullptr, nullptr, nullptr, 1, 1, &status);
        Require(status == ZeroError && (tgt - out) == 5 && (src - nulTermSrc) == 5, "convertEx sourceLimit==nullptr");
        Require(std::memcmp(out, "Hello", 5) == 0 && out[5] == '\0' && out[6] == 0x5A,
                "convertEx NUL terminator written without advancing target");

        status = ZeroError;
        std::memset(out, 0x5A, sizeof(out));
        tgt = out;
        const char emptyStr[] = "";
        src = emptyStr;
        ucnv_convertEx(ascii, utf8, &tgt, out + sizeof(out), &src, emptyStr,
                       nullptr, nullptr, nullptr, nullptr, 1, 1, &status);
        Require(status == ZeroError && tgt == out && out[0] == '\0' && out[1] == 0x5A,
                "convertEx empty payload still writes NUL terminator");

        status = ZeroError;
        const char embeddedNul[] = {'A', '\0', 'B'};
        std::memset(out, 0x5A, sizeof(out));
        tgt = out;
        src = embeddedNul;
        ucnv_convertEx(ascii, utf8, &tgt, out + sizeof(out), &src, embeddedNul + 3,
                       nullptr, nullptr, nullptr, nullptr, 1, 1, &status);
        Require(status == ZeroError && (tgt - out) == 3 && out[0] == 'A' && out[1] == '\0' && out[2] == 'B' &&
                out[3] == '\0', "convertEx explicit limit preserves embedded NUL");

        status = ZeroError;
        char16_t pivot[4]{};
        char16_t* pSrc = pivot;
        char16_t* pTgt = pivot;
        tgt = out;
        src = nulTermSrc;
        ucnv_convertEx(ascii, utf8, &tgt, out + sizeof(out), &src, nulTermSrc + 5,
                       pivot, &pSrc, &pTgt, pivot, 1, 1, &status);
        Require(status == IllegalArgument, "convertEx rejects zero-capacity pivot");

        status = ZeroError;
        UConverter* utf8Src = ucnv_open("UTF-8", &status);
        UConverter* utf8Tgt = ucnv_open("UTF-8", &status);
        const char16_t twoByteU16[] = {0x00E9};
        char oneByte[1]{};
        char* oneTgt = oneByte;
        const char16_t* uSrc = twoByteU16;
        ucnv_fromUnicode(utf8Tgt, &oneTgt, oneByte + 1, &uSrc, twoByteU16 + 1, nullptr, 1, &status);
        Require(status == BufferOverflow, "seed targetCnv charErrorBuffer");

        status = ZeroError;
        pSrc = pivot + 2;
        pTgt = pivot + 2;
        tgt = out;
        src = emptyStr;
        ucnv_convertEx(utf8Tgt, utf8Src, &tgt, out + sizeof(out), &src, emptyStr,
                       pivot, &pSrc, &pTgt, pivot + 4, 0, 0, &status);
        Require(status == ZeroError && (tgt - out) == 1 && pSrc == pivot + 2 && pTgt == pivot + 2,
                "convertEx preserves equal nonzero pivot offsets on early drain");

        ucnv_close(utf8Tgt);
        ucnv_close(utf8Src);
        ucnv_close(ascii);
        ucnv_close(utf8);
    }

    {
        status = ZeroError;
        UConverter* utf8 = ucnv_open("UTF-8", &status);
        Require(status == ZeroError && utf8 != nullptr, "open UTF-8 for lookahead getNextUChar");
        std::string longUtf8;
        for (int i = 0; i < 40; ++i) longUtf8 += "A\xC3\xA9\xF0\x9F\x98\x80";
        const char* cur = longUtf8.data();
        const char* end = cur + longUtf8.size();
        for (int i = 0; i < 40; ++i) {
            Require(ucnv_getNextUChar_nid_postfix(utf8, &cur, end, &status) == 'A' && status == ZeroError,
                    "lookahead ASCII");
            Require(ucnv_getNextUChar_nid_postfix(utf8, &cur, end, &status) == 0x00E9 && status == ZeroError,
                    "lookahead 2-byte");
            Require(ucnv_getNextUChar_nid_postfix(utf8, &cur, end, &status) == 0x1F600 && status == ZeroError,
                    "lookahead 4-byte");
        }
        Require(cur == end, "lookahead consumed all");
        ucnv_close(utf8);
    }

    {
        status = ZeroError;
        char targetBuf[8];
        std::memset(targetBuf, 0x5A, sizeof(targetBuf));
        const std::int32_t badConv = ucnv_convert_nid_postfix("UTF-8", "no-such-src-xyz", targetBuf, 8, "abc", 3, &status);
        Require(badConv == 0 && status != ZeroError && targetBuf[0] == 0x5A,
                "ucnv_convert error does not clobber target[0]");

        status = ZeroError;
        UConverter* utf8 = ucnv_open("UTF-8", &status);
        char16_t uDest[8];
        std::fill_n(uDest, 8, char16_t{0x1234});
        const std::int32_t badToU = ucnv_toUChars(utf8, uDest, 8, nullptr, -1, &status);
        Require(badToU == 0 && status == IllegalArgument && uDest[0] == 0x1234,
                "ucnv_toUChars error does not clobber dest[0]");

        status = ZeroError;
        ucnv_setToUCallBack(utf8, UCNV_TO_U_CALLBACK_STOP_nid_postfix, nullptr, nullptr, nullptr, &status);
        std::fill_n(uDest, 8, char16_t{0x1234});
        const char partialBad[] = {'A', '\xFF'};
        const std::int32_t partialRes = ucnv_toUChars(utf8, uDest, 8, partialBad, 2, &status);
        Require(status == IllegalCharFound && partialRes == 1 && uDest[0] == u'A' && uDest[1] == 0x1234,
                "ucnv_toUChars preserves partial output without writing bogus terminator");

        status = ZeroError;
        std::fill_n(uDest, 8, char16_t{0x1234});
        const std::int32_t emptyToU = ucnv_toUChars(utf8, uDest, 8, "", 0, &status);
        Require(status == ZeroError && emptyToU == 0 && uDest[0] == 0 && uDest[1] == 0x1234,
                "ucnv_toUChars valid empty writes terminator");

        status = ZeroError;
        std::memset(targetBuf, 0x5A, sizeof(targetBuf));
        const std::int32_t badFromU = ucnv_fromUChars_nid_postfix(utf8, targetBuf, 8, nullptr, -1, &status);
        Require(badFromU == 0 && status == IllegalArgument && targetBuf[0] == 0x5A,
                "ucnv_fromUChars error does not clobber dest[0]");

        ucnv_close(utf8);
    }

    {
        GuardedPages pages;
        pages.Protect(1, false, false);
        char* overlongBase = pages.begin + pages.size - 60;
        std::memset(overlongBase, 'A', 60);
        status = ZeroError;
        Require(ucnv_open(overlongBase, &status) == nullptr && status == IllegalArgument,
                "ucnv_open rejects 60-byte base name without reading unreadable suffix");

        status = ZeroError;
        char convOut[8]{};
        Require(ucnv_convert_nid_postfix(overlongBase, "UTF-8", convOut, 8, "a", 1, &status) == 0 &&
                status == IllegalArgument, "ucnv_convert rejects overlong converter name");

        char16_t* overlongU16 = reinterpret_cast<char16_t*>(pages.begin + pages.size - 60 * sizeof(char16_t));
        std::fill_n(overlongU16, 60, char16_t{u'A'});
        status = ZeroError;
        Require(ucnv_openU_nid_postfix(overlongU16, &status) == nullptr && status == IllegalArgument,
                "ucnv_openU rejects 60-unit name without reading unreadable suffix");

        status = ZeroError;
        UConverter* withOpt = ucnv_open("UTF-8,swaplfnl", &status);
        Require(status == ZeroError && withOpt != nullptr, "ucnv_open preserves comma-separated options");
        ucnv_close(withOpt);
    }

    {
        std::int8_t starters[256]{};
        status = IllegalArgument;
        ucnv_getStarters_nid_postfix(nullptr, starters, &status);
        Require(status == IllegalArgument, "getStarters prefailed status returns early on null converter");
        status = ZeroError;
        RequireAnyThrow([&] { ucnv_getStarters_nid_postfix(nullptr, starters, &status); },
                        "getStarters null converter faults when status is ok");
    }

    {
        status = ZeroError;
        UConverter* utf8 = ucnv_open("UTF-8", &status);
        char rawBuf[4]{};
        GuestToUnicodeArgs oddArgs{};
        oddArgs.size = sizeof(oddArgs);
        oddArgs.converter = utf8;
        oddArgs.target = reinterpret_cast<char16_t*>(rawBuf);
        oddArgs.targetLimit = reinterpret_cast<const char16_t*>(rawBuf + 1);
        const char16_t ch[] = {u'X'};
        RequireAnyThrow([&] {
            ucnv_cbToUWriteUChars_nid_postfix(reinterpret_cast<Icu::ConverterToUnicodeArgs*>(&oddArgs), ch, 1, 0, &status);
        }, "cbToUWriteUChars rejects odd byte capacity");
        RequireAnyThrow([&] {
            ucnv_cbToUWriteSub_nid_postfix(reinterpret_cast<Icu::ConverterToUnicodeArgs*>(&oddArgs), 0, &status);
        }, "cbToUWriteSub rejects odd byte capacity");

        oddArgs.targetLimit = reinterpret_cast<const char16_t*>(rawBuf + 4);
        oddArgs.converter = nullptr;
        RequireAnyThrow([&] {
            ucnv_cbToUWriteSub_nid_postfix(reinterpret_cast<Icu::ConverterToUnicodeArgs*>(&oddArgs), 0, &status);
        }, "cbToUWriteSub rejects null converter");

        ucnv_close(utf8);
    }

    {
        std::vector<std::thread> workers;
        workers.reserve(4);
        for (int worker = 0; worker < 4; ++worker) {
            workers.emplace_back([] {
                for (int iteration = 0; iteration < 500; ++iteration) {
                    std::int32_t localStatus = ZeroError;
                    UConverter* cnv = ucnv_open("UTF-8", &localStatus);
                    Require(localStatus == ZeroError && cnv != nullptr, "concurrent open UTF-8");
                    CustomToUContext localCtx{};
                    ucnv_setToUCallBack(cnv, CustomToUCallback, &localCtx, nullptr, nullptr, &localStatus);
                    Require(localStatus == ZeroError, "concurrent setToUCallBack");
                    const char badInput[] = {'\xFF'};
                    char16_t out[4]{};
                    char16_t* tgt = out;
                    const char* src = badInput;
                    ucnv_toUnicode(cnv, &tgt, out + 4, &src, badInput + 1, nullptr, 1, &localStatus);
                    Require(localStatus == ZeroError && (tgt - out) == 2 && out[0] == u'!' && out[1] == u'?' &&
                                localCtx.calls == 1,
                            "concurrent callback active");
                    ucnv_close(cnv);
                    Require(localCtx.closeCalls == 1, "concurrent close delivered UCNV_CLOSE");
                }
            });
        }
        for (auto& worker : workers) worker.join();
    }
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
    TestReviewEdgeCases();
}
