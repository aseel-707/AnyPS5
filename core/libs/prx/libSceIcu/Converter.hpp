#pragma once
#include "prx/libSceIcu/ConverterCallbacks.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdint>

extern "C" {
UConverter* APS5_VABI ucnv_open_nid_postfix(const char*, std::int32_t*);
UConverter* APS5_VABI ucnv_openU_nid_postfix(const char16_t*, std::int32_t*);
UConverter* APS5_VABI ucnv_openCCSID_nid_postfix(std::int32_t, std::int32_t, std::int32_t*);
UConverter* APS5_VABI ucnv_safeClone_nid_postfix(const UConverter*, void*, std::int32_t*, std::int32_t*);
void APS5_VABI ucnv_close_nid_postfix(UConverter*);
void APS5_VABI ucnv_getSubstChars_nid_postfix(const UConverter*, char*, std::int8_t*, std::int32_t*);
void APS5_VABI ucnv_setSubstChars_nid_postfix(UConverter*, const char*, std::int8_t, std::int32_t*);
void APS5_VABI ucnv_setSubstString_nid_postfix(UConverter*, const char16_t*, std::int32_t, std::int32_t*);
void APS5_VABI ucnv_getInvalidChars_nid_postfix(const UConverter*, char*, std::int8_t*, std::int32_t*);
void APS5_VABI ucnv_getInvalidUChars_nid_postfix(const UConverter*, char16_t*, std::int8_t*, std::int32_t*);
void APS5_VABI ucnv_reset_nid_postfix(UConverter*);
void APS5_VABI ucnv_resetToUnicode_nid_postfix(UConverter*);
void APS5_VABI ucnv_resetFromUnicode_nid_postfix(UConverter*);
std::int8_t APS5_VABI ucnv_getMaxCharSize_nid_postfix(const UConverter*);
std::int8_t APS5_VABI ucnv_getMinCharSize_nid_postfix(const UConverter*);
const char* APS5_VABI ucnv_getName_nid_postfix(const UConverter*, std::int32_t*);
std::int32_t APS5_VABI ucnv_getCCSID_nid_postfix(const UConverter*, std::int32_t*);
std::int32_t APS5_VABI ucnv_getPlatform_nid_postfix(const UConverter*, std::int32_t*);
std::int32_t APS5_VABI ucnv_getType_nid_postfix(const UConverter*);
void APS5_VABI ucnv_getStarters_nid_postfix(const UConverter*, std::int8_t*, std::int32_t*);
void APS5_VABI ucnv_fromUnicode_nid_postfix(UConverter*, char**, const char*, const char16_t**, const char16_t*, std::int32_t*, std::int8_t, std::int32_t*);
void APS5_VABI ucnv_toUnicode_nid_postfix(UConverter*, char16_t**, const char16_t*, const char**, const char*, std::int32_t*, std::int8_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_fromUChars_nid_postfix(UConverter*, char*, std::int32_t, const char16_t*, std::int32_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_toUChars_nid_postfix(UConverter*, char16_t*, std::int32_t, const char*, std::int32_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_getNextUChar_nid_postfix(UConverter*, const char**, const char*, std::int32_t*);
void APS5_VABI ucnv_convertEx_nid_postfix(UConverter*, UConverter*, char**, const char*, const char**, const char*, char16_t*, char16_t**, char16_t**, const char16_t*, std::int8_t, std::int8_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_convert_nid_postfix(const char*, const char*, char*, std::int32_t, const char*, std::int32_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_toAlgorithmic_nid_postfix(std::int32_t, UConverter*, char*, std::int32_t, const char*, std::int32_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_fromAlgorithmic_nid_postfix(UConverter*, std::int32_t, char*, std::int32_t, const char*, std::int32_t, std::int32_t*);
std::int32_t APS5_VABI ucnv_flushCache_nid_postfix();
std::int8_t APS5_VABI ucnv_isAmbiguous_nid_postfix(const UConverter*);
void APS5_VABI ucnv_setFallback_nid_postfix(UConverter*, std::int8_t);
std::int8_t APS5_VABI ucnv_usesFallback_nid_postfix(const UConverter*);
std::int32_t APS5_VABI ucnv_fromUCountPending_nid_postfix(const UConverter*, std::int32_t*);
std::int32_t APS5_VABI ucnv_toUCountPending_nid_postfix(const UConverter*, std::int32_t*);
std::int8_t APS5_VABI ucnv_isFixedWidth_nid_postfix(UConverter*, std::int32_t*);
void APS5_VABI ucnv_cbFromUWriteBytes_nid_postfix(Icu::ConverterFromUnicodeArgs*, const char*, std::int32_t, std::int32_t, std::int32_t*);
void APS5_VABI ucnv_cbFromUWriteUChars_nid_postfix(Icu::ConverterFromUnicodeArgs*, const char16_t**, const char16_t*, std::int32_t, std::int32_t*);
void APS5_VABI ucnv_cbToUWriteUChars_nid_postfix(Icu::ConverterToUnicodeArgs*, const char16_t*, std::int32_t, std::int32_t, std::int32_t*);
void APS5_VABI ucnv_cbToUWriteSub_nid_postfix(Icu::ConverterToUnicodeArgs*, std::int32_t, std::int32_t*);
void APS5_VABI ucnv_enableCleanup_nid_postfix();
const char* APS5_VABI ucnv_io_getConverterName_nid_postfix(const char*, std::int8_t*, std::int32_t*);
std::uint16_t APS5_VABI ucnv_io_countKnownConverters_nid_postfix(std::int32_t*);
}
