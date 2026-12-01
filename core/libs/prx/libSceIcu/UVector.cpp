// Derived from icu4c/source/common/uvector.cpp and ustack.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): UVector and UStack.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uvector.cpp
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/ustack.cpp
//
// The upstream files' notices, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 1999-2013, International Business Machines Corporation and
//   others. All Rights Reserved.
//   Copyright (C) 2003-2011, International Business Machines
//   Corporation and others.  All Rights Reserved.

#include "prx/libSceIcu/UVector.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/utypes.h"
#include <algorithm>
#include <climits>
#include <cstdint>

namespace {

constexpr std::int32_t DefaultCapacity = 8;
constexpr std::int8_t HintKeyInteger = 0;
constexpr std::int8_t HintKeyPointer = 1;

char UVectorClassId = 0;
char UStackClassId = 0;

struct UVectorVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::UVector*);
    void (APS5_VABI* deletingDestructor)(Icu::UVector*);
    void* (APS5_VABI* getDynamicClassID)(const Icu::UVector*);
};

struct UStackVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(Icu::UStack*);
    void (APS5_VABI* deletingDestructor)(Icu::UStack*);
    void* (APS5_VABI* getDynamicClassID)(const Icu::UStack*);
};

const UVectorVtable UVectorVtableInstance{
    0,
    nullptr,
    &_ZN6icu_687UVectorD1Ev_nid_postfix,
    &_ZN6icu_687UVectorD0Ev_nid_postfix,
    &_ZNK6icu_687UVector17getDynamicClassIDEv_nid_postfix,
};

const UStackVtable UStackVtableInstance{
    0,
    nullptr,
    &_ZN6icu_686UStackD1Ev_nid_postfix,
    &_ZN6icu_686UStackD0Ev_nid_postfix,
    &_ZNK6icu_686UStack17getDynamicClassIDEv_nid_postfix,
};

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

bool Failed(std::int32_t errorCode) {
    return errorCode > U_ZERO_ERROR;
}

} // namespace

extern "C" {

void* APS5_VABI _ZN6icu_687UVector16getStaticClassIDEv_nid_postfix() {
    return &UVectorClassId;
}

void* APS5_VABI _ZNK6icu_687UVector17getDynamicClassIDEv_nid_postfix(const Icu::UVector*) {
    return _ZN6icu_687UVector16getStaticClassIDEv_nid_postfix();
}

void APS5_VABI _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    self->vtable = &UVectorVtableInstance.completeDestructor;
    self->count = 0;
    self->capacity = 0;
    self->elements = nullptr;
    self->deleter = d;
    self->comparer = c;
    _ZN6icu_687UVector5_initEiR10UErrorCode_nid_postfix(self, initialCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, d, c, initialCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC1ER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* status) {
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, nullptr, nullptr, DefaultCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC2ER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* status) {
    _ZN6icu_687UVectorC1ER10UErrorCode_nid_postfix(self, status);
}

void APS5_VABI _ZN6icu_687UVectorC1EiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, nullptr, nullptr, initialCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC2EiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_687UVectorC1EiR10UErrorCode_nid_postfix(self, initialCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status) {
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, d, c, DefaultCapacity, status);
}

void APS5_VABI _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status) {
    _ZN6icu_687UVectorC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(self, d, c, status);
}

void APS5_VABI _ZN6icu_687UVector5_initEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    if (Failed(*status)) {
        return;
    }
    if (initialCapacity < 1 || initialCapacity > static_cast<std::int32_t>(INT32_MAX / sizeof(UHashTok))) {
        initialCapacity = DefaultCapacity;
    }
    self->elements = static_cast<UHashTok*>(
        uprv_malloc_nid_postfix(sizeof(UHashTok) * static_cast<std::size_t>(initialCapacity)));
    if (self->elements == nullptr) {
        *status = U_MEMORY_ALLOCATION_ERROR;
    } else {
        self->capacity = initialCapacity;
    }
}

