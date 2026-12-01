#pragma once

#include "prx/libSceIcu/HashTable.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

using ElementAssigner = void (APS5_VABI*)(UHashTok*, UHashTok*);
using ElementComparator = std::int8_t (APS5_VABI*)(UHashTok, UHashTok);
using SortComparator = std::int32_t (APS5_VABI*)(const void*, const void*, const void*);

struct UVector {
    const void* vtable;
    std::int32_t count;
    std::int32_t capacity;
    UHashTok* elements;
    GuestUObjectDeleter deleter;
    UKeyComparator comparer;
};

static_assert(offsetof(UVector, vtable) == 0);
static_assert(offsetof(UVector, count) == 8);
static_assert(offsetof(UVector, capacity) == 12);
static_assert(offsetof(UVector, elements) == 16);
static_assert(offsetof(UVector, deleter) == 24);
static_assert(offsetof(UVector, comparer) == 32);
static_assert(sizeof(UVector) == 40);
static_assert(alignof(UVector) == 8);

struct UStack : UVector {};

static_assert(sizeof(UStack) == 40);
static_assert(alignof(UStack) == 8);

} // namespace Icu

extern "C" {

void* APS5_VABI _ZN6icu_687UVector16getStaticClassIDEv_nid_postfix();
void* APS5_VABI _ZNK6icu_687UVector17getDynamicClassIDEv_nid_postfix(const Icu::UVector* self);
void APS5_VABI _ZN6icu_687UVectorC1ER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC2ER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC1EiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC2EiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVector5_initEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVectorD0Ev_nid_postfix(Icu::UVector* self);
void APS5_VABI _ZN6icu_687UVectorD1Ev_nid_postfix(Icu::UVector* self);
void APS5_VABI _ZN6icu_687UVectorD2Ev_nid_postfix(Icu::UVector* self);
void APS5_VABI _ZN6icu_687UVector6assignERKS0_PFvP8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, const Icu::UVector* other, Icu::ElementAssigner assign, std::int32_t* ec);
bool APS5_VABI _ZN6icu_687UVectoreqERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other);
std::int8_t APS5_VABI _ZNK6icu_687UVector6equalsERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other);
void APS5_VABI _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(Icu::UVector* self, void* obj, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t elem, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVector12setElementAtEPvi_nid_postfix(Icu::UVector* self, void* obj, std::int32_t index);
void APS5_VABI _ZN6icu_687UVector12setElementAtEii_nid_postfix(Icu::UVector* self, std::int32_t elem, std::int32_t index);
void APS5_VABI _ZN6icu_687UVector15insertElementAtEPviR10UErrorCode_nid_postfix(Icu::UVector* self, void* obj, std::int32_t index, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVector15insertElementAtEiiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t elem, std::int32_t index, std::int32_t* status);
void* APS5_VABI _ZNK6icu_687UVector9elementAtEi_nid_postfix(const Icu::UVector* self, std::int32_t index);
std::int32_t APS5_VABI _ZNK6icu_687UVector10elementAtiEi_nid_postfix(const Icu::UVector* self, std::int32_t index);
std::int8_t APS5_VABI _ZNK6icu_687UVector11containsAllERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other);
std::int8_t APS5_VABI _ZNK6icu_687UVector12containsNoneERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other);
std::int8_t APS5_VABI _ZN6icu_687UVector9removeAllERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other);
std::int8_t APS5_VABI _ZN6icu_687UVector9retainAllERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other);
void APS5_VABI _ZN6icu_687UVector15removeElementAtEi_nid_postfix(Icu::UVector* self, std::int32_t index);
std::int8_t APS5_VABI _ZN6icu_687UVector13removeElementEPv_nid_postfix(Icu::UVector* self, void* obj);
void APS5_VABI _ZN6icu_687UVector17removeAllElementsEv_nid_postfix(Icu::UVector* self);
std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfEPvi_nid_postfix(const Icu::UVector* self, void* obj, std::int32_t startIndex);
std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfEii_nid_postfix(const Icu::UVector* self, std::int32_t obj, std::int32_t startIndex);
std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(const Icu::UVector* self, UHashTok key, std::int32_t startIndex, std::int8_t hint);
std::int8_t APS5_VABI _ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t minimumCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_687UVector7setSizeEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t newSize, std::int32_t* status);
void** APS5_VABI _ZNK6icu_687UVector7toArrayEPPv_nid_postfix(const Icu::UVector* self, void** result);
GuestUObjectDeleter APS5_VABI _ZN6icu_687UVector10setDeleterEPFvPvE_nid_postfix(Icu::UVector* self, GuestUObjectDeleter d);
UKeyComparator APS5_VABI _ZN6icu_687UVector11setComparerEPFa8UElementS1_E_nid_postfix(Icu::UVector* self, UKeyComparator d);
void* APS5_VABI _ZN6icu_687UVector15orphanElementAtEi_nid_postfix(Icu::UVector* self, std::int32_t index);
void APS5_VABI _ZN6icu_687UVector12sortedInsertEPvPFa8UElementS2_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, void* obj, Icu::ElementComparator compare, std::int32_t* ec);
void APS5_VABI _ZN6icu_687UVector12sortedInsertEiPFa8UElementS1_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, std::int32_t obj, Icu::ElementComparator compare, std::int32_t* ec);
void APS5_VABI _ZN6icu_687UVector12sortedInsertE8UElementPFaS1_S1_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, UHashTok e, Icu::ElementComparator compare, std::int32_t* ec);
void APS5_VABI _ZN6icu_687UVector5sortiER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* ec);
void APS5_VABI _ZN6icu_687UVector4sortEPFa8UElementS1_ER10UErrorCode_nid_postfix(Icu::UVector* self, Icu::ElementComparator compare, std::int32_t* ec);
void APS5_VABI _ZN6icu_687UVector19sortWithUComparatorEPFiPKvS2_S2_ES2_R10UErrorCode_nid_postfix(
    Icu::UVector* self, Icu::SortComparator compare, const void* context, std::int32_t* ec);

void* APS5_VABI _ZN6icu_686UStack16getStaticClassIDEv_nid_postfix();
void* APS5_VABI _ZNK6icu_686UStack17getDynamicClassIDEv_nid_postfix(const Icu::UStack* self);
void APS5_VABI _ZN6icu_686UStackC1ER10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC2ER10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC1EiR10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC2EiR10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_686UStackD0Ev_nid_postfix(Icu::UStack* self);
void APS5_VABI _ZN6icu_686UStackD1Ev_nid_postfix(Icu::UStack* self);
void APS5_VABI _ZN6icu_686UStackD2Ev_nid_postfix(Icu::UStack* self);
void* APS5_VABI _ZN6icu_686UStack3popEv_nid_postfix(Icu::UStack* self);
std::int32_t APS5_VABI _ZN6icu_686UStack4popiEv_nid_postfix(Icu::UStack* self);
std::int32_t APS5_VABI _ZNK6icu_686UStack6searchEPv_nid_postfix(const Icu::UStack* self, void* obj);

}
