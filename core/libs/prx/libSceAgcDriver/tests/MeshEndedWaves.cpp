#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

constexpr std::array<std::uint32_t, 16> EndBeforeBarrier{
    0x7d8800ffu, 64u, 0xbf86000cu,
    0x34040082u, 0xd8340000u, 0x00000102u, 0xbf8cc07fu, 0xbf8a0000u, 0xd8d80004u, 0x03000002u, 0xbf8cc07fu,
    0xf8000141u, 0u, 0xf80008cfu, 0x03030303u,
    0xbf810000u,
};

constexpr std::array<std::uint32_t, 13> NoEarlyEnd{
    0x34040082u, 0xd8340000u, 0x00000102u, 0xbf8cc07fu, 0xbf8a0000u, 0xd8d80004u, 0x03000002u, 0xbf8cc07fu,
    0xf8000141u, 0u, 0xf80008cfu, 0x03030303u,
    0xbf810000u,
};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool keepsEndedWaves(std::span<const std::uint32_t> code, std::uint32_t waveSize, std::uint32_t threads) {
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
    request.layout.pushConstantSizeBytes = 128;
    request.graphics = GraphicsCompileContext{0u, {}, MeshConfiguration{4u, 1u, 3u, 3u, 1u, threads, 512u, 0u, 4u}, std::nullopt, {}};
    request.useCache = false;
    const auto result = Recompile(request);
    const auto& words = result.spirv.Words();
    const std::string_view text(reinterpret_cast<const char*>(words.data()), words.size() * sizeof(std::uint32_t));
    return text.find("ended_wave") != std::string_view::npos;
}

}

int main() {
    try {
        require(keepsEndedWaves(EndBeforeBarrier, 32u, 128u), "a wave32 mesh program in a group of four waves that ends some waves before an s_barrier did not keep the ended waves in the group barriers");
        require(keepsEndedWaves(EndBeforeBarrier, 64u, 128u), "a wave64 mesh program in a group of two waves that ends a wave before an s_barrier did not keep the ended waves in the group barriers");
        require(!keepsEndedWaves(EndBeforeBarrier, 32u, 32u), "a single-wave mesh group kept an ended wave, though no other wave waits at its barrier");
        require(!keepsEndedWaves(NoEarlyEnd, 32u, 128u), "a mesh program that ends no wave early kept ended waves");
        std::cout << "mesh ended wave tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