void APS5_VABI _ZN6icu_687UVectorD2Ev_nid_postfix(Icu::UVector* self) {
    Required(self);
    self->vtable = &UVectorVtableInstance.completeDestructor;
    _ZN6icu_687UVector17removeAllElementsEv_nid_postfix(self);
    if (self->elements != nullptr) {
        IcuReleaseMemory_nid_no_patch(self->elements);
        self->elements = nullptr;
    }
}

void APS5_VABI _ZN6icu_687UVectorD1Ev_nid_postfix(Icu::UVector* self) {
    _ZN6icu_687UVectorD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_687UVectorD0Ev_nid_postfix(Icu::UVector* self) {
    _ZN6icu_687UVectorD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

void APS5_VABI _ZN6icu_687UVector6assignERKS0_PFvP8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, const Icu::UVector* other, Icu::ElementAssigner assign, std::int32_t* ec) {
    Required(self);
    Required(other);
    Required(ec);
    if (self == other) {
        return;
    }
    if (other->count > 0) {
        Required(assign);
    }
    if (_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, other->count, ec)) {
        _ZN6icu_687UVector7setSizeEiR10UErrorCode_nid_postfix(self, other->count, ec);
        if (!Failed(*ec)) {
            for (std::int32_t i = 0; i < other->count; ++i) {
                if (self->elements[i].pointer != nullptr && self->deleter != nullptr) {
                    self->deleter(self->elements[i].pointer);
                }
                assign(&self->elements[i], const_cast<UHashTok*>(&other->elements[i]));
            }
        }
    }
}

bool APS5_VABI _ZN6icu_687UVectoreqERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    if (self->count != other->count) {
        return false;
    }
    if (self->comparer != nullptr) {
        for (std::int32_t i = 0; i < self->count; ++i) {
            if (!self->comparer(self->elements[i], other->elements[i])) {
                return false;
            }
        }
    }
    return true;
}

std::int8_t APS5_VABI _ZNK6icu_687UVector6equalsERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    if (self->count != other->count) {
        return 0;
    }
    if (self->comparer == nullptr) {
        for (std::int32_t i = 0; i < self->count; ++i) {
            if (self->elements[i].pointer != other->elements[i].pointer) {
                return 0;
            }
        }
    } else {
        UHashTok key{};
        for (std::int32_t i = 0; i < self->count; ++i) {
            key.pointer = const_cast<UHashTok*>(&other->elements[i]);
            if (!self->comparer(key, self->elements[i])) {
                return 0;
            }
        }
    }
    return 1;
}

void APS5_VABI _ZN6icu_687UVector10addElementEPvR10UErrorCode_nid_postfix(Icu::UVector* self, void* obj, std::int32_t* status) {
    Required(self);
    Required(status);
    if (self->count >= INT32_MAX) {
        if (!Failed(*status)) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
        if (self->deleter != nullptr) {
            self->deleter(obj);
        }
        return;
    }
    if (_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, self->count + 1, status)) {
        self->elements[self->count++].pointer = obj;
    } else if (self->deleter != nullptr) {
        self->deleter(obj);
    }
}

void APS5_VABI _ZN6icu_687UVector10addElementEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t elem, std::int32_t* status) {
    Required(self);
    Required(status);
    if (self->count >= INT32_MAX) {
        if (!Failed(*status)) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
        return;
    }
    if (_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, self->count + 1, status)) {
        self->elements[self->count].pointer = nullptr;
        self->elements[self->count].integer = elem;
        ++self->count;
    }
}

void APS5_VABI _ZN6icu_687UVector12setElementAtEPvi_nid_postfix(Icu::UVector* self, void* obj, std::int32_t index) {
    Required(self);
    if (0 <= index && index < self->count) {
        if (self->elements[index].pointer != nullptr && self->deleter != nullptr) {
            self->deleter(self->elements[index].pointer);
        }
        self->elements[index].pointer = obj;
    } else if (self->deleter != nullptr) {
        self->deleter(obj);
    }
}

void APS5_VABI _ZN6icu_687UVector12setElementAtEii_nid_postfix(Icu::UVector* self, std::int32_t elem, std::int32_t index) {
    Required(self);
    if (0 <= index && index < self->count) {
        self->elements[index].pointer = nullptr;
        self->elements[index].integer = elem;
    }
}

