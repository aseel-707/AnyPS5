#include "prx/libSceIcu/CharNames.hpp"
#include "prx/libc/include/General.hpp"
#include "unicode/uchar.h"
#include "uprops.h"
#include <cstdint>

namespace {

struct CharNamesCallback {
    Icu::EnumCharNamesCallback callback;
    void* context;
};

UBool U_CALLCONV ForwardCharName(void* context, UChar32 code, UCharNameChoice nameChoice, const char* name, int32_t length) {
    const auto& forward = *static_cast<const CharNamesCallback*>(context);
    return forward.callback(forward.context, code, static_cast<std::int32_t>(nameChoice), name, length);
}

UErrorCode* Status(std::int32_t* error) {
    if (!error) APS5_INVALID_ARG_EX;
    return reinterpret_cast<UErrorCode*>(error);
}

} // namespace

extern "C" {

std::int32_t APS5_VABI u_charName_nid_postfix(std::int32_t code, std::int32_t nameChoice, char* buffer,
                                              std::int32_t bufferLength, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0;
    return u_charName(code, static_cast<UCharNameChoice>(nameChoice), buffer, bufferLength, status);
}

std::int32_t APS5_VABI u_charFromName_nid_postfix(std::int32_t nameChoice, const char* name, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return 0xFFFF;
    return u_charFromName(static_cast<UCharNameChoice>(nameChoice), name, status);
}

void APS5_VABI u_enumCharNames_nid_postfix(std::int32_t start, std::int32_t limit, Icu::EnumCharNamesCallback fn, void* context,
                                           std::int32_t nameChoice, std::int32_t* error) {
    UErrorCode* status = Status(error);
    if (U_FAILURE(*status)) return;
    CharNamesCallback forward{fn, context};
    u_enumCharNames(start, limit, fn ? ForwardCharName : nullptr, fn ? &forward : nullptr,
                    static_cast<UCharNameChoice>(nameChoice), status);
}

std::int32_t APS5_VABI uprv_getMaxCharNameLength_nid_postfix() {
    return uprv_getMaxCharNameLength();
}

}
