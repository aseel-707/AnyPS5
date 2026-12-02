#include "prx/libSceIcu/Enumeration.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

void Check(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "Enumeration test failed: %s\n", msg);
        std::abort();
    }
}

}

int main() {
    const char* cStrings[] = {"alpha", "beta", "longer_gamma_string"};
    std::int32_t status = 0;
    UEnumeration* charEnum = uenum_openCharStringsEnumeration_nid_postfix(cStrings, 3, &status);
    Check(status == 0 && charEnum != nullptr, "openCharStringsEnumeration");
    Check(uenum_count_nid_postfix(charEnum, &status) == 3 && status == 0, "char count");

    std::int32_t len = -1;
    const char* s0 = uenum_next_nid_postfix(charEnum, &len, &status);
    Check(s0 && std::strcmp(s0, "alpha") == 0 && len == 5 && status == 0, "char next 0");
    const char16_t* u1 = uenum_unext_nid_postfix(charEnum, &len, &status);
    Check(u1 && std::u16string(u1) == u"beta" && len == 4 && status == 0, "char unextDefault 1");
    const char16_t* u2 = uenum_unext_nid_postfix(charEnum, &len, &status);
    Check(u2 && std::u16string(u2) == u"longer_gamma_string" && len == 19 && status == 0, "char unextDefault 2 grow");
    Check(uenum_next_nid_postfix(charEnum, &len, &status) == nullptr && status == 0, "char end");

    uenum_reset_nid_postfix(charEnum, &status);
    Check(status == 0, "char reset");
    const char* s0After = uenum_next_nid_postfix(charEnum, &len, &status);
    Check(s0After && std::strcmp(s0After, "alpha") == 0 && len == 5, "char next after reset");
    uenum_close_nid_postfix(charEnum);

    const char16_t* uStrings[] = {u"one", u"two_longer_string"};
    UEnumeration* ucharEnum = uenum_openUCharStringsEnumeration_nid_postfix(uStrings, 2, &status);
    Check(status == 0 && ucharEnum != nullptr, "openUCharStringsEnumeration");
    Check(uenum_count_nid_postfix(ucharEnum, &status) == 2 && status == 0, "uchar count");

    const char16_t* uu0 = uenum_unext_nid_postfix(ucharEnum, &len, &status);
    Check(uu0 && std::u16string(uu0) == u"one" && len == 3 && status == 0, "uchar unext 0");
    const char* c1 = uenum_next_nid_postfix(ucharEnum, &len, &status);
    Check(c1 && std::strcmp(c1, "two_longer_string") == 0 && len == 17 && status == 0, "uchar nextDefault 1");
    Check(uenum_next_nid_postfix(ucharEnum, nullptr, &status) == nullptr && status == 0, "uchar end null len");

    uenum_reset_nid_postfix(ucharEnum, &status);
    Check(status == 0, "uchar reset");
    const char* c0NullLen = uenum_nextDefault_nid_postfix(ucharEnum, nullptr, &status);
    Check(c0NullLen && std::strcmp(c0NullLen, "one") == 0 && status == 0, "uchar nextDefault null len");
    uenum_close_nid_postfix(ucharEnum);

    UEnumeration* emptyEnum = uenum_openCharStringsEnumeration_nid_postfix(nullptr, 0, &status);
    Check(emptyEnum != nullptr && status == 0, "empty char enum");
    Check(uenum_count_nid_postfix(emptyEnum, &status) == 0 && status == 0, "empty count");
    uenum_close_nid_postfix(emptyEnum);

    Check(uenum_openCharStringsEnumeration_nid_postfix(nullptr, 1, &status) == nullptr && status == 0, "null strings positive count");
    Check(uenum_openUCharStringsEnumeration_nid_postfix(uStrings, -1, &status) == nullptr && status == 0, "negative count");

    UEnumeration noReset{};
    uenum_reset_nid_postfix(&noReset, &status);
    Check(status == 16, "reset unsupported");

    return 0;
}
