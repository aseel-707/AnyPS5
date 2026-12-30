#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

constexpr std::array<std::uint32_t, 12> NeighbourLdsExchange{
    0x34040082u, 0xd8340000u, 0x00000102u, 0xbf8cc07fu, 0xd8d80004u, 0x03000002u, 0xbf8cc07fu,
    0xf8000141u, 0u, 0xf80008cfu, 0x03030303u, 0xbf810000u,
};

constexpr std::array<std::uint32_t, 5> PositionOnly{0xf8000141u, 0u, 0xf80008cfu, 0u, 0xbf810000u};

struct Barriers {
    std::uint32_t subgroupControl = 0;
    std::uint32_t subgroupMemory = 0;
    std::uint32_t workgroupControl = 0;
};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

Barriers count(std::span<const std::uint32_t> code, std::uint32_t waveSize, std::uint32_t threads, bool waveLdsMemoryBarriers) {
    using namespace ShaderRecompiler;
    static constexpr std::array<std::uint32_t, 3> capabilities{spv::CapabilityMeshShadingEXT, spv::CapabilityGroupNonUniform, spv::CapabilityInt64};
    static constexpr std::array<std::string_view, 1> extensions{"SPV_EXT_mesh_shader"};
    static constexpr std::array<std::uint32_t, 8> hiddenUserWords{};
    RecompileRequest request{};
    request.shader = {ShaderStage::Mesh, 0x10000u, code, 0, {}};
    request.context.waveSize = waveSize;
    request.context.vertex = ShaderVertexStageInfo{};
    request.context.userData = hiddenUserWords;
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024u;
    request.target.maxWorkgroupSharedMemoryBytes = 32768u;
    request.target.mesh = MeshTargetLimits{{128u, 1u, 1u}, 128u, 32768u, 256u, 256u, 128u, 32768u, 1u, 1u};
    request.target.waveLdsMemoryBarriers = waveLdsMemoryBarriers;
    request.layout.pushConstantSizeBytes = 128;
    request.graphics = GraphicsCompileContext{0u, {}, MeshConfiguration{4u, 1u, 3u, 3u, 1u, threads, 512u, 0u, 4u}, std::nullopt, {}};
    request.useCache = false;
    const auto result = Recompile(request);
    const auto& words = result.spirv.Words();
    std::unordered_map<std::uint32_t, std::uint32_t> constants;
    for (std::size_t at = 5; at < words.size() && (words[at] >> 16u) != 0; at += words[at] >> 16u) {
        if (static_cast<spv::Op>(words[at] & 0xffffu) == spv::OpConstant && (words[at] >> 16u) == 4u) constants[words[at + 2]] = words[at + 3];
    }
    Barriers barriers;
    for (std::size_t at = 5; at < words.size() && (words[at] >> 16u) != 0; at += words[at] >> 16u) {
        const auto op = static_cast<spv::Op>(words[at] & 0xffffu);
        if (op != spv::OpControlBarrier && op != spv::OpMemoryBarrier) continue;
        const auto scope = constants.find(words[at + 1]);
        require(scope != constants.end(), "a barrier scope is not a 32-bit constant");
        if (op == spv::OpControlBarrier && scope->second == spv::ScopeSubgroup) ++barriers.subgroupControl;
        if (op == spv::OpMemoryBarrier && scope->second == spv::ScopeSubgroup) ++barriers.subgroupMemory;
        if (op == spv::OpControlBarrier && scope->second == spv::ScopeWorkgroup) ++barriers.workgroupControl;
    }
    return barriers;
}

void verifyMultiWave() {
    const auto control = count(NeighbourLdsExchange, 32u, 128u, false);
    require(control.subgroupControl != 0 && control.subgroupMemory == 0, "a wave32 mesh program in a group of four waves did not order a lane's LDS read after another lane's write with subgroup-scope OpControlBarrier");
    const auto memory = count(NeighbourLdsExchange, 32u, 128u, true);
    require(memory.subgroupControl == 0 && memory.subgroupMemory != 0, "with wave LDS memory barriers, a wave32 mesh program in a group of four waves did not order its LDS accesses with subgroup-scope OpMemoryBarrier");
    const auto paired = count(NeighbourLdsExchange, 64u, 128u, false);
    require(paired.subgroupControl != 0, "a wave64 mesh program held two lanes per invocation did not order its LDS accesses with subgroup-scope OpControlBarrier");
}

void verifySingleWave() {
    const auto plain = count(PositionOnly, 32u, 32u, false);
    const auto exchange = count(NeighbourLdsExchange, 32u, 32u, true);
    require(exchange.subgroupControl == 0 && exchange.subgroupMemory == 0, "a single-wave mesh group used subgroup-scope LDS barriers");
    require(exchange.workgroupControl > plain.workgroupControl, "a single-wave mesh group did not order a lane's LDS read after another lane's write with a workgroup-scope OpControlBarrier");
}

void verifyNoLdsKeepsBarriers() {
    const auto plain = count(PositionOnly, 32u, 128u, false);
    require(plain.subgroupControl == 0 && plain.subgroupMemory == 0, "a mesh program without LDS accesses gained wave LDS barriers");
}

}

int main() {
    try {
        verifyMultiWave();
        verifySingleWave();
        verifyNoLdsKeepsBarriers();
        std::cout << "mesh wave LDS barrier tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
