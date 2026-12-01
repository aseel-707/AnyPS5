// Derived from icu4c/source/common/uobject.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): UMemory and UObject.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uobject.cpp
//
// The upstream file's notice, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 2002-2012, International Business Machines
//   Corporation and others.  All Rights Reserved.

#include "prx/libSceIcu/UObject.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include <cstddef>

namespace {

const Icu::UObjectVtable UObjectVtableInstance{
    0,
    nullptr,
    &_ZN6icu_687UObjectD1Ev_nid_postfix,
    &_ZN6icu_687UObjectD0Ev_nid_postfix,
    &_ZNK6icu_687UObject17getDynamicClassIDEv_nid_postfix,
};

} // namespace

extern "C" {

void* APS5_VABI _ZN6icu_687UMemorynwEm_nid_postfix(std::size_t size) {
    return uprv_malloc_nid_postfix(size);
}

void APS5_VABI _ZN6icu_687UMemorydlEPv_nid_postfix(void* memory) {
    if (memory != nullptr) {
        IcuReleaseMemory_nid_no_patch(memory);
    }
}

void* APS5_VABI _ZN6icu_687UMemorynaEm_nid_postfix(std::size_t size) {
    return uprv_malloc_nid_postfix(size);
}

void APS5_VABI _ZN6icu_687UMemorydaEPv_nid_postfix(void* memory) {
    if (memory != nullptr) {
        IcuReleaseMemory_nid_no_patch(memory);
    }
}

void APS5_VABI _ZN6icu_687UObjectD2Ev_nid_postfix(Icu::UObject* self) {
    if (self != nullptr) {
        self->vtable = &UObjectVtableInstance.completeDestructor;
    }
}

void APS5_VABI _ZN6icu_687UObjectD1Ev_nid_postfix(Icu::UObject* self) {
    _ZN6icu_687UObjectD2Ev_nid_postfix(self);
}

void APS5_VABI _ZN6icu_687UObjectD0Ev_nid_postfix(Icu::UObject* self) {
    _ZN6icu_687UObjectD1Ev_nid_postfix(self);
    _ZN6icu_687UMemorydlEPv_nid_postfix(self);
}

void* APS5_VABI _ZNK6icu_687UObject17getDynamicClassIDEv_nid_postfix(const Icu::UObject*) {
    return nullptr;
}

}
