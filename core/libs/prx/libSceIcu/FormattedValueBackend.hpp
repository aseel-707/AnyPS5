#pragma once
#include "prx/libSceIcu/ConstrainedFieldPositionInternal.hpp"
#include <cstdint>

namespace Icu::FormattedValueBackend {

const char16_t* GetString(const void* formattedValue, std::int32_t* length, std::int32_t* status);
bool NextPosition(const void* formattedValue, ConstrainedFieldPositionState& state, std::int32_t* status);

}
