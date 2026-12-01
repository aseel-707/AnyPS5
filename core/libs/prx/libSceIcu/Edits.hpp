#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

inline constexpr std::int32_t EditsStackCapacity = 100;

struct Edits {
    std::uint16_t* array;
    std::int32_t capacity;
    std::int32_t length;
    std::int32_t delta;
    std::int32_t numChanges;
    std::int32_t errorCode;
    std::uint16_t stackArray[EditsStackCapacity];
};

static_assert(offsetof(Edits, array) == 0);
static_assert(offsetof(Edits, capacity) == 8);
static_assert(offsetof(Edits, length) == 12);
static_assert(offsetof(Edits, delta) == 16);
static_assert(offsetof(Edits, numChanges) == 20);
static_assert(offsetof(Edits, errorCode) == 24);
static_assert(offsetof(Edits, stackArray) == 28);
static_assert(sizeof(Edits) == 232);
static_assert(alignof(Edits) == 8);

struct EditsIterator {
    const std::uint16_t* array;
    std::int32_t index;
    std::int32_t length;
    std::int32_t remaining;
    std::int8_t onlyChanges;
    std::int8_t coarse;
    std::int8_t dir;
    std::int8_t changed;
    std::int32_t oldLength;
    std::int32_t newLength;
    std::int32_t srcIndex;
    std::int32_t replIndex;
    std::int32_t destIndex;
};

static_assert(offsetof(EditsIterator, array) == 0);
static_assert(offsetof(EditsIterator, index) == 8);
static_assert(offsetof(EditsIterator, length) == 12);
static_assert(offsetof(EditsIterator, remaining) == 16);
static_assert(offsetof(EditsIterator, onlyChanges) == 20);
static_assert(offsetof(EditsIterator, coarse) == 21);
static_assert(offsetof(EditsIterator, dir) == 22);
static_assert(offsetof(EditsIterator, changed) == 23);
static_assert(offsetof(EditsIterator, oldLength) == 24);
static_assert(offsetof(EditsIterator, newLength) == 28);
static_assert(offsetof(EditsIterator, srcIndex) == 32);
static_assert(offsetof(EditsIterator, replIndex) == 36);
static_assert(offsetof(EditsIterator, destIndex) == 40);
static_assert(sizeof(EditsIterator) == 48);
static_assert(alignof(EditsIterator) == 8);

} // namespace Icu

extern "C" {

void APS5_VABI _ZN6icu_685EditsD1Ev_nid_postfix(Icu::Edits* self);
void APS5_VABI _ZN6icu_685EditsD2Ev_nid_postfix(Icu::Edits* self);
Icu::Edits* APS5_VABI _ZN6icu_685EditsaSERKS0__nid_postfix(Icu::Edits* self, const Icu::Edits* other);
Icu::Edits* APS5_VABI _ZN6icu_685EditsaSEOS0__nid_postfix(Icu::Edits* self, Icu::Edits* src);
void APS5_VABI _ZN6icu_685Edits5resetEv_nid_postfix(Icu::Edits* self);
void APS5_VABI _ZN6icu_685Edits12addUnchangedEi_nid_postfix(Icu::Edits* self, std::int32_t unchangedLength);
void APS5_VABI _ZN6icu_685Edits10addReplaceEii_nid_postfix(Icu::Edits* self, std::int32_t oldLength, std::int32_t newLength);
std::int8_t APS5_VABI _ZNK6icu_685Edits11copyErrorToER10UErrorCode_nid_postfix(const Icu::Edits* self, std::int32_t* outErrorCode);
Icu::Edits* APS5_VABI _ZN6icu_685Edits14mergeAndAppendERKS0_S2_R10UErrorCode_nid_postfix(Icu::Edits* self, const Icu::Edits* ab, const Icu::Edits* bc, std::int32_t* errorCode);
void APS5_VABI _ZN6icu_685Edits12releaseArrayEv_nid_postfix(Icu::Edits* self);
Icu::Edits* APS5_VABI _ZN6icu_685Edits9copyArrayERKS0__nid_postfix(Icu::Edits* self, const Icu::Edits* other);
Icu::Edits* APS5_VABI _ZN6icu_685Edits9moveArrayERS0__nid_postfix(Icu::Edits* self, Icu::Edits* src);
void APS5_VABI _ZN6icu_685Edits6appendEi_nid_postfix(Icu::Edits* self, std::int32_t r);
std::int8_t APS5_VABI _ZN6icu_685Edits9growArrayEv_nid_postfix(Icu::Edits* self);

void APS5_VABI _ZN6icu_685Edits8IteratorC1EPKtiaa_nid_postfix(Icu::EditsIterator* self, const std::uint16_t* a, std::int32_t len, std::int8_t oc, std::int8_t crs);
void APS5_VABI _ZN6icu_685Edits8IteratorC2EPKtiaa_nid_postfix(Icu::EditsIterator* self, const std::uint16_t* a, std::int32_t len, std::int8_t oc, std::int8_t crs);
std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator10readLengthEi_nid_postfix(Icu::EditsIterator* self, std::int32_t head);
void APS5_VABI _ZN6icu_685Edits8Iterator17updateNextIndexesEv_nid_postfix(Icu::EditsIterator* self);
void APS5_VABI _ZN6icu_685Edits8Iterator21updatePreviousIndexesEv_nid_postfix(Icu::EditsIterator* self);
std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator6noNextEv_nid_postfix(Icu::EditsIterator* self);
std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator4nextEaR10UErrorCode_nid_postfix(Icu::EditsIterator* self, std::int8_t onlyChanges, std::int32_t* errorCode);
std::int8_t APS5_VABI _ZN6icu_685Edits8Iterator8previousER10UErrorCode_nid_postfix(Icu::EditsIterator* self, std::int32_t* errorCode);
std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator9findIndexEiaR10UErrorCode_nid_postfix(Icu::EditsIterator* self, std::int32_t i, std::int8_t findSource, std::int32_t* errorCode);
std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator31destinationIndexFromSourceIndexEiR10UErrorCode_nid_postfix(Icu::EditsIterator* self, std::int32_t i, std::int32_t* errorCode);
std::int32_t APS5_VABI _ZN6icu_685Edits8Iterator31sourceIndexFromDestinationIndexEiR10UErrorCode_nid_postfix(Icu::EditsIterator* self, std::int32_t i, std::int32_t* errorCode);

}
