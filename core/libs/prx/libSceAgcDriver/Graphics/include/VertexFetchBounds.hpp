#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_VERTEXFETCHBOUNDS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_VERTEXFETCHBOUNDS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace AgcDriver::Graphics {

inline constexpr std::size_t VertexFetchValidBytes(std::uint32_t select, std::uint32_t records, std::uint32_t stride, std::size_t bytes, std::size_t elementBytes, bool modeOneBounds) {
    if (stride == 0 || (select == 1u && (!modeOneBounds || (records != 0 && elementBytes > stride)))) return bytes;
    return static_cast<std::size_t>(std::min(static_cast<std::uint64_t>(records) * stride, static_cast<std::uint64_t>(bytes)));
}

}

#endif
