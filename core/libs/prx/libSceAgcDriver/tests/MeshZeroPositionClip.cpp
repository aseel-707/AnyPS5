#include "Recompiler.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

// exp prim, then exp pos0 done, s_endpgm: a mesh program that exports one primitive and a position.
constexpr std::array<std::uint32_t, 5> PositionOnly{0xf8000141u, 0u, 0xf80008cfu, 0u, 0xbf810000u};

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Options {
    bool flag = true;
    bool clipCapability = true;
    std::uint32_t outputBytes = 32768u;
};

struct Found {
    bool clipCapability = false;
    bool clipBuiltIn = false;
    std::uint32_t clipLength = 0;
};

Found compile(const Options& options) {
    using namespace ShaderRecompiler;
    static constexpr std::array<std::uint32_t, 4> withClip{spv::CapabilityMeshShadingEXT, spv::CapabilityGroupNonUniform, spv::CapabilityInt64, spv::CapabilityClipDistance};
    static constexpr std::array<std::uint32_t, 3> withoutClip{spv::CapabilityMeshShadingEXT, spv::CapabilityGroupNonUniform, spv::CapabilityInt64};
    static constexpr std::array<std::string_view, 1> extensions{"SPV_EXT_mesh_shader"};
    static constexpr std::array<std::uint32_t, 8> hiddenUserWords{};
    RecompileRequest request{};
    request.shader = {ShaderStage::Mesh, 0x10000u, PositionOnly, 0, {}};
    request.context.waveSize = 32u;
    request.context.vertex = ShaderVertexStageInfo{};
    request.context.userData = hiddenUserWords;
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    if (options.clipCapability) request.target.supportedCapabilities = withClip;
    else request.target.supportedCapabilities = withoutClip;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024u;
    request.target.maxWorkgroupSharedMemoryBytes = 32768u;
    request.target.mesh = MeshTargetLimits{{128u, 1u, 1u}, 128u, 32768u, 256u, 256u, 128u, options.outputBytes, 1u, 1u};
    request.target.meshZeroPositionClip = options.flag;
    request.layout.pushConstantSizeBytes = 128;
    request.graphics = GraphicsCompileContext{0u, {}, MeshConfiguration{4u, 1u, 3u, 3u, 1u, 32u, 512u, 0u, 4u}, std::nullopt, {}};
    request.useCache = false;
    const auto result = Recompile(request);
    const auto& words = result.spirv.Words();
    Found found;
    std::vector<std::uint32_t> clipVariables;
    for (std::size_t at = 5; at < words.size() && (words[at] >> 16u) != 0; at += words[at] >> 16u) {
        const auto op = static_cast<spv::Op>(words[at] & 0xffffu);
        if (op == spv::OpCapability && words[at + 1] == spv::CapabilityClipDistance) found.clipCapability = true;
        if (op == spv::OpDecorate && words[at + 2] == spv::DecorationBuiltIn && words[at + 3] == spv::BuiltInClipDistance) {
            found.clipBuiltIn = true;
            clipVariables.push_back(words[at + 1]);
        }
    }
    // The clip distance array of a mesh program is float[N][maxVertices]: read N from the inner array type.
    std::vector<std::array<std::uint32_t, 3>> arrays;
    std::vector<std::array<std::uint32_t, 2>> constants;
    std::vector<std::array<std::uint32_t, 3>> pointers;
    std::vector<std::array<std::uint32_t, 2>> variables;
    for (std::size_t at = 5; at < words.size() && (words[at] >> 16u) != 0; at += words[at] >> 16u) {
        const auto op = static_cast<spv::Op>(words[at] & 0xffffu);
        if (op == spv::OpTypeArray) arrays.push_back({words[at + 1], words[at + 2], words[at + 3]});
        if (op == spv::OpConstant && (words[at] >> 16u) == 4u) constants.push_back({words[at + 2], words[at + 3]});
        if (op == spv::OpTypePointer) pointers.push_back({words[at + 1], words[at + 2], words[at + 3]});
        if (op == spv::OpVariable) variables.push_back({words[at + 1], words[at + 2]});
    }
    const auto constantValue = [&](std::uint32_t id) {
        for (const auto& constant : constants) if (constant[0] == id) return constant[1];
        throw std::runtime_error("array length is not a constant");
    };
    for (const auto variable : clipVariables) {
        for (const auto& [type, id] : variables) {
            if (id != variable) continue;
            for (const auto& pointer : pointers) {
                if (pointer[0] != type) continue;
                for (const auto& outer : arrays) {
                    if (outer[0] != pointer[2]) continue;
                    for (const auto& inner : arrays) {
                        if (inner[0] == outer[1]) found.clipLength = constantValue(inner[2]);
                    }
                }
            }
        }
    }
    return found;
}

}

int main() {
    try {
        const auto on = compile({});
        require(on.clipCapability && on.clipBuiltIn, "a mesh program that exports a position did not write a clip distance for all-zero positions");
        require(on.clipLength == 1u, "the all-zero position clip distance array of a mesh program has " + std::to_string(on.clipLength) + " elements instead of 1");
        const auto off = compile({.flag = false});
        require(!off.clipCapability && !off.clipBuiltIn, "a mesh program wrote a clip distance with meshZeroPositionClip off");
        const auto unclipped = compile({.clipCapability = false});
        require(!unclipped.clipBuiltIn, "a mesh program wrote a clip distance on a device without shaderClipDistance");
        const auto full = compile({.outputBytes = 16u * 3u * 2u});
        require(!full.clipBuiltIn, "a mesh program wrote a clip distance that does not fit the device's mesh output memory");
        std::cout << "mesh zero position clip tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
