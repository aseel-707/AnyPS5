#include "prx/libSceIcu/FormattedValueBackend.hpp"
#include "unicode/uformattedvalue.h"
#include <cstdint>
#include <memory>

namespace Icu::FormattedValueBackend {

const char16_t* GetString(const void* formattedValue, std::int32_t* length, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    std::int32_t len = 0;
    const char16_t* text = ufmtval_getString(
        static_cast<const UFormattedValue*>(formattedValue),
        length ? &len : nullptr,
        &local);
    *status = static_cast<std::int32_t>(local);
    if (length) *length = len;
    return text;
}

bool NextPosition(const void* formattedValue, ConstrainedFieldPositionState& state, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    std::unique_ptr<UConstrainedFieldPosition, decltype(&ucfpos_close)> cfpos(ucfpos_open(&local), ucfpos_close);
    if (U_FAILURE(local) || !cfpos) {
        *status = static_cast<std::int32_t>(local);
        return false;
    }
    if (state.constraint == ConstrainedFieldConstraint::Category) {
        ucfpos_constrainCategory(cfpos.get(), state.category, &local);
    } else if (state.constraint == ConstrainedFieldConstraint::Field) {
        ucfpos_constrainField(cfpos.get(), state.category, state.field, &local);
    }
    if (U_SUCCESS(local)) {
        ucfpos_setState(cfpos.get(), state.category, state.field, state.start, state.limit, &local);
    }
    if (U_SUCCESS(local)) {
        ucfpos_setInt64IterationContext(cfpos.get(), state.context, &local);
    }
    const bool hasMore = U_SUCCESS(local) &&
        ufmtval_nextPosition(static_cast<const UFormattedValue*>(formattedValue), cfpos.get(), &local) != 0;
    if (U_SUCCESS(local)) {
        UErrorCode queryStatus = U_ZERO_ERROR;
        state.category = ucfpos_getCategory(cfpos.get(), &queryStatus);
        state.field = ucfpos_getField(cfpos.get(), &queryStatus);
        ucfpos_getIndexes(cfpos.get(), &state.start, &state.limit, &queryStatus);
        state.context = ucfpos_getInt64IterationContext(cfpos.get(), &queryStatus);
    }
    *status = static_cast<std::int32_t>(local);
    return hasMore;
}

}
