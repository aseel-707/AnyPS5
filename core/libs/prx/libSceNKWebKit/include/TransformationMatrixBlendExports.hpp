#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/src/WebCoreTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace WebCore {

struct OptionalTransformationMatrix {
    TransformationMatrix m_value;
    bool m_engaged;
    std::array<std::uint8_t, 15> m_padding;
};

struct LegacyOptionalTransformationMatrix {
    bool m_engaged;
    std::array<std::uint8_t, 15> m_padding;
    TransformationMatrix m_value;
};

static_assert(sizeof(LegacyOptionalTransformationMatrix) == 144);
static_assert(offsetof(LegacyOptionalTransformationMatrix, m_value) == 16);
static_assert(sizeof(OptionalTransformationMatrix) == 144);
static_assert(offsetof(OptionalTransformationMatrix, m_engaged) == 128);

}

extern "C" {

void* APS5_VABI _ZNK7WebCore20TransformationMatrix7inverseEv(void* result, const WebCore::TransformationMatrix* self);

}
