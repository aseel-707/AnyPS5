#include "SpirvBackend/SpirvEmitterInstructions.hpp"
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <vector>
#include <spirv/unified1/spirv.hpp>

namespace {
using namespace ShaderRecompiler;

struct Emitted {
    std::vector<std::uint32_t> words;
    std::uint32_t laneId, data, address, exec, result;
};

Emitted emit(std::uint32_t wave, std::uint32_t host) {
    IrProgram program;
    program.SetWaveSize(wave);
    program.Resources().stage = IrShaderStage::Pixel;
    SpirvEmitterState state(program, {});
    state.hostSubgroupSize = host;
    state.subgroupLocalInvocationIdVariable = state.module.AllocateId();
    SpirvValueEmitContext ctx(state);
    auto& data = program.CreateValue(IrOpcode::Void, IrType::U32);
    auto& address = program.CreateValue(IrOpcode::Void, IrType::U32);
    auto& exec = program.CreateValue(IrOpcode::Void, IrType::Bool);
    auto& permute = program.CreateValue(IrOpcode::PermuteU32, IrType::U32);
    for (auto* arg : {&data, &address, &exec}) permute.AddArgument(arg);
    const auto result = EmitPermuteU32(ctx, permute);
    return {state.module.Finalize(), state.subgroupLocalInvocationIdVariable, ctx.Def(&data), ctx.Def(&address), ctx.Def(&exec), result};
}

struct Wave {
    std::uint64_t present, exec;
    std::uint32_t receiver, target;
};

std::uint32_t evaluate(const Emitted& shader, const Wave& wave) {
    std::vector<std::uint64_t> ids(shader.words.at(3));
    for (std::size_t at = 5; at < shader.words.size();) {
        const auto w = std::span(shader.words).subspan(at);
        const auto n = w[0] >> spv::WordCountShift;
        if (n == 0 || n > w.size()) throw std::runtime_error("bad SPIR-V instruction");
        at += n;
        const auto arg = [&](std::size_t i) { return static_cast<std::uint32_t>(ids.at(w[i])); };
        switch (w[0] & spv::OpCodeMask) {
        case spv::OpTypeBool: case spv::OpTypeInt: case spv::OpTypeVector: case spv::OpCapability: break;
        case spv::OpConstant: ids.at(w[2]) = w[3]; break;
        case spv::OpConstantFalse: ids.at(w[2]) = 0; break;
        case spv::OpConstantTrue: ids.at(w[2]) = 1; break;
        case spv::OpCopyObject: ids.at(w[2]) = ids.at(w[3]); break;
        case spv::OpLoad:
            if (w[3] != shader.laneId) throw std::runtime_error("unexpected load");
            ids.at(w[2]) = wave.receiver;
            break;
        case spv::OpGroupNonUniformShuffle: {
            const auto src = arg(5);
            if (src >= 64u) throw std::runtime_error("bad sender id");
            const bool present = (wave.present >> src) & 1u;
            if (w[4] == shader.data) ids.at(w[2]) = present ? 0x1000u + src : 0x7fc0deadu;
            else if (w[4] == shader.address) ids.at(w[2]) = present ? wave.target * 4u : (wave.receiver & 31u) * 4u;
            else if (w[4] == shader.exec) ids.at(w[2]) = present ? (wave.exec >> src) & 1u : 1u;
            else throw std::runtime_error("unexpected shuffle operand");
            break;
        }
        case spv::OpGroupNonUniformBallot:
            if (w[4] != shader.exec) throw std::runtime_error("unexpected ballot predicate");
            ids.at(w[2]) = wave.present & wave.exec;
            break;
        case spv::OpVectorExtractDynamic: {
            const auto index = arg(4);
            if (index > 1u) throw std::runtime_error("unexpected dynamic ballot word");
            ids.at(w[2]) = static_cast<std::uint32_t>(ids.at(w[3]) >> (index * 32u));
            break;
        }
        case spv::OpCompositeExtract: {
            if (w[4] > 1u) throw std::runtime_error("unexpected ballot word");
            ids.at(w[2]) = static_cast<std::uint32_t>(ids.at(w[3]) >> (w[4] * 32u));
            break;
        }
        case spv::OpBitwiseAnd: ids.at(w[2]) = arg(3) & arg(4); break;
        case spv::OpBitwiseOr: ids.at(w[2]) = arg(3) | arg(4); break;
        case spv::OpNot: ids.at(w[2]) = ~arg(3); break;
        case spv::OpSelect: ids.at(w[2]) = arg(3) ? ids.at(w[4]) : ids.at(w[5]); break;
        case spv::OpShiftRightLogical: ids.at(w[2]) = arg(3) >> arg(4); break;
        case spv::OpShiftLeftLogical: ids.at(w[2]) = arg(3) << arg(4); break;
        case spv::OpIEqual: ids.at(w[2]) = arg(3) == arg(4); break;
        case spv::OpINotEqual: ids.at(w[2]) = arg(3) != arg(4); break;
        case spv::OpULessThan: ids.at(w[2]) = arg(3) < arg(4); break;
        case spv::OpUGreaterThanEqual: ids.at(w[2]) = arg(3) >= arg(4); break;
        case spv::OpLogicalAnd: ids.at(w[2]) = arg(3) && arg(4); break;
        default: std::fprintf(stderr, "unhandled permute op %u\n", w[0] & spv::OpCodeMask); throw std::runtime_error("unexpected permute instruction");
        }
    }
    return static_cast<std::uint32_t>(ids.at(shader.result));
}

bool check(const Emitted& block, const Wave& wave, std::uint32_t expected, const char* name) {
    const auto actual = evaluate(block, wave);
    if (actual == expected) return true;
    std::fprintf(stderr, "%s: got 0x%08x, expected 0x%08x\n", name, actual, expected);
    return false;
}
}

int main() {
    try {
        const auto wave32 = emit(32, 32);
        const auto wave64 = emit(64, 64);
        const auto wave64on32 = emit(64, 32);
        bool ok = check(wave32, {0x7, 0x7, 0, 0}, 0x1002u, "missing sender cannot replace highest active sender");
        ok &= check(wave32, {0x7, 0x7, 1, 0}, 0u, "unaddressed active receiver");
        ok &= check(wave32, {0xffffffffu, 0x9, 0, 0}, 0x1003u, "present sender outside EXEC");
        ok &= check(wave32, {0xffffffffu, 0xffffffffu, 0, 0}, 0x101fu, "full wave collision");
        ok &= check(wave64, {0x0000000f000000ffull, 0x0000000500000081ull, 32, 0}, 0x1022u, "independent high half");
        ok &= check(wave64, {0x0000000f000000ffull, 0x0000000500000081ull, 0, 0}, 0x1007u, "independent low half");
        ok &= check(wave64on32, {0x1f, 0x15, 0, 0}, 0x1004u, "wave64 on a native 32-lane fragment subgroup");
        return ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
