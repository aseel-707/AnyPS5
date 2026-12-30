#include "prx/libSceAgcDriver/Graphics/include/ResidentRuns.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using AgcDriver::Graphics::ResidentThroughout;

constexpr std::uint64_t Page = 4096;
constexpr std::uint64_t Block = 65536;
constexpr std::uint64_t Base = 0x400000000;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Map {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> runs;
    std::size_t lookups = 0;

    bool Holds(std::uint64_t address, std::size_t bytes, bool wholeRuns) {
        lookups = 0;
        return ResidentThroughout(address, bytes, wholeRuns, [&](std::uintptr_t at, std::uintptr_t& begin, std::uintptr_t& end) {
            ++lookups;
            const auto run = std::find_if(runs.begin(), runs.end(), [&](const auto& entry) { return entry.first <= at && at < entry.second; });
            if (run == runs.end()) return false;
            begin = static_cast<std::uintptr_t>(run->first);
            end = static_cast<std::uintptr_t>(run->second);
            return true;
        });
    }

    bool EveryBlockInOneRun(std::uint64_t address, std::size_t bytes) const {
        const auto end = address + bytes;
        for (auto at = address; at < end; at = (at / Block + 1) * Block) {
            const auto stop = std::min(end, (at / Block + 1) * Block);
            if (std::none_of(runs.begin(), runs.end(), [&](const auto& run) { return run.first <= at && run.second >= stop; })) return false;
        }
        return true;
    }

    std::size_t RunsTouching(std::uint64_t address, std::size_t bytes) const {
        return static_cast<std::size_t>(std::count_if(runs.begin(), runs.end(), [&](const auto& run) { return run.first < address + bytes && address < run.second; }));
    }
};

void Expect(Map& map, std::uint64_t address, std::size_t bytes, bool held, const std::string& what) {
    Require(map.EveryBlockInOneRun(address, bytes) == held, what + ": the test's own expectation is wrong");
    Require(map.Holds(address, bytes, false) == held, what + ": the walk by block is wrong");
    Require(map.Holds(address, bytes, true) == held, what + ": the walk by run is wrong");
}

void CheckLookups() {
    Map one{{{Base, Base + 512 * Block}}};
    Require(one.Holds(Base, 512 * Block, false) && one.lookups == 512, "the walk by block must ask for every block");
    Require(one.Holds(Base, 512 * Block, true) && one.lookups == 1, "a range inside one run must take one lookup");
    Require(one.Holds(Base + 5, 512 * Block - 9, true) && one.lookups == 1, "an unaligned range inside one run must take one lookup");
    Map split;
    for (std::uint64_t run = 0; run < 4; ++run) split.runs.emplace_back(Base + run * 32 * Block, Base + (run + 1) * 32 * Block);
    Require(split.Holds(Base, 128 * Block, false) && split.lookups == 128, "the walk by block must ask for every block of every run");
    Require(split.Holds(Base, 128 * Block, true) && split.lookups == 4, "a range over four runs must take four lookups");
}

void CheckEdges() {
    Map map{{{Base, Base + 4 * Block}, {Base + 4 * Block, Base + 6 * Block + Page}, {Base + 6 * Block + Page, Base + 8 * Block}, {Base + 9 * Block, Base + 10 * Block}}};
    Expect(map, Base, 0, true, "an empty range");
    Expect(map, Base + 9 * Block + 1, 1, true, "one byte");
    Expect(map, Base, 6 * Block, true, "two neighbouring runs");
    Expect(map, Base + 2 * Block + 7, 4 * Block + Page - 7, true, "a range ending with a run inside a block");
    Expect(map, Base + 2 * Block, 4 * Block + Page + 1, false, "a block shared by two runs");
    Expect(map, Base + 6 * Block + Page, Block, true, "a range starting with a run inside a block");
    Expect(map, Base + 7 * Block, 2 * Block, false, "a range ending in a hole");
    Expect(map, Base + 8 * Block, 2 * Block, false, "a range starting in a hole");
    Expect(map, Base - 1, 2, false, "a range starting before the first run");
    Expect(map, Base + 9 * Block, Block + 1, false, "a range one byte longer than its run");
}

void CheckRandomMaps() {
    std::mt19937_64 random(20261230);
    const auto below = [&](std::uint64_t limit) { return random() % limit; };
    std::size_t held = 0;
    for (std::size_t round = 0; round < 20000; ++round) {
        Map map;
        const bool aligned = below(2) == 0;
        const auto unit = aligned ? Block : Page;
        auto cursor = Base + below(3) * unit;
        for (std::uint64_t run = 0, runs = 1 + below(8); run < runs; ++run) {
            if (below(5) == 0) cursor += (1 + below(4)) * unit;
            const auto length = (1 + below(aligned ? 6 : 96)) * unit;
            map.runs.emplace_back(cursor, cursor + length);
            cursor += length;
        }
        for (std::size_t range = 0; range < 8; ++range) {
            const auto address = Base + below(cursor - Base + Block);
            const auto bytes = static_cast<std::size_t>(below(3) == 0 ? below(12 * Block) : below(12) * Block);
            const auto expected = map.EveryBlockInOneRun(address, bytes);
            const auto byBlock = map.Holds(address, bytes, false);
            const auto blockLookups = map.lookups;
            const auto byRun = map.Holds(address, bytes, true);
            Require(byBlock == expected && byRun == expected, "the walks disagree in round " + std::to_string(round));
            Require(map.lookups <= blockLookups && map.lookups <= map.RunsTouching(address, bytes) + 1, "the walk by run asked too often in round " + std::to_string(round));
            held += expected && bytes > 2 * Block ? 1 : 0;
        }
    }
    Require(held > 1000, "the random maps hold too few ranges to test the walk");
}

}

int main() {
    try {
        CheckLookups();
        CheckEdges();
        CheckRandomMaps();
    } catch (const std::exception& error) {
        std::cerr << "resident runs: " << error.what() << '\n';
        return 1;
    }
    std::cout << "resident runs tests passed\n";
    return 0;
}
