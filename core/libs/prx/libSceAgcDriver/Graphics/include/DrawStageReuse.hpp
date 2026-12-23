#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWSTAGEREUSE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWSTAGEREUSE_HPP

#include <algorithm>
#include <cstdint>

namespace AgcDriver::Graphics {

enum class DrawAddressStages : std::uint8_t { Unknown, None, ReadOnly, Storing };

struct DrawStageReuse {
    bool neverReusable = false;
    DrawAddressStages addresses = DrawAddressStages::None;
};

template<class Stages, class Role, class Stores>
DrawStageReuse ClassifyDrawStages(const Stages& stages, bool spaceDisabled, bool loopGuard, Role bda, Role fault, Stores stores) {
    DrawStageReuse result;
    for (const auto& shader : stages) {
        if (shader.program == nullptr) continue;
        const auto& bindings = shader.program->bindings;
        if (!loopGuard) {
            if (std::none_of(bindings.begin(), bindings.end(), [bda](const auto& binding) { return binding.role == bda; })) continue;
            if (spaceDisabled) return {true, DrawAddressStages::Unknown};
            if (stores(*shader.program)) return {true, DrawAddressStages::Storing};
            result.addresses = DrawAddressStages::ReadOnly;
            continue;
        }
        bool sawBda = false;
        for (const auto& binding : bindings) {
            if (binding.role == fault) return {true, DrawAddressStages::Unknown};
            if (binding.role != bda || sawBda) continue;
            if (spaceDisabled) return {true, DrawAddressStages::Unknown};
            if (stores(*shader.program)) return {true, DrawAddressStages::Storing};
            sawBda = true;
            result.addresses = DrawAddressStages::ReadOnly;
        }
    }
    return result;
}

}

#endif
