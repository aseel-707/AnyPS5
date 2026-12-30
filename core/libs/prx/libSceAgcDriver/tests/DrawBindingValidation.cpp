#include "prx/libSceAgcDriver/Graphics/include/DrawBindingSet.hpp"
#include "AllocationFailure.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::DrawBindingSet;
using AgcDriver::Tests::SetAllocationFailureCountdown;
constexpr std::uint32_t InlineEnd = ShaderRecompiler::RuntimeAbi::ImageStorageTableBinding;

bool NoHeapForOrdinaryBindings(bool indexed) {
    SetAllocationFailureCountdown(0);
    bool passed = true;
    try {
        DrawBindingSet seen(InlineEnd, indexed);
        for (std::uint32_t i = 0; i < InlineEnd; ++i) passed &= seen.Insert(i);
        for (std::uint32_t i = 0; i < InlineEnd; ++i) passed &= !seen.Insert(i);
    } catch (const std::bad_alloc&) {
        passed = false;
    }
    SetAllocationFailureCountdown(-1);
    return passed;
}

bool SameDecisions(std::span<const std::uint32_t> values) {
    DrawBindingSet baseline(values.size(), false);
    DrawBindingSet indexed(values.size(), true);
    for (auto id : values) {
        if (baseline.Insert(id) != indexed.Insert(id)) return false;
    }
    return true;
}

int Test() {
    if (DrawBindingSet::Requested(nullptr) || DrawBindingSet::Requested("") || DrawBindingSet::Requested("0") ||
        DrawBindingSet::Requested("10") || !DrawBindingSet::Requested("1")) return 5;
    const std::array boundaries{0u, 63u, 64u, 127u, 128u, 192u, InlineEnd - 1u, InlineEnd,
        InlineEnd + 1u, std::numeric_limits<std::uint32_t>::max(), InlineEnd, 63u, 64u, 0u,
        std::numeric_limits<std::uint32_t>::max(), InlineEnd - 1u, 192u, 127u};
    if (!SameDecisions({}) || !SameDecisions(boundaries)) return 1;
    std::array<std::uint32_t, 513> values;
    std::uint32_t state = 2463534242u;
    for (auto& id : values) {
        state ^= state << 13u;
        state ^= state >> 17u;
        state ^= state << 5u;
        id = state % 7u == 0u ? state : state % (InlineEnd * 2u);
    }
    if (!SameDecisions(values)) return 2;
    if (NoHeapForOrdinaryBindings(false)) {
        std::fprintf(stderr, "negative control: baseline did not allocate\n");
        return 3;
    }
    if (!NoHeapForOrdinaryBindings(true)) {
        std::fprintf(stderr, "indexed validator did not handle all ordinary bindings without allocation\n");
        return 4;
    }
    std::puts("binding decisions match; optional ordinary-binding validation does not allocate");
    return 0;
}

struct Timing {
    double ns;
    std::uint64_t accepted;
};

Timing Measure(const std::vector<std::uint32_t>& ids, bool indexed, std::size_t rounds) {
    std::uint64_t accepted = 0;
    auto start = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < rounds; ++i) {
        DrawBindingSet seen(ids.size(), indexed);
        for (auto id : ids) accepted += seen.Insert(id);
    }
    auto end = std::chrono::steady_clock::now();
    return {std::chrono::duration<double, std::nano>(end - start).count() / static_cast<double>(rounds), accepted};
}

int Benchmark() {
    for (std::uint32_t count : {2u, 8u, 32u, 64u, 128u}) {
        const auto rounds = 400000u / count;
        std::vector<std::uint32_t> ids;
        for (std::uint32_t i = 0; i < count; ++i) ids.push_back((i * 37u) % InlineEnd);
        std::array<double, 9> linear{}, indexed{};
        for (std::size_t sample = 0; sample < linear.size(); ++sample) {
            for (unsigned step = 0; step < 2u; ++step) {
                const bool fast = (sample + step) % 2u != 0u;
                const auto timing = Measure(ids, fast, rounds);
                if (timing.accepted != static_cast<std::uint64_t>(count) * rounds) return 1;
                (fast ? indexed : linear)[sample] = timing.ns;
            }
        }
        std::sort(linear.begin(), linear.end());
        std::sort(indexed.begin(), indexed.end());
        std::printf("%u distinct bindings: linear %.2f ns/build; indexed %.2f ns/build\n",
                    count, linear[linear.size() / 2u], indexed[indexed.size() / 2u]);
    }
    return 0;
}

}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--bench") return Benchmark();
    if (argc != 1) return 1;
    return Test();
}
