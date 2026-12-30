#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RESIDENTRUNS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_RESIDENTRUNS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace AgcDriver::Graphics {

inline constexpr std::uint64_t ResidentBlockBytes = 65536;

template <typename TLookup>
bool ResidentThroughout(std::uint64_t address, std::size_t bytes, bool wholeRuns, TLookup&& lookup) {
    const auto end = address + bytes;
    for (auto at = address; at < end;) {
        const auto blockEnd = (at / ResidentBlockBytes + 1) * ResidentBlockBytes;
        std::uintptr_t runBegin = 0;
        std::uintptr_t runEnd = 0;
        if (!lookup(static_cast<std::uintptr_t>(at), runBegin, runEnd) || runBegin > at || runEnd < std::min(end, blockEnd)) return false;
        if (wholeRuns && runEnd >= end) return true;
        at = wholeRuns ? runEnd / ResidentBlockBytes * ResidentBlockBytes : blockEnd;
    }
    return true;
}

}

#endif
