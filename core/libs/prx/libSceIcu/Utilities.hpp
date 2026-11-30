#pragma once
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdint>

namespace Icu {
using ArrayComparator = std::int32_t (APS5_VABI*)(const void*, const void*, const void*);
} // namespace Icu

extern "C" {
std::int32_t APS5_VABI uprv_compareASCIIPropertyNames_nid_postfix(const char*, const char*);
std::int8_t APS5_VABI uprv_pathIsAbsolute_nid_postfix(const char*);
std::int32_t APS5_VABI uprv_itou_nid_postfix(char16_t*, std::int32_t, std::uint32_t, std::uint32_t, std::int32_t);
void APS5_VABI uprv_sortArray_nid_postfix(void*, std::int32_t, std::int32_t, Icu::ArrayComparator, const void*, std::int8_t, std::int32_t*);
std::int32_t APS5_VABI uprv_stableBinarySearch_nid_postfix(char*, std::int32_t, void*, std::int32_t, Icu::ArrayComparator, const void*);
void APS5_VABI uprv_tzset_nid_postfix();
std::int32_t APS5_VABI uprv_timezone_nid_postfix();
const char* APS5_VABI uprv_tzname_nid_postfix(std::int32_t);
void APS5_VABI udata_setAppData_nid_postfix(const char*, const void*, std::int32_t*);
}
