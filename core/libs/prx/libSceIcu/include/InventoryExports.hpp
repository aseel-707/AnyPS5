#pragma once

#include "SceTypes.hpp"

struct UConverter;

extern "C" {

int APS5_VABI ubrk_close();
int APS5_VABI ubrk_countAvailable();
int APS5_VABI ubrk_current();
int APS5_VABI ubrk_first();
int APS5_VABI ubrk_following();
int APS5_VABI ubrk_getAvailable();
int APS5_VABI ubrk_getRuleStatus();
int APS5_VABI ubrk_isBoundary();
int APS5_VABI ubrk_last();
int APS5_VABI ubrk_next();
int APS5_VABI ubrk_open();
int APS5_VABI ubrk_preceding();
int APS5_VABI ubrk_previous();
int APS5_VABI ubrk_setText();
int APS5_VABI ubrk_setUText();
void APS5_VABI ucnv_close(UConverter* converter);
void APS5_VABI ucnv_convertEx(UConverter* targetCnv, UConverter* sourceCnv, char** target, const char* targetLimit,
                              const char** source, const char* sourceLimit, char16_t* pivotStart,
                              char16_t** pivotSource, char16_t** pivotTarget, const char16_t* pivotLimit,
                              std::int8_t reset, std::int8_t flush, std::int32_t* pErrorCode);
void APS5_VABI ucnv_fromUnicode(UConverter* converter, char** target, const char* targetLimit,
                                const char16_t** source, const char16_t* sourceLimit, std::int32_t* offsets,
                                std::int8_t flush, std::int32_t* err);
const char* APS5_VABI ucnv_getCanonicalName(const char* alias, const char* standard, std::int32_t* status);
const char* APS5_VABI ucnv_getName(const UConverter* converter, std::int32_t* err);
UConverter* APS5_VABI ucnv_open(const char* converterName, std::int32_t* err);
void APS5_VABI ucnv_reset(UConverter* converter);
void APS5_VABI ucnv_setFallback(UConverter* cnv, std::int8_t usesFallback);
void APS5_VABI ucnv_setSubstChars(UConverter* converter, const char* subChars, std::int8_t len, std::int32_t* err);
std::int32_t APS5_VABI ucnv_toUChars(UConverter* cnv, char16_t* dest, std::int32_t destCapacity,
                                     const char* src, std::int32_t srcLength, std::int32_t* pErrorCode);
void APS5_VABI ucnv_toUnicode(UConverter* converter, char16_t** target, const char16_t* targetLimit,
                              const char** source, const char* sourceLimit, std::int32_t* offsets,
                              std::int8_t flush, std::int32_t* err);
int APS5_VABI ucurr_getName();
int APS5_VABI ucurr_openISOCurrencies();
std::int32_t APS5_VABI uloc_canonicalize(const char* locale, char* result, std::int32_t capacity, std::int32_t* status);
std::int32_t APS5_VABI uloc_forLanguageTag(const char* langtag, char* localeID, std::int32_t capacity, std::int32_t* parsedLength, std::int32_t* status);
std::int32_t APS5_VABI uloc_getBaseName(const char* locale, char* result, std::int32_t capacity, std::int32_t* status);
std::int32_t APS5_VABI uloc_getCharacterOrientation(const char* localeId, std::int32_t* status);
std::int32_t APS5_VABI uloc_getLineOrientation_nid_postfix(const char* localeId, std::int32_t* status);
std::int32_t APS5_VABI uloc_getCountry(const char* locale, char* result, std::int32_t capacity, std::int32_t* status);
const char* APS5_VABI uloc_getDefault();
const char* APS5_VABI uloc_getISO3Country(const char* locale);
const char* APS5_VABI uloc_getISO3Language(const char* locale);
const char* const* APS5_VABI uloc_getISOCountries();
const char* const* APS5_VABI uloc_getISOLanguages();
std::int32_t APS5_VABI uloc_getKeywordValue(const char* locale, const char* keyword, char* result,
                                          std::int32_t capacity, std::int32_t* status);
std::int32_t APS5_VABI uloc_getLanguage(const char* locale, char* result, std::int32_t capacity, std::int32_t* status);
std::int32_t APS5_VABI uloc_getParent(const char* locale, char* result, std::int32_t capacity,
                                                  std::int32_t* status);
std::int32_t APS5_VABI uloc_getScript(const char* locale, char* result, std::int32_t capacity, std::int32_t* status);
std::int8_t APS5_VABI uloc_isRightToLeft_nid_postfix(const char* locale);
void APS5_VABI uloc_setDefault_nid_postfix(const char* newDefaultLocale, std::int32_t* status);
const char* APS5_VABI uloc_toLegacyKey_nid_postfix(const char* keyword);
const char* APS5_VABI uloc_toUnicodeLocaleKey_nid_postfix(const char* keyword);
const char* APS5_VABI uloc_toLegacyType_nid_postfix(const char* keyword, const char* value);
const char* APS5_VABI uloc_toUnicodeLocaleType(const char* keyword, const char* value);
std::int32_t APS5_VABI uloc_toLanguageTag(const char* localeID, char* langtag, std::int32_t capacity, std::int8_t strict, std::int32_t* status);
const char* APS5_VABI uprv_getDefaultLocaleID_nid_postfix();
double APS5_VABI uprv_getRawUTCtime_nid_postfix();
double APS5_VABI uprv_getUTCtime_nid_postfix();
int APS5_VABI ures_getByKey();
int APS5_VABI ures_getStringByKey();
int APS5_VABI ures_open();
int APS5_VABI utext_openConstUnicodeString();
int APS5_VABI utext_openUChars();
int APS5_VABI utext_setup();

}
