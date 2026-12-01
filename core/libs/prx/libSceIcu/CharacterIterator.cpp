// Derived from icu4c/source/common/chariter.cpp and uchriter.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): ForwardCharacterIterator, CharacterIterator, and UCharCharacterIterator.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/chariter.cpp
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uchriter.cpp
//
// The upstream files' notices, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 1999-2011, International Business Machines
//   Corporation and others.  All Rights Reserved.
//   Copyright (C) 1998-2012, International Business Machines Corporation and
//   others. All Rights Reserved.

#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utf16.h"
#include <climits>
#include <cstdint>

namespace {

char UCharCharacterIteratorClassId = 0;

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

template <typename Fn>
Fn ReadVtableSlot(const void* object, std::size_t slotIndex) {
    std::uintptr_t vtable = 0;
    if (!GuestCopyIn_nid_no_patch(&vtable, object, sizeof(vtable)) || vtable == 0) APS5_INVALID_ARG_EX;
    Fn fn = nullptr;
    const auto* slot = reinterpret_cast<const void*>(vtable + slotIndex * sizeof(Fn));
    if (!GuestCopyIn_nid_no_patch(&fn, slot, sizeof(fn)) || !fn) APS5_INVALID_ARG_EX;
    return fn;
}

using DynamicClassIdFn = void* (APS5_VABI*)(const Icu::ForwardCharacterIterator*);
using NextPostIncFn = char16_t (APS5_VABI*)(Icu::CharacterIterator*);
using Next32PostIncFn = std::int32_t (APS5_VABI*)(Icu::CharacterIterator*);

void* APS5_VABI PureVirtualDynamicClassId(const Icu::ForwardCharacterIterator*) {
    return nullptr;
}

bool APS5_VABI PureVirtualEquals(const Icu::ForwardCharacterIterator*, const Icu::ForwardCharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return false;
}

std::int32_t APS5_VABI PureVirtualHashCode(const Icu::ForwardCharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return 0;
}

char16_t APS5_VABI PureVirtualNextPostInc(Icu::ForwardCharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI PureVirtualNext32PostInc(Icu::ForwardCharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int8_t APS5_VABI PureVirtualHasNext(Icu::ForwardCharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return 0;
}

Icu::CharacterIterator* APS5_VABI PureVirtualClone(const Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return nullptr;
}

char16_t APS5_VABI PureVirtualCharMethod(Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI PureVirtualConstCharMethod(const Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI PureVirtualSetIndex(Icu::CharacterIterator*, std::int32_t) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI PureVirtualIntMethod(Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI PureVirtualConstIntMethod(const Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI PureVirtualSetIndex32(Icu::CharacterIterator*, std::int32_t) {
    APS5_INVALID_ARG_EX;
    return Icu::CharacterIteratorDone;
}

std::int8_t APS5_VABI PureVirtualHasPrevious(Icu::CharacterIterator*) {
    APS5_INVALID_ARG_EX;
    return 0;
}

std::int32_t APS5_VABI PureVirtualMove(Icu::CharacterIterator*, std::int32_t, std::int32_t) {
    APS5_INVALID_ARG_EX;
    return 0;
}

void APS5_VABI PureVirtualGetText(Icu::CharacterIterator*, void*) {
    NotImplemented_nid_no_patch("CharacterIterator::getText");
}

void APS5_VABI UnimplementedUCharGetText(Icu::UCharCharacterIterator*, void*) {
    NotImplemented_nid_no_patch("UCharCharacterIterator::getText");
}

struct ForwardCharacterIteratorVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::ForwardCharacterIterator*);
    void (APS5_VABI* deletingDestructor)(Icu::ForwardCharacterIterator*);
    DynamicClassIdFn getDynamicClassID;
    bool (APS5_VABI* equals)(const Icu::ForwardCharacterIterator*, const Icu::ForwardCharacterIterator*);
    std::int32_t (APS5_VABI* hashCode)(const Icu::ForwardCharacterIterator*);
    char16_t (APS5_VABI* nextPostInc)(Icu::ForwardCharacterIterator*);
    std::int32_t (APS5_VABI* next32PostInc)(Icu::ForwardCharacterIterator*);
    std::int8_t (APS5_VABI* hasNext)(Icu::ForwardCharacterIterator*);
};

struct CharacterIteratorVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::CharacterIterator*);
    void (APS5_VABI* deletingDestructor)(Icu::CharacterIterator*);
    void* (APS5_VABI* getDynamicClassID)(const Icu::ForwardCharacterIterator*);
    bool (APS5_VABI* equals)(const Icu::ForwardCharacterIterator*, const Icu::ForwardCharacterIterator*);
    std::int32_t (APS5_VABI* hashCode)(const Icu::ForwardCharacterIterator*);
    char16_t (APS5_VABI* nextPostInc)(Icu::ForwardCharacterIterator*);
    std::int32_t (APS5_VABI* next32PostInc)(Icu::ForwardCharacterIterator*);
    std::int8_t (APS5_VABI* hasNext)(Icu::ForwardCharacterIterator*);
    Icu::CharacterIterator* (APS5_VABI* clone)(const Icu::CharacterIterator*);
    char16_t (APS5_VABI* first)(Icu::CharacterIterator*);
    char16_t (APS5_VABI* firstPostInc)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* first32)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* first32PostInc)(Icu::CharacterIterator*);
    char16_t (APS5_VABI* last)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* last32)(Icu::CharacterIterator*);
    char16_t (APS5_VABI* setIndex)(Icu::CharacterIterator*, std::int32_t);
    std::int32_t (APS5_VABI* setIndex32)(Icu::CharacterIterator*, std::int32_t);
    char16_t (APS5_VABI* current)(const Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* current32)(const Icu::CharacterIterator*);
    char16_t (APS5_VABI* next)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* next32)(Icu::CharacterIterator*);
    char16_t (APS5_VABI* previous)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* previous32)(Icu::CharacterIterator*);
    std::int8_t (APS5_VABI* hasPrevious)(Icu::CharacterIterator*);
    std::int32_t (APS5_VABI* move)(Icu::CharacterIterator*, std::int32_t, std::int32_t);
    std::int32_t (APS5_VABI* move32)(Icu::CharacterIterator*, std::int32_t, std::int32_t);
    void (APS5_VABI* getText)(Icu::CharacterIterator*, void*);
};

