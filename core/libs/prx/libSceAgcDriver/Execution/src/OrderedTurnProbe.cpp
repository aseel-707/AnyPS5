#include "prx/libSceAgcDriver/Execution/include/OrderedTurnProbe.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "Recompiler.hpp"

#include <array>
#include <optional>
#include <span>
#include <vector>

namespace AgcDriver {
namespace {

constexpr std::uint32_t Groups = 256;
constexpr std::uint32_t Repeats = 4;
constexpr std::uint32_t CounterBase = 0xfffc;
constexpr std::uint32_t CounterOffset = 0xfc;
static_assert(CounterBase + CounterOffset >= Pm4::GdsBytes);

alignas(256) constexpr std::array<std::uint32_t, 15> LateFirstGroupCode{
    0xbe880304u, 0x8707bf04u, 0x808707c0u, 0x8f078907u,
    0x93080708u, 0x80080708u, 0x80878107u, 0xbf078007u, 0xbf85fffbu,
    0x7e020208u, 0xbefc03ffu, CounterBase << 16u,
    0xd8fe0300u | CounterOffset, 0x05000001u,
    0xbf810000u,
};

struct Variant {
    std::uint32_t waveSize;
    std::uint32_t waves;
};

constexpr std::array<Variant, 4> Variants{{{32, 1}, {32, 2}, {64, 1}, {64, 2}}};

}

std::uint32_t DispatchOrderedTurnProbe(VulkanDevice& device, std::uint32_t turnReads) {
    const std::span<const std::uint32_t> code(LateFirstGroupCode);
    const auto address = reinterpret_cast<std::uintptr_t>(code.data());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{address, std::as_bytes(code)}}};
    const std::vector<std::uint32_t> userData(4, 0u);
    std::uint32_t dispatches = 0;
    for (const auto& variant : Variants) {
        const ShaderRecompiler::ShaderComputeStageInfo compute{{variant.waveSize * variant.waves, 1, 1}, 0, {true, false, false}, false, 1};
        ShaderRecompiler::RecompileRequest request{
            {ShaderRecompiler::ShaderStage::Compute, address, code, 0, {}},
            {variant.waveSize, 0, userData, compute, std::nullopt, std::nullopt, memory},
            device.ComputeTarget(variant.waveSize),
            {0, 0, 0, 128}
        };
        request.useCache = false;
        request.gcnGuestShaders = false;
        request.target.orderedTurnReads = turnReads;
        const auto result = ShaderRecompiler::Recompile(request);
        if (result.orderedTurnWaves == 0u) continue;
        for (std::uint32_t repeat = 0; repeat < Repeats; ++repeat) {
            device.Dispatch(result, Groups, 1, 1, {}, address);
            ++dispatches;
        }
        device.WaitIdle();
    }
    return dispatches;
}

}
