#pragma once
#include <cstdint>

struct UConstrainedFieldPosition;

namespace Icu {

enum class ConstrainedFieldConstraint : std::int8_t {
    None,
    Category,
    Field
};

struct ConstrainedFieldPositionState {
    std::int32_t category = 0;
    std::int32_t field = 0;
    std::int32_t start = 0;
    std::int32_t limit = 0;
    std::int64_t context = 0;
    ConstrainedFieldConstraint constraint = ConstrainedFieldConstraint::None;
};

bool ReadConstrainedFieldPosition(const UConstrainedFieldPosition* handle, ConstrainedFieldPositionState& out);
bool WriteConstrainedFieldPosition(UConstrainedFieldPosition* handle, const ConstrainedFieldPositionState& in);

}