struct UCharCharacterIteratorVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::UCharCharacterIterator*);
    void (APS5_VABI* deletingDestructor)(Icu::UCharCharacterIterator*);
    void* (APS5_VABI* getDynamicClassID)(const Icu::UCharCharacterIterator*);
    bool (APS5_VABI* equals)(const Icu::UCharCharacterIterator*, const Icu::ForwardCharacterIterator*);
    std::int32_t (APS5_VABI* hashCode)(const Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* nextPostInc)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* next32PostInc)(Icu::UCharCharacterIterator*);
    std::int8_t (APS5_VABI* hasNext)(Icu::UCharCharacterIterator*);
    Icu::UCharCharacterIterator* (APS5_VABI* clone)(const Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* first)(Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* firstPostInc)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* first32)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* first32PostInc)(Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* last)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* last32)(Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* setIndex)(Icu::UCharCharacterIterator*, std::int32_t);
    std::int32_t (APS5_VABI* setIndex32)(Icu::UCharCharacterIterator*, std::int32_t);
    char16_t (APS5_VABI* current)(const Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* current32)(const Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* next)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* next32)(Icu::UCharCharacterIterator*);
    char16_t (APS5_VABI* previous)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* previous32)(Icu::UCharCharacterIterator*);
    std::int8_t (APS5_VABI* hasPrevious)(Icu::UCharCharacterIterator*);
    std::int32_t (APS5_VABI* move)(Icu::UCharCharacterIterator*, std::int32_t, std::int32_t);
    std::int32_t (APS5_VABI* move32)(Icu::UCharCharacterIterator*, std::int32_t, std::int32_t);
    void (APS5_VABI* getText)(Icu::UCharCharacterIterator*, void*);
};

