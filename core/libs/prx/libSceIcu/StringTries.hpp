#pragma once

#include "prx/libSceIcu/ByteSink.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

struct BytesTrie {
    std::uint8_t* ownedArray;
    const std::uint8_t* bytes;
    const std::uint8_t* pos;
    std::int32_t remainingMatchLength;
};

static_assert(offsetof(BytesTrie, ownedArray) == 0);
static_assert(offsetof(BytesTrie, bytes) == 8);
static_assert(offsetof(BytesTrie, pos) == 16);
static_assert(offsetof(BytesTrie, remainingMatchLength) == 24);
static_assert(sizeof(BytesTrie) == 32);
static_assert(alignof(BytesTrie) == 8);

struct UCharsTrie {
    char16_t* ownedArray;
    const char16_t* uchars;
    const char16_t* pos;
    std::int32_t remainingMatchLength;
};

static_assert(offsetof(UCharsTrie, ownedArray) == 0);
static_assert(offsetof(UCharsTrie, uchars) == 8);
static_assert(offsetof(UCharsTrie, pos) == 16);
static_assert(offsetof(UCharsTrie, remainingMatchLength) == 24);
static_assert(sizeof(UCharsTrie) == 32);
static_assert(alignof(UCharsTrie) == 8);

} // namespace Icu

extern "C" {

void APS5_VABI _ZN6icu_689BytesTrieD1Ev_nid_postfix(Icu::BytesTrie* self);
void APS5_VABI _ZN6icu_689BytesTrieD2Ev_nid_postfix(Icu::BytesTrie* self);
std::int32_t APS5_VABI _ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(const std::uint8_t* pos, std::int32_t leadByte);
const std::uint8_t* APS5_VABI _ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(const std::uint8_t* pos);
std::int32_t APS5_VABI _ZNK6icu_689BytesTrie7currentEv_nid_postfix(const Icu::BytesTrie* self);
std::int32_t APS5_VABI _ZN6icu_689BytesTrie10branchNextEPKhii_nid_postfix(
    Icu::BytesTrie* self, const std::uint8_t* pos, std::int32_t length, std::int32_t inByte);
std::int32_t APS5_VABI _ZN6icu_689BytesTrie8nextImplEPKhi_nid_postfix(
    Icu::BytesTrie* self, const std::uint8_t* pos, std::int32_t inByte);
std::int32_t APS5_VABI _ZN6icu_689BytesTrie4nextEi_nid_postfix(Icu::BytesTrie* self, std::int32_t inByte);
std::int32_t APS5_VABI _ZN6icu_689BytesTrie4nextEPKci_nid_postfix(Icu::BytesTrie* self, const char* s, std::int32_t sLength);
const std::uint8_t* APS5_VABI _ZN6icu_689BytesTrie25findUniqueValueFromBranchEPKhiaRi_nid_postfix(
    const std::uint8_t* pos, std::int32_t length, std::int8_t haveUniqueValue, std::int32_t* uniqueValue);
std::int8_t APS5_VABI _ZN6icu_689BytesTrie15findUniqueValueEPKhaRi_nid_postfix(
    const std::uint8_t* pos, std::int8_t haveUniqueValue, std::int32_t* uniqueValue);
std::int32_t APS5_VABI _ZNK6icu_689BytesTrie12getNextBytesERNS_8ByteSinkE_nid_postfix(const Icu::BytesTrie* self, Icu::ByteSink* out);
void APS5_VABI _ZN6icu_689BytesTrie18getNextBranchBytesEPKhiRNS_8ByteSinkE_nid_postfix(
    const std::uint8_t* pos, std::int32_t length, Icu::ByteSink* out);
void APS5_VABI _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(Icu::ByteSink* out, std::int32_t c);

void APS5_VABI _ZN6icu_6810UCharsTrieD1Ev_nid_postfix(Icu::UCharsTrie* self);
void APS5_VABI _ZN6icu_6810UCharsTrieD2Ev_nid_postfix(Icu::UCharsTrie* self);
std::int32_t APS5_VABI _ZNK6icu_6810UCharsTrie7currentEv_nid_postfix(const Icu::UCharsTrie* self);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie17firstForCodePointEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t cp);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie16nextForCodePointEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t cp);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie10branchNextEPKDsii_nid_postfix(
    Icu::UCharsTrie* self, const char16_t* pos, std::int32_t length, std::int32_t uchar);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie8nextImplEPKDsi_nid_postfix(
    Icu::UCharsTrie* self, const char16_t* pos, std::int32_t uchar);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie4nextEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t uchar);
std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie4nextENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharsTrie* self, const Icu::ConstChar16Ptr* ptr, std::int32_t sLength);
const char16_t* APS5_VABI _ZN6icu_6810UCharsTrie25findUniqueValueFromBranchEPKDsiaRi_nid_postfix(
    const char16_t* pos, std::int32_t length, std::int8_t haveUniqueValue, std::int32_t* uniqueValue);
std::int8_t APS5_VABI _ZN6icu_6810UCharsTrie15findUniqueValueEPKDsaRi_nid_postfix(
    const char16_t* pos, std::int8_t haveUniqueValue, std::int32_t* uniqueValue);
std::int32_t APS5_VABI _ZNK6icu_6810UCharsTrie13getNextUCharsERNS_10AppendableE_nid_postfix(
    const Icu::UCharsTrie* self, Icu::Appendable* out);
void APS5_VABI _ZN6icu_6810UCharsTrie19getNextBranchUCharsEPKDsiRNS_10AppendableE_nid_postfix(
    const char16_t* pos, std::int32_t length, Icu::Appendable* out);

}