void APS5_VABI _ZN6icu_687UVector15insertElementAtEPviR10UErrorCode_nid_postfix(
    Icu::UVector* self, void* obj, std::int32_t index, std::int32_t* status) {
    Required(self);
    Required(status);
    if (self->count >= INT32_MAX) {
        if (!Failed(*status)) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
        if (self->deleter != nullptr) {
            self->deleter(obj);
        }
        return;
    }
    if (_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, self->count + 1, status)) {
        if (0 <= index && index <= self->count) {
            for (std::int32_t i = self->count; i > index; --i) {
                self->elements[i] = self->elements[i - 1];
            }
            self->elements[index].pointer = obj;
            ++self->count;
        } else {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
    }
    if (Failed(*status) && self->deleter != nullptr) {
        self->deleter(obj);
    }
}

void APS5_VABI _ZN6icu_687UVector15insertElementAtEiiR10UErrorCode_nid_postfix(
    Icu::UVector* self, std::int32_t elem, std::int32_t index, std::int32_t* status) {
    Required(self);
    Required(status);
    if (self->count >= INT32_MAX) {
        if (!Failed(*status)) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
        return;
    }
    if (_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, self->count + 1, status)) {
        if (0 <= index && index <= self->count) {
            for (std::int32_t i = self->count; i > index; --i) {
                self->elements[i] = self->elements[i - 1];
            }
            self->elements[index].pointer = nullptr;
            self->elements[index].integer = elem;
            ++self->count;
        } else {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
        }
    }
}

void* APS5_VABI _ZNK6icu_687UVector9elementAtEi_nid_postfix(const Icu::UVector* self, std::int32_t index) {
    Required(self);
    return (0 <= index && index < self->count) ? self->elements[index].pointer : nullptr;
}

std::int32_t APS5_VABI _ZNK6icu_687UVector10elementAtiEi_nid_postfix(const Icu::UVector* self, std::int32_t index) {
    Required(self);
    return (0 <= index && index < self->count) ? self->elements[index].integer : 0;
}

std::int8_t APS5_VABI _ZNK6icu_687UVector11containsAllERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    for (std::int32_t i = 0; i < other->count; ++i) {
        if (_ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(self, other->elements[i], 0, HintKeyInteger) < 0) {
            return 0;
        }
    }
    return 1;
}

std::int8_t APS5_VABI _ZNK6icu_687UVector12containsNoneERKS0__nid_postfix(const Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    for (std::int32_t i = 0; i < other->count; ++i) {
        if (_ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(self, other->elements[i], 0, HintKeyInteger) >= 0) {
            return 0;
        }
    }
    return 1;
}

std::int8_t APS5_VABI _ZN6icu_687UVector9removeAllERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    std::int8_t changed = 0;
    for (std::int32_t i = 0; i < other->count; ++i) {
        std::int32_t j = _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(self, other->elements[i], 0, HintKeyInteger);
        if (j >= 0) {
            _ZN6icu_687UVector15removeElementAtEi_nid_postfix(self, j);
            changed = 1;
        }
    }
    return changed;
}

std::int8_t APS5_VABI _ZN6icu_687UVector9retainAllERKS0__nid_postfix(Icu::UVector* self, const Icu::UVector* other) {
    Required(self);
    Required(other);
    std::int8_t changed = 0;
    for (std::int32_t j = self->count - 1; j >= 0; --j) {
        std::int32_t i = _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(other, self->elements[j], 0, HintKeyInteger);
        if (i < 0) {
            _ZN6icu_687UVector15removeElementAtEi_nid_postfix(self, j);
            changed = 1;
        }
    }
    return changed;
}

void APS5_VABI _ZN6icu_687UVector15removeElementAtEi_nid_postfix(Icu::UVector* self, std::int32_t index) {
    Required(self);
    void* e = _ZN6icu_687UVector15orphanElementAtEi_nid_postfix(self, index);
    if (e != nullptr && self->deleter != nullptr) {
        self->deleter(e);
    }
}

