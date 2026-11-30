#include "prx/libSceIcu/Converter.hpp"
#include "prx/libc/include/General.hpp"
#include "ucnv_bld.h"
#include "ucnv_io.h"
#include "unicode/ucnv.h"
#include "unicode/ucnv_cb.h"
#include <cstdint>

namespace {

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

UErrorCode* Status(std::int32_t* error) {
    return reinterpret_cast<UErrorCode*>(Required(error));
}

} // namespace

extern "C" {

UConverter* APS5_VABI ucnv_open_nid_postfix(const char* converterName, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_open(converterName, status);
}

UConverter* APS5_VABI ucnv_openU_nid_postfix(const char16_t* name, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_openU(name, status);
}

UConverter* APS5_VABI ucnv_openCCSID_nid_postfix(std::int32_t codepage, std::int32_t platform, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_openCCSID(codepage, static_cast<UConverterPlatform>(platform), status);
}

UConverter* APS5_VABI ucnv_safeClone_nid_postfix(const UConverter* converter, void* stackBuffer, std::int32_t* bufferSize,
                                                 std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_safeClone(converter, stackBuffer, bufferSize, status);
}

void APS5_VABI ucnv_close_nid_postfix(UConverter* converter) {
    ucnv_close(converter);
}

void APS5_VABI ucnv_getSubstChars_nid_postfix(const UConverter* converter, char* subChars, std::int8_t* length,
                                              std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_getSubstChars(converter, subChars, length, status);
}

void APS5_VABI ucnv_setSubstChars_nid_postfix(UConverter* converter, const char* subChars, std::int8_t length,
                                              std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_setSubstChars(converter, subChars, length, status);
}

void APS5_VABI ucnv_setSubstString_nid_postfix(UConverter* converter, const char16_t* string, std::int32_t length,
                                               std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_setSubstString(converter, string, length, status);
}

void APS5_VABI ucnv_getInvalidChars_nid_postfix(const UConverter* converter, char* errBytes, std::int8_t* length,
                                                std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_getInvalidChars(converter, errBytes, length, status);
}

void APS5_VABI ucnv_getInvalidUChars_nid_postfix(const UConverter* converter, char16_t* errUChars, std::int8_t* length,
                                                 std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_getInvalidUChars(converter, errUChars, length, status);
}

void APS5_VABI ucnv_reset_nid_postfix(UConverter* converter) {
    ucnv_reset(converter);
}

void APS5_VABI ucnv_resetToUnicode_nid_postfix(UConverter* converter) {
    ucnv_resetToUnicode(converter);
}

void APS5_VABI ucnv_resetFromUnicode_nid_postfix(UConverter* converter) {
    ucnv_resetFromUnicode(converter);
}

std::int8_t APS5_VABI ucnv_getMaxCharSize_nid_postfix(const UConverter* converter) {
    return ucnv_getMaxCharSize(Required(converter));
}

std::int8_t APS5_VABI ucnv_getMinCharSize_nid_postfix(const UConverter* converter) {
    return ucnv_getMinCharSize(Required(converter));
}

const char* APS5_VABI ucnv_getName_nid_postfix(const UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_getName(converter, status);
}

std::int32_t APS5_VABI ucnv_getCCSID_nid_postfix(const UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return -1;
    return ucnv_getCCSID(converter, status);
}

std::int32_t APS5_VABI ucnv_getPlatform_nid_postfix(const UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return UCNV_UNKNOWN;
    return static_cast<std::int32_t>(ucnv_getPlatform(converter, status));
}

std::int32_t APS5_VABI ucnv_getType_nid_postfix(const UConverter* converter) {
    return static_cast<std::int32_t>(ucnv_getType(Required(converter)));
}

void APS5_VABI ucnv_getStarters_nid_postfix(const UConverter* converter, std::int8_t* starters, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_getStarters(converter, reinterpret_cast<UBool*>(starters), status);
}

void APS5_VABI ucnv_fromUnicode_nid_postfix(UConverter* converter, char** target, const char* targetLimit,
                                            const char16_t** source, const char16_t* sourceLimit, std::int32_t* offsets,
                                            std::int8_t flush, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_fromUnicode(converter, target, targetLimit, source, sourceLimit, offsets, flush != 0, status);
}

void APS5_VABI ucnv_toUnicode_nid_postfix(UConverter* converter, char16_t** target, const char16_t* targetLimit,
                                          const char** source, const char* sourceLimit, std::int32_t* offsets,
                                          std::int8_t flush, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_toUnicode(converter, target, targetLimit, source, sourceLimit, offsets, flush != 0, status);
}

std::int32_t APS5_VABI ucnv_fromUChars_nid_postfix(UConverter* converter, char* dest, std::int32_t destCapacity,
                                                   const char16_t* src, std::int32_t srcLength, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_fromUChars(converter, dest, destCapacity, src, srcLength, status);
}

std::int32_t APS5_VABI ucnv_toUChars_nid_postfix(UConverter* converter, char16_t* dest, std::int32_t destCapacity,
                                                 const char* src, std::int32_t srcLength, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_toUChars(converter, dest, destCapacity, src, srcLength, status);
}

std::int32_t APS5_VABI ucnv_getNextUChar_nid_postfix(UConverter* converter, const char** source, const char* sourceLimit,
                                                     std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_getNextUChar(converter, source, sourceLimit, status);
}

void APS5_VABI ucnv_convertEx_nid_postfix(UConverter* targetCnv, UConverter* sourceCnv, char** target, const char* targetLimit,
                                          const char** source, const char* sourceLimit, char16_t* pivotStart,
                                          char16_t** pivotSource, char16_t** pivotTarget, const char16_t* pivotLimit,
                                          std::int8_t reset, std::int8_t flush, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_convertEx(targetCnv, sourceCnv, target, targetLimit, source, sourceLimit, pivotStart, pivotSource, pivotTarget,
                   pivotLimit, reset != 0, flush != 0, status);
}

std::int32_t APS5_VABI ucnv_convert_nid_postfix(const char* toConverterName, const char* fromConverterName, char* target,
                                                std::int32_t targetCapacity, const char* source, std::int32_t sourceLength,
                                                std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_convert(toConverterName, fromConverterName, target, targetCapacity, source, sourceLength, status);
}

std::int32_t APS5_VABI ucnv_toAlgorithmic_nid_postfix(std::int32_t algorithmicType, UConverter* converter, char* target,
                                                      std::int32_t targetCapacity, const char* source, std::int32_t sourceLength,
                                                      std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_toAlgorithmic(static_cast<UConverterType>(algorithmicType), converter, target, targetCapacity, source,
                              sourceLength, status);
}

std::int32_t APS5_VABI ucnv_fromAlgorithmic_nid_postfix(UConverter* converter, std::int32_t algorithmicType, char* target,
                                                        std::int32_t targetCapacity, const char* source,
                                                        std::int32_t sourceLength, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_fromAlgorithmic(converter, static_cast<UConverterType>(algorithmicType), target, targetCapacity, source,
                                sourceLength, status);
}

std::int32_t APS5_VABI ucnv_flushCache_nid_postfix() {
    return ucnv_flushCache();
}

std::int8_t APS5_VABI ucnv_isAmbiguous_nid_postfix(const UConverter* converter) {
    return ucnv_isAmbiguous(Required(converter));
}

void APS5_VABI ucnv_setFallback_nid_postfix(UConverter* converter, std::int8_t usesFallback) {
    ucnv_setFallback(Required(converter), usesFallback != 0);
}

std::int8_t APS5_VABI ucnv_usesFallback_nid_postfix(const UConverter* converter) {
    return ucnv_usesFallback(Required(converter));
}

std::int32_t APS5_VABI ucnv_fromUCountPending_nid_postfix(const UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return -1;
    return ucnv_fromUCountPending(converter, status);
}

std::int32_t APS5_VABI ucnv_toUCountPending_nid_postfix(const UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return -1;
    return ucnv_toUCountPending(converter, status);
}

std::int8_t APS5_VABI ucnv_isFixedWidth_nid_postfix(UConverter* converter, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_isFixedWidth(converter, status);
}

void APS5_VABI ucnv_cbFromUWriteBytes_nid_postfix(Icu::ConverterFromUnicodeArgs* args, const char* source, std::int32_t length,
                                                  std::int32_t offsetIndex, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_cbFromUWriteBytes(reinterpret_cast<UConverterFromUnicodeArgs*>(Required(args)), source, length, offsetIndex, status);
}

void APS5_VABI ucnv_cbFromUWriteUChars_nid_postfix(Icu::ConverterFromUnicodeArgs* args, const char16_t** source,
                                                   const char16_t* sourceLimit, std::int32_t offsetIndex, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_cbFromUWriteUChars(reinterpret_cast<UConverterFromUnicodeArgs*>(Required(args)), source, sourceLimit, offsetIndex,
                            status);
}

void APS5_VABI ucnv_cbToUWriteUChars_nid_postfix(Icu::ConverterToUnicodeArgs* args, const char16_t* source, std::int32_t length,
                                                 std::int32_t offsetIndex, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_cbToUWriteUChars(reinterpret_cast<UConverterToUnicodeArgs*>(Required(args)), source, length, offsetIndex, status);
}

void APS5_VABI ucnv_cbToUWriteSub_nid_postfix(Icu::ConverterToUnicodeArgs* args, std::int32_t offsetIndex, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    ucnv_cbToUWriteSub(reinterpret_cast<UConverterToUnicodeArgs*>(Required(args)), offsetIndex, status);
}

void APS5_VABI ucnv_enableCleanup_nid_postfix() {
    ucnv_enableCleanup();
}

const char* APS5_VABI ucnv_io_getConverterName_nid_postfix(const char* alias, std::int8_t* containsOption, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return nullptr;
    return ucnv_io_getConverterName(alias, reinterpret_cast<UBool*>(containsOption), status);
}

std::uint16_t APS5_VABI ucnv_io_countKnownConverters_nid_postfix(std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return ucnv_io_countKnownConverters(status);
}

}
