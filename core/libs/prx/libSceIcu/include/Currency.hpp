#pragma once

#include "SceTypes.hpp"
#include <cstdint>

struct UEnumeration;

extern "C" {

std::int32_t APS5_VABI ucurr_countCurrencies_nid_postfix(const char* locale, double date, std::int32_t* ec);
std::int32_t APS5_VABI ucurr_forLocale_nid_postfix(const char* locale, char16_t* buff, std::int32_t buffCapacity,
                                                   std::int32_t* ec);
std::int32_t APS5_VABI ucurr_forLocaleAndDate_nid_postfix(const char* locale, double date, std::int32_t index,
                                                          char16_t* buff, std::int32_t buffCapacity, std::int32_t* ec);
std::int32_t APS5_VABI ucurr_getDefaultFractionDigits_nid_postfix(const char16_t* currency, std::int32_t* ec);
std::int32_t APS5_VABI ucurr_getDefaultFractionDigitsForUsage_nid_postfix(const char16_t* currency, std::int32_t usage,
                                                                          std::int32_t* ec);
UEnumeration* APS5_VABI ucurr_getKeywordValuesForLocale_nid_postfix(const char* key, const char* locale,
                                                                    std::int8_t commonlyUsed, std::int32_t* status);
const char16_t* APS5_VABI ucurr_getName(const char16_t* currency, const char* locale, std::int32_t nameStyle,
                                        std::int8_t* isChoiceFormat, std::int32_t* len, std::int32_t* ec);
std::int32_t APS5_VABI ucurr_getNumericCode_nid_postfix(const char16_t* currency);
const char16_t* APS5_VABI ucurr_getPluralName_nid_postfix(const char16_t* currency, const char* locale,
                                                          std::int8_t* isChoiceFormat, const char* pluralCount,
                                                          std::int32_t* len, std::int32_t* ec);
double APS5_VABI ucurr_getRoundingIncrement_nid_postfix(const char16_t* currency, std::int32_t* ec);
double APS5_VABI ucurr_getRoundingIncrementForUsage_nid_postfix(const char16_t* currency, std::int32_t usage,
                                                                std::int32_t* ec);
std::int8_t APS5_VABI ucurr_isAvailable_nid_postfix(const char16_t* isoCode, double from, double to,
                                                    std::int32_t* errorCode);
UEnumeration* APS5_VABI ucurr_openISOCurrencies(std::uint32_t currType, std::int32_t* pErrorCode);
const void* APS5_VABI ucurr_register_nid_postfix(const char16_t* isoCode, const char* locale, std::int32_t* status);
std::int8_t APS5_VABI ucurr_unregister_nid_postfix(const void* key, std::int32_t* status);

}