std::int8_t APS5_VABI _ZN6icu_687UVector13removeElementEPv_nid_postfix(Icu::UVector* self, void* obj) {
    Required(self);
    std::int32_t i = _ZNK6icu_687UVector7indexOfEPvi_nid_postfix(self, obj, 0);
    if (i >= 0) {
        _ZN6icu_687UVector15removeElementAtEi_nid_postfix(self, i);
        return 1;
    }
    return 0;
}

void APS5_VABI _ZN6icu_687UVector17removeAllElementsEv_nid_postfix(Icu::UVector* self) {
    Required(self);
    if (self->deleter != nullptr) {
        for (std::int32_t i = 0; i < self->count; ++i) {
            if (self->elements[i].pointer != nullptr) {
                self->deleter(self->elements[i].pointer);
            }
        }
    }
    self->count = 0;
}

std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfEPvi_nid_postfix(const Icu::UVector* self, void* obj, std::int32_t startIndex) {
    UHashTok key{};
    key.pointer = obj;
    return _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(self, key, startIndex, HintKeyPointer);
}

std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfEii_nid_postfix(const Icu::UVector* self, std::int32_t obj, std::int32_t startIndex) {
    UHashTok key{};
    key.integer = obj;
    return _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(self, key, startIndex, HintKeyInteger);
}

std::int32_t APS5_VABI _ZNK6icu_687UVector7indexOfE8UElementia_nid_postfix(
    const Icu::UVector* self, UHashTok key, std::int32_t startIndex, std::int8_t hint) {
    Required(self);
    if (startIndex < 0) {
        startIndex = 0;
    }
    if (self->comparer != nullptr) {
        for (std::int32_t i = startIndex; i < self->count; ++i) {
            if (self->comparer(key, self->elements[i])) {
                return i;
            }
        }
    } else {
        for (std::int32_t i = startIndex; i < self->count; ++i) {
            if ((hint & HintKeyPointer) != 0) {
                if (key.pointer == self->elements[i].pointer) {
                    return i;
                }
            } else {
                if (key.integer == self->elements[i].integer) {
                    return i;
                }
            }
        }
    }
    return -1;
}

std::int8_t APS5_VABI _ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(
    Icu::UVector* self, std::int32_t minimumCapacity, std::int32_t* status) {
    Required(self);
    Required(status);
    if (Failed(*status)) {
        return 0;
    }
    if (minimumCapacity < 0) {
        *status = U_ILLEGAL_ARGUMENT_ERROR;
        return 0;
    }
    if (self->capacity < minimumCapacity) {
        if (self->capacity > (INT32_MAX - 1) / 2) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
            return 0;
        }
        std::int32_t newCap = self->capacity * 2;
        if (newCap < minimumCapacity) {
            newCap = minimumCapacity;
        }
        if (newCap > static_cast<std::int32_t>(INT32_MAX / sizeof(UHashTok))) {
            *status = U_ILLEGAL_ARGUMENT_ERROR;
            return 0;
        }
        auto* newElems = static_cast<UHashTok*>(
            uprv_realloc_nid_postfix(self->elements, sizeof(UHashTok) * static_cast<std::size_t>(newCap)));
        if (newElems == nullptr) {
            *status = U_MEMORY_ALLOCATION_ERROR;
            return 0;
        }
        self->elements = newElems;
        self->capacity = newCap;
    }
    return 1;
}

void APS5_VABI _ZN6icu_687UVector7setSizeEiR10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t newSize, std::int32_t* status) {
    Required(self);
    Required(status);
    if (!_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, newSize, status)) {
        return;
    }
    if (newSize > self->count) {
        UHashTok empty{};
        empty.pointer = nullptr;
        for (std::int32_t i = self->count; i < newSize; ++i) {
            self->elements[i] = empty;
        }
    } else {
        for (std::int32_t i = self->count - 1; i >= newSize; --i) {
            _ZN6icu_687UVector15removeElementAtEi_nid_postfix(self, i);
        }
    }
    self->count = newSize;
}

void** APS5_VABI _ZNK6icu_687UVector7toArrayEPPv_nid_postfix(const Icu::UVector* self, void** result) {
    Required(self);
    if (self->count > 0) {
        Required(result);
    }
    void** a = result;
    for (std::int32_t i = 0; i < self->count; ++i) {
        *a++ = self->elements[i].pointer;
    }
    return result;
}

