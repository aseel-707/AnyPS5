#include "prx/libSceIcu/FormattedValueBackend.hpp"
#include "formattedval_impl.h"
#include "unicode/formattedvalue.h"
#include "unicode/utypes.h"

namespace Icu::FormattedValueBackend {

const char16_t* GetString(const void* formattedValue, std::int32_t* length, std::int32_t* status) {
    auto local = static_cast<UErrorCode>(*status);
    const char16_t* text = ufmtval_getString(static_cast<const UFormattedValue*>(formattedValue), length, &local);
    *status = static_cast<std::int32_t>(local);
    return text;
}

bool NextPosition(const void* formattedValue, ConstrainedFieldPositionState& state, std::int32_t* status) {
    icu::ConstrainedFieldPosition position;
    if (state.constraint == ConstrainedFieldConstraint::Category) position.constrainCategory(state.category);
    if (state.constraint == ConstrainedFieldConstraint::Field) position.constrainField(state.category, state.field);
    position.setState(state.category, state.field, state.start, state.limit);
    position.setInt64IterationContext(state.context);
    auto local = static_cast<UErrorCode>(*status);
    const auto* impl = icu::UFormattedValueApiHelper::validate(static_cast<const UFormattedValue*>(formattedValue), local);
    const bool found = impl && impl->fFormattedValue->nextPosition(position, local);
    *status = static_cast<std::int32_t>(local);
    if (U_SUCCESS(local)) {
        state.category = position.getCategory();
        state.field = position.getField();
        state.start = position.getStart();
        state.limit = position.getLimit();
        state.context = position.getInt64IterationContext();
    }
    return found;
}

}