const ForwardCharacterIteratorVtable ForwardCharacterIteratorVtableInstance{
    0,
    nullptr,
    &_ZN6icu_6824ForwardCharacterIteratorD1Ev_nid_postfix,
    &_ZN6icu_6824ForwardCharacterIteratorD0Ev_nid_postfix,
    &PureVirtualDynamicClassId,
    &PureVirtualEquals,
    &PureVirtualHashCode,
    &PureVirtualNextPostInc,
    &PureVirtualNext32PostInc,
    &PureVirtualHasNext,
};

const CharacterIteratorVtable CharacterIteratorVtableInstance{
    0,
    nullptr,
    &_ZN6icu_6817CharacterIteratorD1Ev_nid_postfix,
    &_ZN6icu_6817CharacterIteratorD0Ev_nid_postfix,
    &PureVirtualDynamicClassId,
    &PureVirtualEquals,
    &PureVirtualHashCode,
    &PureVirtualNextPostInc,
    &PureVirtualNext32PostInc,
    &PureVirtualHasNext,
    &PureVirtualClone,
    &PureVirtualCharMethod,
    &_ZN6icu_6817CharacterIterator12firstPostIncEv_nid_postfix,
    &PureVirtualIntMethod,
    &_ZN6icu_6817CharacterIterator14first32PostIncEv_nid_postfix,
    &PureVirtualCharMethod,
    &PureVirtualIntMethod,
    &PureVirtualSetIndex,
    &PureVirtualSetIndex32,
    &PureVirtualConstCharMethod,
    &PureVirtualConstIntMethod,
    &PureVirtualCharMethod,
    &PureVirtualIntMethod,
    &PureVirtualCharMethod,
    &PureVirtualIntMethod,
    &PureVirtualHasPrevious,
    &PureVirtualMove,
    &PureVirtualMove,
    &PureVirtualGetText,
};

const UCharCharacterIteratorVtable UCharCharacterIteratorVtableInstance{
    0,
    nullptr,
    &_ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIteratorD0Ev_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIterator17getDynamicClassIDEv_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIterator8hashCodeEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator11nextPostIncEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator13next32PostIncEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator7hasNextEv_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIterator5cloneEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator5firstEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator12firstPostIncEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator7first32Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator14first32PostIncEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator4lastEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator6last32Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator8setIndexEi_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator10setIndex32Ei_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix,
    &_ZNK6icu_6822UCharCharacterIterator9current32Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator4nextEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator6next32Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator8previousEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator10previous32Ev_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator11hasPreviousEv_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix,
    &_ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix,
    &UnimplementedUCharGetText,
};

std::int32_t UCharLength(const char16_t* s) {
    std::int32_t len = 0;
    while (s[len] != 0) {
        ++len;
    }
    return len;
}

std::int32_t ResolveTextLength(const char16_t* p, std::int32_t length) {
    if (p == nullptr) {
        return 0;
    }
    return length >= 0 ? length : UCharLength(p);
}

} // namespace

