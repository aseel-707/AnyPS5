#include "prx/libSceIcu/libSceIcu.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t ConverterUtf8 = 4;
constexpr std::int32_t ConverterLatin1 = 3;

void Expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "failed: %s\n", what);
    std::abort();
}

template <typename TCall>
bool Throws(TCall call) {
    try {
        call();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

void TestUtf8AndLatin1() {
    std::int32_t status = Success;
    UConverter* utf8 = ucnv_open_nid_postfix("UTF-8", &status);
    Expect(utf8 != nullptr && status == Success, "ucnv_open UTF-8");
    Expect(ucnv_getType_nid_postfix(utf8) == ConverterUtf8, "UTF-8 type");
    Expect(ucnv_getMinCharSize_nid_postfix(utf8) == 1, "UTF-8 min char size");
    Expect(ucnv_getMaxCharSize_nid_postfix(utf8) == 3 || ucnv_getMaxCharSize_nid_postfix(utf8) == 4, "UTF-8 max char size");
    Expect(ucnv_isAmbiguous_nid_postfix(utf8) == 0, "UTF-8 not ambiguous");

    status = Success;
    const char* name = ucnv_getName_nid_postfix(utf8, &status);
    Expect(name != nullptr && status == Success && std::strcmp(name, "UTF-8") == 0, "UTF-8 name");

    status = Success;
    Expect(ucnv_isFixedWidth_nid_postfix(utf8, &status) == 0 && status == Success, "UTF-8 not fixed width");

    ucnv_setFallback_nid_postfix(utf8, 1);
    Expect(ucnv_usesFallback_nid_postfix(utf8) == 1, "fallback enabled");
    ucnv_setFallback_nid_postfix(utf8, 0);
    Expect(ucnv_usesFallback_nid_postfix(utf8) == 0, "fallback disabled");

    const char* utf8Input = "Hi \xE2\x82\xAC";
    char16_t u16[16]{};
    status = Success;
    const std::int32_t u16Len = ucnv_toUChars_nid_postfix(utf8, u16, 16, utf8Input, -1, &status);
    Expect(status == Success && u16Len == 4, "ucnv_toUChars UTF-8");
    Expect(u16[0] == u'H' && u16[1] == u'i' && u16[2] == u' ' && u16[3] == 0x20AC, "UTF-16 contents");

    char roundTrip[16]{};
    status = Success;
    const std::int32_t rtLen = ucnv_fromUChars_nid_postfix(utf8, roundTrip, 16, u16, u16Len, &status);
    Expect(status == Success && rtLen == 6 && std::strcmp(roundTrip, utf8Input) == 0, "ucnv_fromUChars round-trip");

    const char* src = utf8Input;
    const char* srcLimit = utf8Input + 6;
    status = Success;
    Expect(ucnv_getNextUChar_nid_postfix(utf8, &src, srcLimit, &status) == 'H' && status == Success, "getNextUChar H");
    Expect(ucnv_getNextUChar_nid_postfix(utf8, &src, srcLimit, &status) == 'i' && status == Success, "getNextUChar i");
    Expect(ucnv_getNextUChar_nid_postfix(utf8, &src, srcLimit, &status) == ' ' && status == Success, "getNextUChar space");
    Expect(ucnv_getNextUChar_nid_postfix(utf8, &src, srcLimit, &status) == 0x20AC && status == Success, "getNextUChar Euro");

    status = Success;
    Expect(ucnv_toUCountPending_nid_postfix(utf8, &status) == 0 && status == Success, "toUCountPending 0");
    Expect(ucnv_fromUCountPending_nid_postfix(utf8, &status) == 0 && status == Success, "fromUCountPending 0");

    char16_t streamOut[8]{};
    char16_t* target = streamOut;
    const char* streamSrc = utf8Input;
    status = Success;
    ucnv_toUnicode_nid_postfix(utf8, &target, streamOut + 8, &streamSrc, srcLimit, nullptr, 1, &status);
    Expect(status == Success && (target - streamOut) == 4 && streamOut[3] == 0x20AC, "ucnv_toUnicode");

    char bytesOut[16]{};
    char* bTarget = bytesOut;
    const char16_t* uSrc = streamOut;
    status = Success;
    ucnv_fromUnicode_nid_postfix(utf8, &bTarget, bytesOut + 16, &uSrc, streamOut + 4, nullptr, 1, &status);
    Expect(status == Success && (bTarget - bytesOut) == 6 && std::memcmp(bytesOut, utf8Input, 6) == 0, "ucnv_fromUnicode");

    ucnv_resetToUnicode_nid_postfix(utf8);
    ucnv_resetFromUnicode_nid_postfix(utf8);
    ucnv_reset_nid_postfix(utf8);

    std::int32_t cloneSize = 0;
    status = Success;
    Expect(ucnv_safeClone_nid_postfix(utf8, nullptr, &cloneSize, &status) == nullptr && status == Success && cloneSize > 0,
           "ucnv_safeClone preflight");
    status = Success;
    UConverter* cloned = ucnv_safeClone_nid_postfix(utf8, nullptr, nullptr, &status);
    Expect(cloned != nullptr && status == Success, "ucnv_safeClone");
    Expect(ucnv_getType_nid_postfix(cloned) == ConverterUtf8, "cloned type");
    ucnv_close_nid_postfix(cloned);

    const char16_t latinName[] = u"ISO-8859-1";
    status = Success;
    UConverter* latin1 = ucnv_openU_nid_postfix(latinName, &status);
    Expect(latin1 != nullptr && status == Success, "ucnv_openU ISO-8859-1");
    Expect(ucnv_getType_nid_postfix(latin1) == ConverterLatin1, "Latin1 type");
    Expect(ucnv_isFixedWidth_nid_postfix(latin1, &status) == 0 && status == Success, "Latin1 isFixedWidth");
    UConverter* ascii = ucnv_open_nid_postfix("US-ASCII", &status);
    Expect(ascii != nullptr && status == Success, "ucnv_open US-ASCII");
    Expect(ucnv_isFixedWidth_nid_postfix(ascii, &status) == 1 && status == Success, "US-ASCII fixed width");
    ucnv_close_nid_postfix(ascii);

    char sub[8]{};
    std::int8_t subLen = 8;
    status = Success;
    ucnv_setSubstChars_nid_postfix(latin1, "?", 1, &status);
    Expect(status == Success, "setSubstChars");
    ucnv_getSubstChars_nid_postfix(latin1, sub, &subLen, &status);
    Expect(status == Success && subLen == 1 && sub[0] == '?', "getSubstChars");

    const char16_t star[] = u"*";
    status = Success;
    ucnv_setSubstString_nid_postfix(latin1, star, 1, &status);
    Expect(status == Success, "setSubstString");

    const char* latinIn = "caf\xE9";
    char utf8FromLatin[16]{};
    char* tPtr = utf8FromLatin;
    const char* sPtr = latinIn;
    status = Success;
    ucnv_convertEx_nid_postfix(utf8, latin1, &tPtr, utf8FromLatin + 16, &sPtr, latinIn + 4,
                               nullptr, nullptr, nullptr, nullptr, 1, 1, &status);
    Expect(status == Success && (tPtr - utf8FromLatin) == 5, "ucnv_convertEx Latin1->UTF8");
    Expect(std::memcmp(utf8FromLatin, "caf\xC3\xA9", 5) == 0, "ucnv_convertEx output");

    char convBuf[16]{};
    status = Success;
    const std::int32_t convLen = ucnv_convert_nid_postfix("UTF-8", "ISO-8859-1", convBuf, 16, latinIn, 4, &status);
    Expect(status == Success && convLen == 5 && std::memcmp(convBuf, "caf\xC3\xA9", 5) == 0, "ucnv_convert");

    char algoBuf[16]{};
    status = Success;
    const std::int32_t toAlgoLen = ucnv_toAlgorithmic_nid_postfix(ConverterUtf8, latin1, algoBuf, 16, latinIn, 4, &status);
    Expect(status == Success && toAlgoLen == 5 && std::memcmp(algoBuf, "caf\xC3\xA9", 5) == 0, "ucnv_toAlgorithmic");

    char fromAlgoBuf[16]{};
    status = Success;
    const std::int32_t fromAlgoLen = ucnv_fromAlgorithmic_nid_postfix(latin1, ConverterUtf8, fromAlgoBuf, 16, algoBuf, 5, &status);
    Expect(status == Success && fromAlgoLen == 4 && std::memcmp(fromAlgoBuf, latinIn, 4) == 0, "ucnv_fromAlgorithmic");

    ucnv_close_nid_postfix(latin1);
    ucnv_close_nid_postfix(utf8);
}

void TestHelpersAndErrors() {
    ucnv_close_nid_postfix(nullptr);
    ucnv_enableCleanup_nid_postfix();
    Expect(ucnv_flushCache_nid_postfix() >= 0, "ucnv_flushCache");

    std::int32_t status = Success;
    Expect(ucnv_io_countKnownConverters_nid_postfix(&status) == 0 || status == Success, "io_countKnownConverters");

    std::int32_t failed = IllegalArgument;
    Expect(ucnv_open_nid_postfix("UTF-8", &failed) == nullptr && failed == IllegalArgument, "preserves incoming error");

    Expect(Throws([] { ucnv_open_nid_postfix("UTF-8", nullptr); }), "open null error");
    Expect(Throws([] { ucnv_getType_nid_postfix(nullptr); }), "getType null converter");
    Expect(Throws([] { ucnv_getMaxCharSize_nid_postfix(nullptr); }), "getMaxCharSize null converter");
    Expect(Throws([] { ucnv_getMinCharSize_nid_postfix(nullptr); }), "getMinCharSize null converter");
}

} // namespace

int main() {
    TestUtf8AndLatin1();
    TestHelpersAndErrors();
    return 0;
}
