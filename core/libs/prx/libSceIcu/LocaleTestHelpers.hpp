#pragma once
#include "SceTypes.hpp"
#include <cstdint>

extern "C" {

const char* const* APS5_VABI ulocimp_getKnownCanonicalizedLocaleForTest_nid_postfix(std::int32_t* length);
bool APS5_VABI ulocimp_isCanonicalizedLocaleForTest_nid_postfix(const char* localeName);

}
