#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

inline constexpr char16_t CharacterIteratorDone = 0xffff;

enum class CharacterIteratorOrigin : std::int32_t {
    Start = 0,
    Current = 1,
    End = 2,
};

struct UCharPointer {
    const char16_t* pointer;
};

static_assert(sizeof(UCharPointer) == 8);
static_assert(alignof(UCharPointer) == 8);

struct ForwardCharacterIterator {
    const void* vtable;
};

static_assert(offsetof(ForwardCharacterIterator, vtable) == 0);
static_assert(sizeof(ForwardCharacterIterator) == 8);
static_assert(alignof(ForwardCharacterIterator) == 8);

struct CharacterIterator {
    const void* vtable;
    std::int32_t textLength;
    std::int32_t pos;
    std::int32_t begin;
    std::int32_t end;
};

static_assert(offsetof(CharacterIterator, vtable) == 0);
static_assert(offsetof(CharacterIterator, textLength) == 8);
static_assert(offsetof(CharacterIterator, pos) == 12);
static_assert(offsetof(CharacterIterator, begin) == 16);
static_assert(offsetof(CharacterIterator, end) == 20);
static_assert(sizeof(CharacterIterator) == 24);
static_assert(alignof(CharacterIterator) == 8);

struct UCharCharacterIterator {
    const void* vtable;
    std::int32_t textLength;
    std::int32_t pos;
    std::int32_t begin;
    std::int32_t end;
    const char16_t* text;
};

static_assert(offsetof(UCharCharacterIterator, vtable) == 0);
static_assert(offsetof(UCharCharacterIterator, textLength) == 8);
static_assert(offsetof(UCharCharacterIterator, pos) == 12);
static_assert(offsetof(UCharCharacterIterator, begin) == 16);
static_assert(offsetof(UCharCharacterIterator, end) == 20);
static_assert(offsetof(UCharCharacterIterator, text) == 24);
static_assert(sizeof(UCharCharacterIterator) == 32);
static_assert(alignof(UCharCharacterIterator) == 8);

} // namespace Icu

extern "C" {

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(Icu::ForwardCharacterIterator* self);
void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorC2ERKS0__nid_postfix(
    Icu::ForwardCharacterIterator* self, const Icu::ForwardCharacterIterator* other);
void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD0Ev_nid_postfix(Icu::ForwardCharacterIterator* self);
void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD1Ev_nid_postfix(Icu::ForwardCharacterIterator* self);
void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD2Ev_nid_postfix(Icu::ForwardCharacterIterator* self);

void APS5_VABI _ZN6icu_6817CharacterIteratorC2Ev_nid_postfix(Icu::CharacterIterator* self);
void APS5_VABI _ZN6icu_6817CharacterIteratorC2Ei_nid_postfix(Icu::CharacterIterator* self, std::int32_t length);
void APS5_VABI _ZN6icu_6817CharacterIteratorC2Eii_nid_postfix(
    Icu::CharacterIterator* self, std::int32_t length, std::int32_t position);
void APS5_VABI _ZN6icu_6817CharacterIteratorC2Eiiii_nid_postfix(
    Icu::CharacterIterator* self, std::int32_t length, std::int32_t textBegin, std::int32_t textEnd, std::int32_t position);
void APS5_VABI _ZN6icu_6817CharacterIteratorC2ERKS0__nid_postfix(
    Icu::CharacterIterator* self, const Icu::CharacterIterator* that);
void APS5_VABI _ZN6icu_6817CharacterIteratorD0Ev_nid_postfix(Icu::CharacterIterator* self);
void APS5_VABI _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(Icu::CharacterIterator* self);
void APS5_VABI _ZN6icu_6817CharacterIteratorD2Ev_nid_postfix(Icu::CharacterIterator* self);
Icu::CharacterIterator* APS5_VABI _ZN6icu_6817CharacterIteratoraSERKS0__nid_postfix(
    Icu::CharacterIterator* self, const Icu::CharacterIterator* that);
char16_t APS5_VABI _ZN6icu_6817CharacterIterator12firstPostIncEv_nid_postfix(Icu::CharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6817CharacterIterator14first32PostIncEv_nid_postfix(Icu::CharacterIterator* self);

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1Ev_nid_postfix(Icu::UCharCharacterIterator* self);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2Ev_nid_postfix(Icu::UCharCharacterIterator* self);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length, std::int32_t position);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length, std::int32_t position);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEiiii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length,
    std::int32_t textBegin, std::int32_t textEnd, std::int32_t position);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEiiii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length,
    std::int32_t textBegin, std::int32_t textEnd, std::int32_t position);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD0Ev_nid_postfix(Icu::UCharCharacterIterator* self);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(Icu::UCharCharacterIterator* self);
void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD2Ev_nid_postfix(Icu::UCharCharacterIterator* self);
Icu::UCharCharacterIterator* APS5_VABI _ZN6icu_6822UCharCharacterIteratoraSERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that);
bool APS5_VABI _ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
    const Icu::UCharCharacterIterator* self, const Icu::ForwardCharacterIterator* that);
std::int32_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator8hashCodeEv_nid_postfix(const Icu::UCharCharacterIterator* self);
Icu::UCharCharacterIterator* APS5_VABI _ZNK6icu_6822UCharCharacterIterator5cloneEv_nid_postfix(const Icu::UCharCharacterIterator* self);
void* APS5_VABI _ZN6icu_6822UCharCharacterIterator16getStaticClassIDEv_nid_postfix();
void* APS5_VABI _ZNK6icu_6822UCharCharacterIterator17getDynamicClassIDEv_nid_postfix(const Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator5firstEv_nid_postfix(Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator12firstPostIncEv_nid_postfix(Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4lastEv_nid_postfix(Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator8setIndexEi_nid_postfix(Icu::UCharCharacterIterator* self, std::int32_t position);
char16_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix(const Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4nextEv_nid_postfix(Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator11nextPostIncEv_nid_postfix(Icu::UCharCharacterIterator* self);
std::int8_t APS5_VABI _ZN6icu_6822UCharCharacterIterator7hasNextEv_nid_postfix(Icu::UCharCharacterIterator* self);
char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator8previousEv_nid_postfix(Icu::UCharCharacterIterator* self);
std::int8_t APS5_VABI _ZN6icu_6822UCharCharacterIterator11hasPreviousEv_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator7first32Ev_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator14first32PostIncEv_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6last32Ev_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator10setIndex32Ei_nid_postfix(Icu::UCharCharacterIterator* self, std::int32_t position);
std::int32_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator9current32Ev_nid_postfix(const Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6next32Ev_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator13next32PostIncEv_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator10previous32Ev_nid_postfix(Icu::UCharCharacterIterator* self);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t delta, std::int32_t origin);
std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t delta, std::int32_t origin);
void APS5_VABI _ZN6icu_6822UCharCharacterIterator7setTextENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* newText, std::int32_t newTextLength);

}