extern "C" {

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(Icu::ForwardCharacterIterator* self) {
    Required(self);
    self->vtable = &ForwardCharacterIteratorVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorC2ERKS0__nid_postfix(
    Icu::ForwardCharacterIterator* self, const Icu::ForwardCharacterIterator* other) {
    Required(self);
    Required(other);
    self->vtable = &ForwardCharacterIteratorVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD2Ev_nid_postfix(Icu::ForwardCharacterIterator* self) {
    Required(self);
    self->vtable = &ForwardCharacterIteratorVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD1Ev_nid_postfix(Icu::ForwardCharacterIterator* self) {
    _ZN6icu_6824ForwardCharacterIteratorD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6824ForwardCharacterIteratorD0Ev_nid_postfix(Icu::ForwardCharacterIterator* self) {
    _ZN6icu_6824ForwardCharacterIteratorD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

void APS5_VABI _ZN6icu_6817CharacterIteratorC2Ev_nid_postfix(Icu::CharacterIterator* self) {
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(reinterpret_cast<Icu::ForwardCharacterIterator*>(self));
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    self->textLength = 0;
    self->pos = 0;
    self->begin = 0;
    self->end = 0;
}

void APS5_VABI _ZN6icu_6817CharacterIteratorC2Ei_nid_postfix(Icu::CharacterIterator* self, std::int32_t length) {
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(reinterpret_cast<Icu::ForwardCharacterIterator*>(self));
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    self->textLength = length < 0 ? 0 : length;
    self->pos = 0;
    self->begin = 0;
    self->end = self->textLength;
}

void APS5_VABI _ZN6icu_6817CharacterIteratorC2Eii_nid_postfix(
    Icu::CharacterIterator* self, std::int32_t length, std::int32_t position) {
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(reinterpret_cast<Icu::ForwardCharacterIterator*>(self));
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    self->textLength = length < 0 ? 0 : length;
    self->begin = 0;
    self->end = self->textLength;
    if (position < 0) {
        self->pos = 0;
    } else if (position > self->end) {
        self->pos = self->end;
    } else {
        self->pos = position;
    }
}

void APS5_VABI _ZN6icu_6817CharacterIteratorC2Eiiii_nid_postfix(
    Icu::CharacterIterator* self, std::int32_t length, std::int32_t textBegin, std::int32_t textEnd, std::int32_t position) {
    _ZN6icu_6824ForwardCharacterIteratorC2Ev_nid_postfix(reinterpret_cast<Icu::ForwardCharacterIterator*>(self));
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    self->textLength = length < 0 ? 0 : length;
    if (textBegin < 0) {
        textBegin = 0;
    } else if (textBegin > self->textLength) {
        textBegin = self->textLength;
    }
    if (textEnd < textBegin) {
        textEnd = textBegin;
    } else if (textEnd > self->textLength) {
        textEnd = self->textLength;
    }
    if (position < textBegin) {
        position = textBegin;
    } else if (position > textEnd) {
        position = textEnd;
    }
    self->begin = textBegin;
    self->end = textEnd;
    self->pos = position;
}

void APS5_VABI _ZN6icu_6817CharacterIteratorC2ERKS0__nid_postfix(
    Icu::CharacterIterator* self, const Icu::CharacterIterator* that) {
    Required(that);
    _ZN6icu_6824ForwardCharacterIteratorC2ERKS0__nid_postfix(
        reinterpret_cast<Icu::ForwardCharacterIterator*>(self),
        reinterpret_cast<const Icu::ForwardCharacterIterator*>(that));
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    self->textLength = that->textLength;
    self->pos = that->pos;
    self->begin = that->begin;
    self->end = that->end;
}

void APS5_VABI _ZN6icu_6817CharacterIteratorD2Ev_nid_postfix(Icu::CharacterIterator* self) {
    Required(self);
    self->vtable = &CharacterIteratorVtableInstance.completeDestructor;
    _ZN6icu_6824ForwardCharacterIteratorD2Ev_nid_postfix(reinterpret_cast<Icu::ForwardCharacterIterator*>(self));
}

void APS5_VABI _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(Icu::CharacterIterator* self) {
    _ZN6icu_6817CharacterIteratorD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6817CharacterIteratorD0Ev_nid_postfix(Icu::CharacterIterator* self) {
    _ZN6icu_6817CharacterIteratorD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

Icu::CharacterIterator* APS5_VABI _ZN6icu_6817CharacterIteratoraSERKS0__nid_postfix(
    Icu::CharacterIterator* self, const Icu::CharacterIterator* that) {
    Required(self);
    Required(that);
    self->textLength = that->textLength;
    self->pos = that->pos;
    self->begin = that->begin;
    self->end = that->end;
    return self;
}

char16_t APS5_VABI _ZN6icu_6817CharacterIterator12firstPostIncEv_nid_postfix(Icu::CharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    auto nextFn = ReadVtableSlot<NextPostIncFn>(self, 5);
    return nextFn(self);
}

std::int32_t APS5_VABI _ZN6icu_6817CharacterIterator14first32PostIncEv_nid_postfix(Icu::CharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    auto next32Fn = ReadVtableSlot<Next32PostIncFn>(self, 6);
    return next32Fn(self);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    _ZN6icu_6817CharacterIteratorC2Ev_nid_postfix(reinterpret_cast<Icu::CharacterIterator*>(self));
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    self->text = nullptr;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    _ZN6icu_6822UCharCharacterIteratorC1Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length) {
    const char16_t* p = Required(textPtr)->pointer;
    _ZN6icu_6817CharacterIteratorC2Ei_nid_postfix(
        reinterpret_cast<Icu::CharacterIterator*>(self), ResolveTextLength(p, length));
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    self->text = p;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length) {
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEi_nid_postfix(self, textPtr, length);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length, std::int32_t position) {
    const char16_t* p = Required(textPtr)->pointer;
    _ZN6icu_6817CharacterIteratorC2Eii_nid_postfix(
        reinterpret_cast<Icu::CharacterIterator*>(self), ResolveTextLength(p, length), position);
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    self->text = p;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length, std::int32_t position) {
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEii_nid_postfix(self, textPtr, length, position);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEiiii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length,
    std::int32_t textBegin, std::int32_t textEnd, std::int32_t position) {
    const char16_t* p = Required(textPtr)->pointer;
    _ZN6icu_6817CharacterIteratorC2Eiiii_nid_postfix(
        reinterpret_cast<Icu::CharacterIterator*>(self), ResolveTextLength(p, length), textBegin, textEnd, position);
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    self->text = p;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ENS_14ConstChar16PtrEiiii_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* textPtr, std::int32_t length,
    std::int32_t textBegin, std::int32_t textEnd, std::int32_t position) {
    _ZN6icu_6822UCharCharacterIteratorC1ENS_14ConstChar16PtrEiiii_nid_postfix(
        self, textPtr, length, textBegin, textEnd, position);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC1ERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that) {
    Required(that);
    _ZN6icu_6817CharacterIteratorC2ERKS0__nid_postfix(
        reinterpret_cast<Icu::CharacterIterator*>(self),
        reinterpret_cast<const Icu::CharacterIterator*>(that));
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    self->text = that->text;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorC2ERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that) {
    _ZN6icu_6822UCharCharacterIteratorC1ERKS0__nid_postfix(self, that);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD2Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->vtable = &UCharCharacterIteratorVtableInstance.completeDestructor;
    _ZN6icu_6817CharacterIteratorD2Ev_nid_postfix(reinterpret_cast<Icu::CharacterIterator*>(self));
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    _ZN6icu_6822UCharCharacterIteratorD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_6822UCharCharacterIteratorD0Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    _ZN6icu_6822UCharCharacterIteratorD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

Icu::UCharCharacterIterator* APS5_VABI _ZN6icu_6822UCharCharacterIteratoraSERKS0__nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharCharacterIterator* that) {
    Required(self);
    Required(that);
    _ZN6icu_6817CharacterIteratoraSERKS0__nid_postfix(
        reinterpret_cast<Icu::CharacterIterator*>(self),
        reinterpret_cast<const Icu::CharacterIterator*>(that));
    self->text = that->text;
    return self;
}

bool APS5_VABI _ZNK6icu_6822UCharCharacterIteratoreqERKNS_24ForwardCharacterIteratorE_nid_postfix(
    const Icu::UCharCharacterIterator* self, const Icu::ForwardCharacterIterator* that) {
    Required(self);
    Required(that);
    if (reinterpret_cast<const void*>(self) == reinterpret_cast<const void*>(that)) {
        return true;
    }
    auto getDynamicId = ReadVtableSlot<DynamicClassIdFn>(that, 2);
    if (getDynamicId(that) != _ZN6icu_6822UCharCharacterIterator16getStaticClassIDEv_nid_postfix()) {
        return false;
    }
    const auto* realThat = reinterpret_cast<const Icu::UCharCharacterIterator*>(that);
    return self->text == realThat->text &&
        self->textLength == realThat->textLength &&
        self->pos == realThat->pos &&
        self->begin == realThat->begin &&
        self->end == realThat->end;
}

std::int32_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator8hashCodeEv_nid_postfix(const Icu::UCharCharacterIterator* self) {
    Required(self);
    std::int32_t textHash = (self->text != nullptr && self->textLength > 0) ?
        ustr_hashUCharsN_nid_postfix(reinterpret_cast<const std::uint16_t*>(self->text), self->textLength) : 0;
    return textHash ^ self->pos ^ self->begin ^ self->end;
}

Icu::UCharCharacterIterator* APS5_VABI _ZNK6icu_6822UCharCharacterIterator5cloneEv_nid_postfix(
    const Icu::UCharCharacterIterator* self) {
    Required(self);
    auto* copy = static_cast<Icu::UCharCharacterIterator*>(uprv_malloc_nid_postfix(sizeof(Icu::UCharCharacterIterator)));
    if (copy == nullptr) {
        return nullptr;
    }
    _ZN6icu_6822UCharCharacterIteratorC1ERKS0__nid_postfix(copy, self);
    return copy;
}

void* APS5_VABI _ZN6icu_6822UCharCharacterIterator16getStaticClassIDEv_nid_postfix() {
    return &UCharCharacterIteratorClassId;
}

void* APS5_VABI _ZNK6icu_6822UCharCharacterIterator17getDynamicClassIDEv_nid_postfix(const Icu::UCharCharacterIterator*) {
    return _ZN6icu_6822UCharCharacterIterator16getStaticClassIDEv_nid_postfix();
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator5firstEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    if (self->pos < self->end && self->text != nullptr) {
        return self->text[self->pos];
    }
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator12firstPostIncEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    if (self->pos < self->end && self->text != nullptr) {
        return self->text[self->pos++];
    }
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4lastEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->end;
    if (self->pos > self->begin && self->text != nullptr) {
        return self->text[--self->pos];
    }
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator8setIndexEi_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t position) {
    Required(self);
    if (position < self->begin) {
        self->pos = self->begin;
    } else if (position > self->end) {
        self->pos = self->end;
    } else {
        self->pos = position;
    }
    if (self->pos < self->end && self->text != nullptr) {
        return self->text[self->pos];
    }
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator7currentEv_nid_postfix(const Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos >= self->begin && self->pos < self->end && self->text != nullptr) {
        return self->text[self->pos];
    }
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4nextEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos + 1 < self->end && self->text != nullptr) {
        return self->text[++self->pos];
    }
    self->pos = self->end;
    return Icu::CharacterIteratorDone;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator11nextPostIncEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos < self->end && self->text != nullptr) {
        return self->text[self->pos++];
    }
    return Icu::CharacterIteratorDone;
}

std::int8_t APS5_VABI _ZN6icu_6822UCharCharacterIterator7hasNextEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    return self->pos < self->end ? 1 : 0;
}

char16_t APS5_VABI _ZN6icu_6822UCharCharacterIterator8previousEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos > self->begin && self->text != nullptr) {
        return self->text[--self->pos];
    }
    return Icu::CharacterIteratorDone;
}

std::int8_t APS5_VABI _ZN6icu_6822UCharCharacterIterator11hasPreviousEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    return self->pos > self->begin ? 1 : 0;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator7first32Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    if (self->pos < self->end && self->text != nullptr) {
        std::int32_t i = self->pos;
        std::int32_t c = 0;
        U16_NEXT(self->text, i, self->end, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator14first32PostIncEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->begin;
    if (self->pos < self->end && self->text != nullptr) {
        std::int32_t c = 0;
        U16_NEXT(self->text, self->pos, self->end, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6last32Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    self->pos = self->end;
    if (self->pos > self->begin && self->text != nullptr) {
        std::int32_t c = 0;
        U16_PREV(self->text, self->begin, self->pos, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator10setIndex32Ei_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t position) {
    Required(self);
    if (position < self->begin) {
        position = self->begin;
    } else if (position > self->end) {
        position = self->end;
    }
    if (position < self->end && self->text != nullptr) {
        U16_SET_CP_START(self->text, self->begin, position);
        std::int32_t i = self->pos = position;
        std::int32_t c = 0;
        U16_NEXT(self->text, i, self->end, c);
        return c;
    }
    self->pos = position;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZNK6icu_6822UCharCharacterIterator9current32Ev_nid_postfix(const Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos >= self->begin && self->pos < self->end && self->text != nullptr) {
        std::int32_t c = 0;
        U16_GET(self->text, self->begin, self->pos, self->end, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6next32Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos < self->end && self->text != nullptr) {
        U16_FWD_1(self->text, self->pos, self->end);
        if (self->pos < self->end) {
            std::int32_t i = self->pos;
            std::int32_t c = 0;
            U16_NEXT(self->text, i, self->end, c);
            return c;
        }
    }
    self->pos = self->end;
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator13next32PostIncEv_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos < self->end && self->text != nullptr) {
        std::int32_t c = 0;
        U16_NEXT(self->text, self->pos, self->end, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator10previous32Ev_nid_postfix(Icu::UCharCharacterIterator* self) {
    Required(self);
    if (self->pos > self->begin && self->text != nullptr) {
        std::int32_t c = 0;
        U16_PREV(self->text, self->begin, self->pos, c);
        return c;
    }
    return Icu::CharacterIteratorDone;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator4moveEiNS_17CharacterIterator7EOriginE_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t delta, std::int32_t origin) {
    Required(self);
    std::int64_t target = self->pos;
    switch (origin) {
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::Start):
        target = static_cast<std::int64_t>(self->begin) + delta;
        break;
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::Current):
        target = static_cast<std::int64_t>(self->pos) + delta;
        break;
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::End):
        target = static_cast<std::int64_t>(self->end) + delta;
        break;
    default:
        break;
    }
    if (target < self->begin) {
        self->pos = self->begin;
    } else if (target > self->end) {
        self->pos = self->end;
    } else {
        self->pos = static_cast<std::int32_t>(target);
    }
    return self->pos;
}

std::int32_t APS5_VABI _ZN6icu_6822UCharCharacterIterator6move32EiNS_17CharacterIterator7EOriginE_nid_postfix(
    Icu::UCharCharacterIterator* self, std::int32_t delta, std::int32_t origin) {
    Required(self);
    switch (origin) {
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::Start):
        self->pos = self->begin;
        if (delta > 0 && self->text != nullptr) {
            U16_FWD_N(self->text, self->pos, self->end, delta);
        }
        break;
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::Current):
        if (delta > 0) {
            if (self->text != nullptr) {
                U16_FWD_N(self->text, self->pos, self->end, delta);
            }
        } else if (delta < 0 && self->text != nullptr) {
            std::int64_t back = -static_cast<std::int64_t>(delta);
            while (back > 0 && self->pos > self->begin) {
                U16_BACK_1(self->text, self->begin, self->pos);
                --back;
            }
        }
        break;
    case static_cast<std::int32_t>(Icu::CharacterIteratorOrigin::End):
        self->pos = self->end;
        if (delta < 0 && self->text != nullptr) {
            std::int64_t back = -static_cast<std::int64_t>(delta);
            while (back > 0 && self->pos > self->begin) {
                U16_BACK_1(self->text, self->begin, self->pos);
                --back;
            }
        }
        break;
    default:
        break;
    }
    return self->pos;
}

void APS5_VABI _ZN6icu_6822UCharCharacterIterator7setTextENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharCharacterIterator* self, const Icu::UCharPointer* newText, std::int32_t newTextLength) {
    Required(self);
    const char16_t* p = Required(newText)->pointer;
    self->text = p;
    if (p == nullptr || newTextLength < 0) {
        newTextLength = 0;
    }
    self->end = self->textLength = newTextLength;
    self->pos = self->begin = 0;
}

}
