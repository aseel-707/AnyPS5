#include "prx/libSceAgcDriver/Graphics/include/VertexFetchBounds.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace {

using AgcDriver::Graphics::VertexFetchValidBytes;

bool CheckRecords(std::uint32_t select, std::uint32_t records, bool enabled, std::size_t expectedRecords) {
    constexpr std::uint32_t stride = 24;
    constexpr std::size_t components = 4;
    constexpr std::size_t wordsPerRecord = stride / sizeof(std::uint32_t);
    constexpr std::size_t indices = 6;
    constexpr auto bytes = (indices - 1) * stride + components * sizeof(std::uint32_t);
    std::array<std::uint32_t, wordsPerRecord * indices> guest{}, bound{};
    for (std::size_t i = 0; i < guest.size(); ++i) guest[i] = static_cast<std::uint32_t>(i + 1u);
    const auto valid = VertexFetchValidBytes(select, records, stride, bytes, components * sizeof(std::uint32_t), enabled);
    if (valid > bytes || valid % sizeof(std::uint32_t) != 0) return false;
    std::copy_n(guest.begin(), valid / sizeof(std::uint32_t), bound.begin());
    for (std::size_t index = 0; index < indices; ++index) {
        for (std::size_t component = 0; component < components; ++component) {
            const auto word = wordsPerRecord * index + component;
            const auto expected = index < expectedRecords ? guest[word] : 0u;
            if (bound[word] != expected) {
                std::fprintf(stderr, "select %u records %u enabled %d index %zu component %zu: got %u, expected %u\n", select, records, enabled, index, component, bound[word], expected);
                return false;
            }
        }
    }
    return true;
}

}

int main() {
    if (!CheckRecords(1, 3, true, 3) || !CheckRecords(1, 6, true, 6) || !CheckRecords(1, 0, true, 0)) return 1;
    if (!CheckRecords(1, 3, false, 6) || !CheckRecords(1, 0, false, 6)) return 2;
    if (!CheckRecords(0, 3, false, 3) || !CheckRecords(0, 3, true, 3)) return 3;
    if (VertexFetchValidBytes(1, 3, 0, 4, 4, true) != 4) return 4;
    if (VertexFetchValidBytes(1, 3, 8, 32, 16, true) != 32) return 5;
    for (const auto select : {2u, 3u}) {
        if (VertexFetchValidBytes(select, 3, 24, 136, 16, true) != VertexFetchValidBytes(select, 3, 24, 136, 16, false)) return 6;
    }
    if (VertexFetchValidBytes(1, 1u << 28u, 16, 32, 16, true) != 32) return 7;
    std::puts("mode 1 fixed vertex fetch bounds passed");
    return 0;
}
