#include "prx/libSceIcu/LocaleTestHelpers.hpp"
#include "prx/libSceIcu/DefaultLocaleName.hpp"
#include "prx/libc/include/General.hpp"
#include "ulocimp.h"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>

namespace {

constexpr std::size_t MaxGuestStringBytes = 0x10000;

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

std::string ReadGuestCString(const char* source, const char* caller) {
    std::string text;
    ErrnoGuard guard;
    if (CopyGuestString_nid_no_patch(source, MaxGuestStringBytes, text) != 0) GuestFault_nid_no_patch(caller);
    return text;
}

}

extern "C" {

const char* const* APS5_VABI ulocimp_getKnownCanonicalizedLocaleForTest_nid_postfix(std::int32_t* length) {
    if (!length) APS5_INVALID_ARG_EX;
    {
        ErrnoGuard guard;
        if (!GuestWritable_nid_no_patch(length, sizeof(*length))) GuestFault_nid_no_patch(__func__);
    }
    std::int32_t hostLength = 0;
    const char* const* list = ulocimp_getKnownCanonicalizedLocaleForTest(hostLength);
    {
        ErrnoGuard guard;
        if (!GuestCopyOut_nid_no_patch(length, &hostLength, sizeof(hostLength))) GuestFault_nid_no_patch(__func__);
    }
    return list;
}

bool APS5_VABI ulocimp_isCanonicalizedLocaleForTest_nid_postfix(const char* localeName) {
    std::string hostLocale;
    const char* localePtr = localeName ? (hostLocale = ReadGuestCString(localeName, __func__), hostLocale.c_str())
                                       : Icu::DefaultLocaleName();
    return ulocimp_isCanonicalizedLocaleForTest(localePtr);
}

}
