#include "prx/libSceIcu/libSceIcu.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

namespace {

constexpr std::int32_t Success = 0;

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

std::int32_t APS5_VABI CompareInt32_nid_no_patch(const void*, const void* left, const void* right) {
    const auto a = *static_cast<const std::int32_t*>(left);
    const auto b = *static_cast<const std::int32_t*>(right);
    return (a > b) - (a < b);
}

void TestEnumeration() {
    const char* const items[] = {"alpha", "beta", "gamma"};
    std::int32_t status = Success;
    UEnumeration* en = uenum_openCharStringsEnumeration_nid_postfix(items, 3, &status);
    Expect(en != nullptr && status == Success, "openCharStringsEnumeration");
    Expect(uenum_count_nid_postfix(en, &status) == 3 && status == Success, "char enum count");

    std::int32_t len = 0;
    const char* first = uenum_next_nid_postfix(en, &len, &status);
    Expect(first && len == 5 && std::strcmp(first, "alpha") == 0, "char enum next 0");
    const char16_t* second = uenum_unext_nid_postfix(en, &len, &status);
    Expect(second && len == 4 && second[0] == u'b' && second[3] == u'a', "char enum unextDefault 1");

    uenum_reset_nid_postfix(en, &status);
    Expect(status == Success, "char enum reset");
    const char* again = uenum_next_nid_postfix(en, &len, &status);
    Expect(again && std::strcmp(again, "alpha") == 0, "char enum after reset");
    uenum_close_nid_postfix(en);

    const char16_t* const uitems[] = {u"one", u"two"};
    status = Success;
    UEnumeration* uen = uenum_openUCharStringsEnumeration_nid_postfix(uitems, 2, &status);
    Expect(uen != nullptr && status == Success, "openUCharStringsEnumeration");
    Expect(uenum_count_nid_postfix(uen, &status) == 2 && status == Success, "uchar enum count");
    const char* ufirst = uenum_next_nid_postfix(uen, &len, &status);
    Expect(ufirst && len == 3 && std::strcmp(ufirst, "one") == 0, "uchar enum nextDefault");
    uenum_close_nid_postfix(uen);
}

void TestUtilitiesAndCharNames() {
    Expect(uprv_compareASCIIPropertyNames_nid_postfix("General_Category", "generalcategory") == 0,
           "compareASCIIPropertyNames equal");
    Expect(uprv_compareASCIIPropertyNames_nid_postfix("abc", "abd") < 0, "compareASCIIPropertyNames less");
    Expect(uprv_pathIsAbsolute_nid_postfix("/usr/bin") != 0, "pathIsAbsolute unix");
    Expect(uprv_pathIsAbsolute_nid_postfix("relative/path") == 0, "pathIsAbsolute relative");

    char16_t numBuf[16]{};
    const std::int32_t digits = uprv_itou_nid_postfix(numBuf, 16, 255u, 16u, 4);
    Expect(digits == 4 && numBuf[0] == u'0' && numBuf[1] == u'0' && numBuf[2] == u'F' && numBuf[3] == u'F',
           "uprv_itou hex");

    std::array<std::int32_t, 5> values{40, 10, 50, 20, 30};
    std::int32_t status = Success;
    uprv_sortArray_nid_postfix(values.data(), static_cast<std::int32_t>(values.size()), sizeof(std::int32_t),
                               CompareInt32_nid_no_patch, nullptr, 1, &status);
    Expect(status == Success && values[0] == 10 && values[4] == 50, "uprv_sortArray");

    std::int32_t key = 30;
    const std::int32_t found = uprv_stableBinarySearch_nid_postfix(reinterpret_cast<char*>(values.data()),
                                                                   static_cast<std::int32_t>(values.size()), &key,
                                                                   sizeof(std::int32_t), CompareInt32_nid_no_patch, nullptr);
    Expect(found == 2, "uprv_stableBinarySearch");

    uprv_tzset_nid_postfix();
    (void)uprv_timezone_nid_postfix();
    Expect(uprv_tzname_nid_postfix(0) != nullptr, "uprv_tzname");

    Expect(uprv_getMaxCharNameLength_nid_postfix() >= 0, "uprv_getMaxCharNameLength");
    char nameBuf[64]{};
    status = Success;
    (void)u_charName_nid_postfix(0x0041, 0, nameBuf, 64, &status);
    Expect(status == Success || status == 4, "u_charName status");
    status = Success;
    Expect(u_charName_nid_postfix(-1, 0, nameBuf, 64, &status) == 0, "u_charName negative code point");
    status = Success;
    (void)u_charFromName_nid_postfix(0, "LATIN CAPITAL LETTER A", &status);
    Expect(status == Success || status == 4, "u_charFromName status");

    Expect(Throws([] { uprv_compareASCIIPropertyNames_nid_postfix(nullptr, "a"); }), "null property name throws");
}

} // namespace

int main() {
    TestEnumeration();
    TestUtilitiesAndCharNames();
    return 0;
}
