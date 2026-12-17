#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRAWPERFORMANCEMODE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRAWPERFORMANCEMODE_HPP

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <string_view>

namespace AgcDriver {

struct DrawPerformanceMode {
    bool pipeline;
    std::size_t depth;
    bool dispatch;
    bool usesDefaultDepth;

    static DrawPerformanceMode Read() {
        const auto* value = std::getenv("ANYPS5_PERFORMANCE_MODE");
        const std::string_view mode = value ? value : "";
        const bool performance = mode == "performance";
        const bool pipeline = performance || mode == "balanced" || std::getenv("APS5_DRAW_PIPELINE") != nullptr;
        const auto* dispatch = std::getenv("APS5_PIPELINE_DISPATCH");
        std::size_t depth = performance ? 32 : 128;
        const auto* text = std::getenv("APS5_PIPELINED_DRAWS");
        if (text != nullptr) {
            const auto count = std::strtoull(text, nullptr, 10);
            depth = count == 1 ? 8 : static_cast<std::size_t>(std::min<unsigned long long>(count, 256));
        }
        return {pipeline, depth, dispatch ? dispatch[0] != '\0' && dispatch[0] != '0' : performance, text == nullptr && !performance && mode != "balanced" && mode != "quality"};
    }

    static const DrawPerformanceMode& Configured() {
        static const auto mode = Read();
        return mode;
    }
};

}

#endif
