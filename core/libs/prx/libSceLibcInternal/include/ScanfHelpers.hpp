#pragma once

#include "SceTypes.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>

using DinkumScanfCallback = int (APS5_VABI *)(void* arg, int ch, int getFlag);

struct DinkumScanfState {
    DinkumScanfCallback pfn;
    void* arg;
    alignas(8) VaList va;
    const char* s;
    int nchar;
    int nget;
    int width;
    std::size_t prec;
    char noconv;
    char qual;
    char stored;
    char secure;
    char sep;
};

static_assert(sizeof(DinkumScanfState) == 80);
static_assert(offsetof(DinkumScanfState, pfn) == 0);
static_assert(offsetof(DinkumScanfState, arg) == 8);
static_assert(offsetof(DinkumScanfState, va) == 16);
static_assert(offsetof(DinkumScanfState, s) == 40);
static_assert(offsetof(DinkumScanfState, nchar) == 48);
static_assert(offsetof(DinkumScanfState, nget) == 52);
static_assert(offsetof(DinkumScanfState, width) == 56);
static_assert(offsetof(DinkumScanfState, prec) == 64);
static_assert(offsetof(DinkumScanfState, noconv) == 72);
static_assert(offsetof(DinkumScanfState, qual) == 73);
static_assert(offsetof(DinkumScanfState, stored) == 74);
static_assert(offsetof(DinkumScanfState, secure) == 75);
static_assert(offsetof(DinkumScanfState, sep) == 76);

extern "C" {

int APS5_VABI _Getfld_nid_postfix(DinkumScanfState* state);
int APS5_VABI _Getfloat_nid_postfix(DinkumScanfState* state);
int APS5_VABI _Getint_nid_postfix(DinkumScanfState* state);
int APS5_VABI _Getstr_nid_postfix(DinkumScanfState* state, int mode);

}