GuestUObjectDeleter APS5_VABI _ZN6icu_687UVector10setDeleterEPFvPvE_nid_postfix(Icu::UVector* self, GuestUObjectDeleter d) {
    Required(self);
    GuestUObjectDeleter old = self->deleter;
    self->deleter = d;
    return old;
}

UKeyComparator APS5_VABI _ZN6icu_687UVector11setComparerEPFa8UElementS1_E_nid_postfix(Icu::UVector* self, UKeyComparator d) {
    Required(self);
    UKeyComparator old = self->comparer;
    self->comparer = d;
    return old;
}

void* APS5_VABI _ZN6icu_687UVector15orphanElementAtEi_nid_postfix(Icu::UVector* self, std::int32_t index) {
    Required(self);
    void* e = nullptr;
    if (0 <= index && index < self->count) {
        e = self->elements[index].pointer;
        for (std::int32_t i = index; i < self->count - 1; ++i) {
            self->elements[i] = self->elements[i + 1];
        }
        --self->count;
    }
    return e;
}

void APS5_VABI _ZN6icu_687UVector12sortedInsertE8UElementPFaS1_S1_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, UHashTok e, Icu::ElementComparator compare, std::int32_t* ec) {
    Required(self);
    Required(ec);
    if (self->count >= INT32_MAX) {
        if (!Failed(*ec)) {
            *ec = U_ILLEGAL_ARGUMENT_ERROR;
        }
        if (self->deleter != nullptr) {
            self->deleter(e.pointer);
        }
        return;
    }
    if (!_ZN6icu_687UVector14ensureCapacityEiR10UErrorCode_nid_postfix(self, self->count + 1, ec)) {
        if (self->deleter != nullptr) {
            self->deleter(e.pointer);
        }
        return;
    }
    Required(compare);
    std::int32_t min = 0;
    std::int32_t max = self->count;
    while (min != max) {
        std::int32_t probe = min + (max - min) / 2;
        std::int8_t c = compare(self->elements[probe], e);
        if (c > 0) {
            max = probe;
        } else {
            min = probe + 1;
        }
    }
    for (std::int32_t i = self->count; i > min; --i) {
        self->elements[i] = self->elements[i - 1];
    }
    self->elements[min] = e;
    ++self->count;
}

void APS5_VABI _ZN6icu_687UVector12sortedInsertEPvPFa8UElementS2_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, void* obj, Icu::ElementComparator compare, std::int32_t* ec) {
    UHashTok e{};
    e.pointer = obj;
    _ZN6icu_687UVector12sortedInsertE8UElementPFaS1_S1_ER10UErrorCode_nid_postfix(self, e, compare, ec);
}

void APS5_VABI _ZN6icu_687UVector12sortedInsertEiPFa8UElementS1_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, std::int32_t obj, Icu::ElementComparator compare, std::int32_t* ec) {
    UHashTok e{};
    e.integer = obj;
    _ZN6icu_687UVector12sortedInsertE8UElementPFaS1_S1_ER10UErrorCode_nid_postfix(self, e, compare, ec);
}

void APS5_VABI _ZN6icu_687UVector5sortiER10UErrorCode_nid_postfix(Icu::UVector* self, std::int32_t* ec) {
    Required(self);
    Required(ec);
    if (!Failed(*ec) && self->count > 1) {
        std::stable_sort(self->elements, self->elements + self->count,
            [](const UHashTok& left, const UHashTok& right) {
                return left.integer < right.integer;
            });
    }
}

void APS5_VABI _ZN6icu_687UVector4sortEPFa8UElementS1_ER10UErrorCode_nid_postfix(
    Icu::UVector* self, Icu::ElementComparator compare, std::int32_t* ec) {
    Required(self);
    Required(ec);
    if (!Failed(*ec) && self->count > 1) {
        Required(compare);
        std::stable_sort(self->elements, self->elements + self->count,
            [compare](const UHashTok& left, const UHashTok& right) {
                return compare(left, right) < 0;
            });
    }
}

