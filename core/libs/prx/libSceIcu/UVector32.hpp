#pragma once

#include "prx/libSceIcu/UObject.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

struct UVector32 {
    const void* vtable;
    std::int32_t count;
    std::int32_t capacity;
    std::int32_t maxCapacity;
    std::int32_t* elements;
};

static_assert(offsetof(UVector32, vtable) == 0);
static_assert(offsetof(UVector32, count) == 8);
static_assert(offsetof(UVector32, capacity) == 12);
static_assert(offsetof(UVector32, maxCapacity) == 16);
static_assert(offsetof(UVector32, elements) == 24);
static_assert(sizeof(UVector32) == 32);
static_assert(alignof(UVector32) == 8);

} // namespace Icu

extern "C" {

void APS5_VABI _ZN6icu_689UVector32C1ER10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector32C2ER10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector32C1EiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector32C2EiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector32D0Ev_nid_postfix(Icu::UVector32* self);
void APS5_VABI _ZN6icu_689UVector32D1Ev_nid_postfix(Icu::UVector32* self);
void APS5_VABI _ZN6icu_689UVector32D2Ev_nid_postfix(Icu::UVector32* self);
void* APS5_VABI _ZN6icu_689UVector3216getStaticClassIDEv_nid_postfix();
void* APS5_VABI _ZNK6icu_689UVector3217getDynamicClassIDEv_nid_postfix(const Icu::UVector32* self);
void APS5_VABI _ZN6icu_689UVector325_initEiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t initialCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector326assignERKS0_R10UErrorCode_nid_postfix(Icu::UVector32* self, const Icu::UVector32* other, std::int32_t* status);
bool APS5_VABI _ZN6icu_689UVector32eqERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other);
std::int8_t APS5_VABI _ZNK6icu_689UVector326equalsERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other);
void APS5_VABI _ZN6icu_689UVector3212setElementAtEii_nid_postfix(Icu::UVector32* self, std::int32_t elem, std::int32_t index);
void APS5_VABI _ZN6icu_689UVector3215insertElementAtEiiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t elem, std::int32_t index, std::int32_t* status);
std::int32_t APS5_VABI _ZNK6icu_689UVector327indexOfEii_nid_postfix(const Icu::UVector32* self, std::int32_t key, std::int32_t startIndex);
std::int8_t APS5_VABI _ZNK6icu_689UVector3211containsAllERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other);
std::int8_t APS5_VABI _ZNK6icu_689UVector3212containsNoneERKS0__nid_postfix(const Icu::UVector32* self, const Icu::UVector32* other);
std::int8_t APS5_VABI _ZN6icu_689UVector329removeAllERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other);
std::int8_t APS5_VABI _ZN6icu_689UVector329retainAllERKS0__nid_postfix(Icu::UVector32* self, const Icu::UVector32* other);
void APS5_VABI _ZN6icu_689UVector3215removeElementAtEi_nid_postfix(Icu::UVector32* self, std::int32_t index);
void APS5_VABI _ZN6icu_689UVector3217removeAllElementsEv_nid_postfix(Icu::UVector32* self);
std::int8_t APS5_VABI _ZN6icu_689UVector3214expandCapacityEiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t minimumCapacity, std::int32_t* status);
void APS5_VABI _ZN6icu_689UVector3214setMaxCapacityEi_nid_postfix(Icu::UVector32* self, std::int32_t limit);
void APS5_VABI _ZN6icu_689UVector327setSizeEi_nid_postfix(Icu::UVector32* self, std::int32_t newSize);
void APS5_VABI _ZN6icu_689UVector3212sortedInsertEiR10UErrorCode_nid_postfix(Icu::UVector32* self, std::int32_t tok, std::int32_t* status);

}
