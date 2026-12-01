#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>

namespace Icu {

struct UObject {
    const void* vtable;
};

static_assert(offsetof(UObject, vtable) == 0);
static_assert(sizeof(UObject) == 8);
static_assert(alignof(UObject) == 8);

struct UObjectVtable {
    std::ptrdiff_t offsetToTop;
    const void* typeInfo;
    void (APS5_VABI* completeDestructor)(UObject*);
    void (APS5_VABI* deletingDestructor)(UObject*);
    void* (APS5_VABI* getDynamicClassID)(const UObject*);
};

} // namespace Icu

extern "C" {

void* APS5_VABI _ZN6icu_687UMemorynwEm_nid_postfix(std::size_t size);
void APS5_VABI _ZN6icu_687UMemorydlEPv_nid_postfix(void* memory);
void* APS5_VABI _ZN6icu_687UMemorynaEm_nid_postfix(std::size_t size);
void APS5_VABI _ZN6icu_687UMemorydaEPv_nid_postfix(void* memory);
void APS5_VABI _ZN6icu_687UObjectD0Ev_nid_postfix(Icu::UObject* self);
void APS5_VABI _ZN6icu_687UObjectD1Ev_nid_postfix(Icu::UObject* self);
void APS5_VABI _ZN6icu_687UObjectD2Ev_nid_postfix(Icu::UObject* self);
void* APS5_VABI _ZNK6icu_687UObject17getDynamicClassIDEv_nid_postfix(const Icu::UObject* self);

}