void APS5_VABI _ZN6icu_687UVector19sortWithUComparatorEPFiPKvS2_S2_ES2_R10UErrorCode_nid_postfix(
    Icu::UVector* self, Icu::SortComparator compare, const void* context, std::int32_t* ec) {
    Required(self);
    Required(ec);
    if (!Failed(*ec) && self->count > 1) {
        Required(compare);
        std::stable_sort(self->elements, self->elements + self->count,
            [compare, context](const UHashTok& left, const UHashTok& right) {
                return compare(context, &left, &right) < 0;
            });
    }
}

void* APS5_VABI _ZN6icu_686UStack16getStaticClassIDEv_nid_postfix() {
    return &UStackClassId;
}

void* APS5_VABI _ZNK6icu_686UStack17getDynamicClassIDEv_nid_postfix(const Icu::UStack*) {
    return _ZN6icu_686UStack16getStaticClassIDEv_nid_postfix();
}

void APS5_VABI _ZN6icu_686UStackC1ER10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t* status) {
    Required(self);
    _ZN6icu_687UVectorC2ER10UErrorCode_nid_postfix(self, status);
    self->vtable = &UStackVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_686UStackC2ER10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t* status) {
    _ZN6icu_686UStackC1ER10UErrorCode_nid_postfix(self, status);
}

void APS5_VABI _ZN6icu_686UStackC1EiR10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    _ZN6icu_687UVectorC2EiR10UErrorCode_nid_postfix(self, initialCapacity, status);
    self->vtable = &UStackVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_686UStackC2EiR10UErrorCode_nid_postfix(Icu::UStack* self, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_686UStackC1EiR10UErrorCode_nid_postfix(self, initialCapacity, status);
}

void APS5_VABI _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status) {
    Required(self);
    _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(self, d, c, status);
    self->vtable = &UStackVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t* status) {
    _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_ER10UErrorCode_nid_postfix(self, d, c, status);
}

void APS5_VABI _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status) {
    Required(self);
    _ZN6icu_687UVectorC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, d, c, initialCapacity, status);
    self->vtable = &UStackVtableInstance.completeDestructor;
}

void APS5_VABI _ZN6icu_686UStackC2EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(
    Icu::UStack* self, GuestUObjectDeleter d, UKeyComparator c, std::int32_t initialCapacity, std::int32_t* status) {
    _ZN6icu_686UStackC1EPFvPvEPFa8UElementS4_EiR10UErrorCode_nid_postfix(self, d, c, initialCapacity, status);
}

void APS5_VABI _ZN6icu_686UStackD2Ev_nid_postfix(Icu::UStack* self) {
    Required(self);
    self->vtable = &UStackVtableInstance.completeDestructor;
    _ZN6icu_687UVectorD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_686UStackD1Ev_nid_postfix(Icu::UStack* self) {
    _ZN6icu_686UStackD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_686UStackD0Ev_nid_postfix(Icu::UStack* self) {
    _ZN6icu_686UStackD1Ev_nid_postfix(self);
    IcuReleaseMemory_nid_no_patch(self);
}

void* APS5_VABI _ZN6icu_686UStack3popEv_nid_postfix(Icu::UStack* self) {
    Required(self);
    std::int32_t n = self->count - 1;
    void* result = nullptr;
    if (n >= 0) {
        result = _ZN6icu_687UVector15orphanElementAtEi_nid_postfix(self, n);
    }
    return result;
}

std::int32_t APS5_VABI _ZN6icu_686UStack4popiEv_nid_postfix(Icu::UStack* self) {
    Required(self);
    std::int32_t n = self->count - 1;
    std::int32_t result = 0;
    if (n >= 0) {
        result = _ZNK6icu_687UVector10elementAtiEi_nid_postfix(self, n);
        _ZN6icu_687UVector15removeElementAtEi_nid_postfix(self, n);
    }
    return result;
}

std::int32_t APS5_VABI _ZNK6icu_686UStack6searchEPv_nid_postfix(const Icu::UStack* self, void* obj) {
    Required(self);
    std::int32_t i = _ZNK6icu_687UVector7indexOfEPvi_nid_postfix(self, obj, 0);
    return (i >= 0) ? self->count - i : i;
}

}
