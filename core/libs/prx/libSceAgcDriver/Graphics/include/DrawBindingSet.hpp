#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWBINDINGSET_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_DRAWBINDINGSET_HPP

#include "RuntimeAbi.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace AgcDriver::Graphics {

class DrawBindingSet {
public:
    static bool Requested(const char* value) {
        return value != nullptr && std::string_view(value) == "1";
    }

    DrawBindingSet(std::size_t expected, bool indexed) : indexed(indexed) {
        if (indexed) words.fill(0);
        else linear.reserve(expected);
    }

    bool Insert(std::uint32_t binding) {
        if (indexed && binding < InlineEnd) {
            auto& word = words[binding / 64u];
            const auto bit = std::uint64_t{1} << (binding % 64u);
            if ((word & bit) != 0u) return false;
            word |= bit;
            return true;
        }
        if (std::find(linear.begin(), linear.end(), binding) != linear.end()) return false;
        linear.push_back(binding);
        return true;
    }

private:
    static constexpr auto InlineEnd = ShaderRecompiler::RuntimeAbi::ImageStorageTableBinding;
    bool indexed;
    std::array<std::uint64_t, (InlineEnd + 63u) / 64u> words;
    std::vector<std::uint32_t> linear;
};

}

#endif
