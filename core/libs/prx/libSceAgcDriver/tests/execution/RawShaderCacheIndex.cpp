#include "prx/libSceAgcDriver/Execution/include/Driver/Shaders/ShaderRegistry.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr std::size_t CacheLimit = 4096;
constexpr std::uint32_t EndProgram = 0xbf810000u;
constexpr std::uint32_t Nop = 0xbf800000u;

struct alignas(256) RawProgram {
    std::array<std::uint32_t, 64> words{};
};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::uint64_t addressOf(const RawProgram& program) {
    return reinterpret_cast<std::uintptr_t>(program.words.data());
}

void writeProgram(RawProgram& program, std::uint32_t firstWord) {
    program.words.fill(EndProgram);
    program.words[0] = firstWord;
    program.words[1] = EndProgram;
}

}

int main() {
    try {
        using AgcDriver::DriverDetail::ReadRawShader;
        using AgcDriver::DriverDetail::ShaderSnapshot;

        constexpr std::size_t TotalPrograms = CacheLimit + 32;
        std::vector<RawProgram> programs(TotalPrograms);
        for (std::size_t i = 0; i < programs.size(); ++i) {
            writeProgram(programs[i], Nop | static_cast<std::uint32_t>(i & 0xffffu));
        }

        std::vector<std::shared_ptr<const ShaderSnapshot>> snapshots(CacheLimit);
        for (std::size_t i = 0; i < CacheLimit; ++i) {
            snapshots[i] = ReadRawShader(addressOf(programs[i]));
            check(snapshots[i] != nullptr && snapshots[i]->code.size() == 2, "initial raw shader decode failed");
        }

        for (std::size_t i = 0; i < CacheLimit; ++i) {
            check(ReadRawShader(addressOf(programs[i])) == snapshots[i], "cached raw shader lost identity within 4096-entry limit");
        }

        check(ReadRawShader(addressOf(programs[0])) == snapshots[0], "oldest entry lookup failed before promotion");
        const auto overflow0 = ReadRawShader(addressOf(programs[CacheLimit]));
        check(overflow0 != nullptr, "4097th entry failed to decode");
        check(ReadRawShader(addressOf(programs[0])) == snapshots[0], "promoted entry was evicted prematurely");
        const auto reloaded1 = ReadRawShader(addressOf(programs[1]));
        check(reloaded1 != snapshots[1] && reloaded1->code == snapshots[1]->code, "least-recently-used entry was not evicted at 4096 limit");
        check(ReadRawShader(addressOf(programs[1])) == reloaded1, "re-inserted evicted entry was not cached");
        check(ReadRawShader(addressOf(programs[0])) == snapshots[0], "promoted entry did not survive single eviction");

        const auto evicted2 = snapshots[2];
        const auto reloaded2 = ReadRawShader(addressOf(programs[2]));
        check(reloaded2 != evicted2, "second least-recently-used entry was not evicted after re-insertion");

        const auto staleRetained = evicted2;
        check(ReadRawShader(addressOf(programs[2]), staleRetained) == staleRetained, "valid stale retained snapshot should still match identical code");
        const auto promotedRetained = ReadRawShader(addressOf(programs[0]), snapshots[0]);
        check(promotedRetained == snapshots[0], "matching retained snapshot was not reused");

        writeProgram(programs[0], Nop | 0x7777u);
        const auto updated0 = ReadRawShader(addressOf(programs[0]));
        check(updated0 != snapshots[0] && updated0->code[0] == (Nop | 0x7777u), "in-place raw shader update reused stale snapshot");
        check(ReadRawShader(addressOf(programs[0])) == updated0, "updated raw shader was not cached");
        check(ReadRawShader(addressOf(programs[0]), snapshots[0]) == updated0, "stale retained snapshot bypassed updated code");

        std::vector<std::shared_ptr<const ShaderSnapshot>> extra(31);
        for (std::size_t i = 1; i < 32; ++i) {
            extra[i - 1] = ReadRawShader(addressOf(programs[CacheLimit + i]));
            check(extra[i - 1] != nullptr, "extra overflow program failed to decode");
        }
        for (std::size_t i = 1; i < 32; ++i) {
            check(ReadRawShader(addressOf(programs[CacheLimit + i])) == extra[i - 1], "newly inserted overflow entry was not retained");
        }

        std::array<std::thread, 4> threads;
        std::array<std::exception_ptr, 4> errors{};
        for (std::size_t t = 0; t < threads.size(); ++t) {
            threads[t] = std::thread([&, t] {
                try {
                    for (std::size_t round = 0; round < 256; ++round) {
                        const std::size_t index = (t * 97 + round * 17) % programs.size();
                        const auto snapshot = ReadRawShader(addressOf(programs[index]));
                        check(snapshot != nullptr && snapshot->codeAddress == addressOf(programs[index]), "concurrent lookup returned mismatched address");
                    }
                } catch (...) {
                    errors[t] = std::current_exception();
                }
            });
        }
        for (auto& thread : threads) thread.join();
        for (const auto& error : errors) {
            if (error != nullptr) std::rethrow_exception(error);
        }

        std::cout << "Raw shader cache address index checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
