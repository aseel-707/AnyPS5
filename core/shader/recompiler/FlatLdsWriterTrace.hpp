#pragma once

#include "SpirvBackend/SpirvEmitter.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string_view>
#include <utility>

namespace ShaderRecompiler {

class FlatLdsWriterTrace {
public:
    static constexpr std::size_t Capacity = 128;

    static bool Enabled(const char* value) {
        return value != nullptr && std::string_view(value) == "1";
    }

    template<class TSink>
    void Report(std::uint64_t hash, std::size_t words, FlatLdsWrite route, TSink&& sink) {
        if (route == FlatLdsWrite::None) return;
        std::lock_guard lock(mutex);
        if (truncated) return;
        const std::pair key{hash, words};
        const auto end = programs.begin() + count;
        if (std::find(programs.begin(), end, key) != end) return;
        char line[192];
        if (count == programs.size()) {
            truncated = true;
            std::snprintf(line, sizeof(line), "[flat-lds-writer] limit=%zu additional programs omitted\n", Capacity);
            sink(line);
            return;
        }
        programs[count++] = key;
        std::snprintf(line, sizeof(line), "[flat-lds-writer] code=%016llx words=%zu guest_wave=64 host_subgroup=32 direct_ds_writes=0 aperture=%s\n",
            static_cast<unsigned long long>(hash), words, route == FlatLdsWrite::Shared ? "constant-shared" : "runtime-dependent");
        sink(line);
    }

private:
    std::mutex mutex;
    std::array<std::pair<std::uint64_t, std::size_t>, Capacity> programs{};
    std::size_t count = 0;
    bool truncated = false;
};

}
