#pragma once
#include <cstdint>
#include "prx/libc/include/general/VabiMacros.hpp"

struct ResourceData;

extern "C" {
const char* APS5_VABI locale_getKeywordsStart_nid_postfix(const char* localeID);
std::int32_t APS5_VABI res_countArrayItems_nid_postfix(const ResourceData* pResData, std::uint32_t res);
const char16_t* APS5_VABI res_getAlias_nid_postfix(const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength);
std::uint32_t APS5_VABI res_getArrayItem_nid_postfix(const ResourceData* pResData, std::uint32_t array, std::int32_t indexS);
const std::uint8_t* APS5_VABI res_getBinaryNoTrace_nid_postfix(const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength);
const std::int32_t* APS5_VABI res_getIntVectorNoTrace_nid_postfix(const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength);
std::int32_t APS5_VABI res_getPublicType_nid_postfix(std::uint32_t resource);
std::uint32_t APS5_VABI res_getResource_nid_postfix(const ResourceData* pResData, const char* key);
const char16_t* APS5_VABI res_getStringNoTrace_nid_postfix(const ResourceData* pResData, std::uint32_t res, std::int32_t* pLength);
std::uint32_t APS5_VABI res_getTableItemByIndex_nid_postfix(const ResourceData* pResData, std::uint32_t table, std::int32_t indexS, const char** key);
std::uint32_t APS5_VABI res_getTableItemByKey_nid_postfix(const ResourceData* pResData, std::uint32_t table, std::int32_t* indexS, const char** key);
void APS5_VABI res_read_nid_postfix(ResourceData* pResData, const void* pInfo, const void* inBytes, std::int32_t length, std::int32_t* errorCode);
int APS5_VABI u_charDigitValue_nid_postfix(std::int32_t character);
int APS5_VABI u_charFromName_nid_postfix();
int APS5_VABI u_charName_nid_postfix();
int APS5_VABI u_digit_nid_postfix(std::int32_t character, std::int8_t radix);
int APS5_VABI u_enumCharNames_nid_postfix();
}
