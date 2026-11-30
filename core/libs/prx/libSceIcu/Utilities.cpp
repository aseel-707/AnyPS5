#include "prx/libSceIcu/Utilities.hpp"
#include "prx/libc/include/General.hpp"
#include "propname.h"
#include "putilimp.h"
#include "uarrsort.h"
#include "unicode/udata.h"
#include "ustrfmt.h"
#include <cstdint>

namespace {

struct ComparatorBridge {
    Icu::ArrayComparator comparator;
    const void* context;
};

int32_t U_CALLCONV ForwardComparator(const void* context, const void* left, const void* right) {
    const auto& bridge = *static_cast<const ComparatorBridge*>(context);
    return bridge.comparator(bridge.context, left, right);
}

UErrorCode* Status(std::int32_t* error) {
    if (!error) APS5_INVALID_ARG_EX;
    return reinterpret_cast<UErrorCode*>(error);
}

} // namespace

extern "C" {

std::int32_t APS5_VABI uprv_compareASCIIPropertyNames_nid_postfix(const char* name1, const char* name2) {
    if (!name1 || !name2) APS5_INVALID_ARG_EX;
    return uprv_compareASCIIPropertyNames(name1, name2);
}

std::int8_t APS5_VABI uprv_pathIsAbsolute_nid_postfix(const char* path) {
    return uprv_pathIsAbsolute(path);
}

std::int32_t APS5_VABI uprv_itou_nid_postfix(char16_t* buffer, std::int32_t capacity, std::uint32_t value, std::uint32_t radix,
                                             std::int32_t minWidth) {
    if (!buffer && capacity > 0) APS5_INVALID_ARG_EX;
    return uprv_itou(buffer, capacity, value, radix, minWidth);
}

void APS5_VABI uprv_sortArray_nid_postfix(void* array, std::int32_t length, std::int32_t itemSize, Icu::ArrayComparator cmp,
                                          const void* context, std::int8_t sortStable, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    const ComparatorBridge bridge{cmp, context};
    uprv_sortArray(array, length, itemSize, cmp ? ForwardComparator : nullptr, cmp ? &bridge : nullptr, sortStable != 0, status);
}

std::int32_t APS5_VABI uprv_stableBinarySearch_nid_postfix(char* array, std::int32_t length, void* item, std::int32_t itemSize,
                                                           Icu::ArrayComparator cmp, const void* context) {
    if (!cmp) APS5_INVALID_ARG_EX;
    const ComparatorBridge bridge{cmp, context};
    return uprv_stableBinarySearch(array, length, item, itemSize, ForwardComparator, &bridge);
}

void APS5_VABI uprv_tzset_nid_postfix() {
    uprv_tzset();
}

std::int32_t APS5_VABI uprv_timezone_nid_postfix() {
    return uprv_timezone();
}

const char* APS5_VABI uprv_tzname_nid_postfix(std::int32_t index) {
    return uprv_tzname(index);
}

void APS5_VABI udata_setAppData_nid_postfix(const char* packageName, const void* data, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    udata_setAppData(packageName, data, status);
}

}
