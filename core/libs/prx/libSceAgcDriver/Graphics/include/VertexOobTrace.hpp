#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_VERTEXOOBTRACE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_VERTEXOOBTRACE_HPP

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>

namespace AgcDriver::Graphics {

class VertexOobTrace {
public:
    static bool Enabled() {
        static const bool enabled = [] {
            const auto* value = std::getenv("APS5_TRACE_VERTEX_OOB");
            return value != nullptr && std::strcmp(value, "1") == 0;
        }();
        return enabled;
    }

    template<typename TPipeline, typename TAttributes, typename TEmit>
    static void Draw(const std::shared_ptr<TPipeline>& pipeline, bool resolved, std::uint32_t vertexMax, std::uint32_t firstInstance, std::uint32_t instances, TAttributes&& attributes, TEmit&& emit) {
        if (!Enabled()) return;
        auto& trace = state();
        const auto draw = trace.nextDraw.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!resolved || instances == 0) return;
        for (const auto& attribute : attributes()) {
            const auto& words = attribute.resource.fields;
            const auto stride = (words[1] >> 16u) & 0x3fffu;
            if (((words[3] >> 28u) & 3u) != 1u || stride == 0 || attribute.fetchIndex > 1u) continue;
            const auto maxIndex = attribute.fetchIndex == 0u ? std::uint64_t(vertexMax) : std::uint64_t(firstInstance) + instances - 1u;
            if (maxIndex < words[2]) continue;
            try {
                std::lock_guard lock(trace.mutex);
                auto [entry, inserted] = trace.pipelines.try_emplace(pipeline);
                if (inserted) {
                    entry->second.number = ++trace.nextPipeline;
                    if (trace.nextPipeline % 128u == 0u) std::erase_if(trace.pipelines, [](const auto& value) { return value.first.expired(); });
                }
                if (!entry->second.descriptors.insert(words).second) continue;
                char line[224];
                std::snprintf(line, sizeof(line), "[vertex-oob] draw=%llu pipeline=%llu location=%u rate=%s stride=%u records=%u max_index=%llu format=%u\n",
                    static_cast<unsigned long long>(draw), static_cast<unsigned long long>(entry->second.number), attribute.location, attribute.fetchIndex == 0u ? "vertex" : "instance",
                    stride, words[2], static_cast<unsigned long long>(maxIndex), (words[3] >> 12u) & 0x7fu);
                emit(line);
            } catch (const std::bad_alloc&) {
                return;
            }
        }
    }

private:
    struct PipelineEntry {
        std::uint64_t number = 0;
        std::set<std::array<std::uint32_t, 4>> descriptors;
    };

    static VertexOobTrace& state() {
        static VertexOobTrace trace;
        return trace;
    }

    std::atomic<std::uint64_t> nextDraw{0};
    std::mutex mutex;
    std::map<std::weak_ptr<const void>, PipelineEntry, std::owner_less<>> pipelines;
    std::uint64_t nextPipeline = 0;
};

}

#endif
