#include "BdaAbi.hpp"
#include "FlatLdsWriterTrace.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include "SpirvBackend/SpirvEmitter.hpp"
#include <spirv/unified1/spirv.hpp>
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using namespace ShaderRecompiler;
using Word = std::uint32_t;
using Scalar = std::uint64_t;
using Module = std::vector<Word>;
constexpr Word Sentinel = 0xdeadbeefu;

void Require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

enum class Source { Flat, Atomic, Direct, Explicit, PrivateFlat, Global, ReadOnly, DynamicFlat, GlobalFlat, Mixed, MixedDirectFirst };

Module Emit(Source source, bool enable, bool spanned = true, FlatLdsWrite* traced = nullptr, bool anyWidth = false) {
    IrProgram program;
    program.SetWaveSize(64);
    auto& block = program.CreateBlock();
    program.SetEntryBlock(block);
    program.BlockOrder().push_back(&block);
    BlockInfo info;
    info.id = block.Id();
    info.terminator.kind = TerminatorKind::Return;
    program.Metadata().blockInfo.push_back(info);
    program.Resources().stage = IrShaderStage::Compute;
    program.Metadata().shaderInfoComplete = true;
    program.Resources().srtPlanComplete = program.Resources().resourceTrackingComplete = true;
    MemoryInfo flat;
    flat.kind = source == Source::Global ? ResourceKind::Global : ResourceKind::Flat;
    flat.addressIsFull = true;
    MemoryInfo ds;
    ds.kind = ResourceKind::Lds;
    program.Resources().memoryInfo = {flat, ds};
    const auto number = [&](Word n) -> IrValue* {
        auto& v = program.CreateValue(IrOpcode::Void, IrType::U32);
        v.SetImmediateU32(n);
        return &v;
    };
    const auto emit = [&](IrOpcode op, IrType type, std::initializer_list<IrValue*> args) -> IrValue* {
        auto& v = program.CreateValue(op, type);
        for (auto* a : args) v.AddArgument(a);
        block.AppendInstruction(&v);
        return &v;
    };
    auto* lane = emit(IrOpcode::GetBuiltin, IrType::U32, {number(static_cast<Word>(StageInputKind::LocalInvocationIndex)), number(0)});
    auto* peer = emit(IrOpcode::BitwiseXor32, IrType::U32, {lane, number(32)});
    auto* ownOffset = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {lane, number(2)});
    auto* peerOffset = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {peer, number(2)});
    auto* value = emit(IrOpcode::IAdd32, IrType::U32, {lane, number(0x1000)});
    auto& active = program.CreateValue(IrOpcode::Void, IrType::Bool);
    active.SetImmediateBool(true);
    if (source == Source::MixedDirectFirst) {
        emit(IrOpcode::WriteSharedU32, IrType::Void, {ownOffset, value, &active})->SetFlags(MemoryFlags{1, 0x0f8});
    }
    if (source == Source::Direct) {
        emit(IrOpcode::WriteSharedU32, IrType::Void, {ownOffset, value, &active})->SetFlags(MemoryFlags{1, 0x100});
    } else {
        program.Info().usesDma = true;
        program.Info().bdaWrites = source != Source::ReadOnly;
        auto* high = number(source == Source::PrivateFlat ? PrivateApertureHigh : source == Source::GlobalFlat ? 0u : SharedApertureHigh);
        if (source == Source::DynamicFlat) {
            auto* upper = emit(IrOpcode::ShiftRightLogical32, IrType::U32, {lane, number(16)});
            high = emit(IrOpcode::BitwiseOr32, IrType::U32, {upper, high});
        }
        auto* resource = emit(IrOpcode::GetAddressResource, IrOpcodeType(IrOpcode::GetAddressResource), {ownOffset, high});
        if (source == Source::ReadOnly) {
            emit(IrOpcode::LoadAddressU32, IrType::U32, {resource, ownOffset, high, &active})->SetFlags(MemoryFlags{0, 0x100});
        } else {
            const bool atomic = source == Source::Atomic;
            emit(atomic ? IrOpcode::AddressAtomicSwap32 : IrOpcode::StoreAddressU32, atomic ? IrType::U32 : IrType::Void,
                 {resource, ownOffset, high, value, &active})->SetFlags(MemoryFlags{0, 0x100});
        }
    }
    if (source == Source::Mixed) {
        emit(IrOpcode::WriteSharedU32, IrType::Void, {ownOffset, value, &active})->SetFlags(MemoryFlags{1, 0x104});
    }
    emit(IrOpcode::Waitcnt, IrType::Void, {});
    if (source == Source::Explicit) emit(IrOpcode::Barrier, IrType::Void, {});
    emit(IrOpcode::LoadSharedU32, IrType::U32, {peerOffset, &active})->SetFlags(MemoryFlags{1, 0x108});
    ShaderComputeInputInfo compute{};
    compute.threadsNum[0] = 64;
    compute.threadsNum[1] = compute.threadsNum[2] = 1;
    compute.hostSubgroupSize = 32;
    compute.waveSize = 64;
    compute.ldsSizeDwords = 64;
    compute.threadIdsNum = 1;
    constexpr std::array<Word, 11> caps{spv::CapabilityShader, spv::CapabilityInt64, spv::CapabilityPhysicalStorageBufferAddresses,
        spv::CapabilityStorageBuffer8BitAccess, spv::CapabilityGroupNonUniform, spv::CapabilityGroupNonUniformBallot,
        spv::CapabilityGroupNonUniformShuffle, spv::CapabilityInt8, spv::CapabilityGroupNonUniformVote,
        spv::CapabilityGroupNonUniformArithmetic, spv::CapabilityGroupNonUniformShuffleRelative};
    constexpr std::array<std::string_view, 2> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    SpirvTargetOptions target{0x00403000u, 0x00010600u, 32, BdaAbi::Version, caps, extensions};
    target.spannedWaves = spanned;
    target.spannedAnySubgroup = anyWidth;
    target.flatWaveLdsScope = enable;
    target.traceFlatLdsWriters = traced != nullptr;
    SpirvEmitInfo emitted{};
    auto module = SpirvEmitter{}.Emit(program, {nullptr, nullptr, &compute}, BindingAllocator{}.Allocate(program, {0, 0, 0, 128}), target, &emitted);
    Require(emitted.fullSubgroups == spanned && emitted.groupMultiplier == 1u, "wrong guest wave64 execution mode");
    if (traced != nullptr) *traced = emitted.flatOnlyLdsWrite;
    else Require(emitted.flatOnlyLdsWrite == FlatLdsWrite::None, "disabled trace classified a shader");
    return module;
}

void CheckTrace() {
    for (const bool fix : {false, true}) {
        for (const bool spanned : {false, true}) {
            for (const auto source : {Source::Flat, Source::Atomic, Source::Explicit, Source::DynamicFlat, Source::ReadOnly,
                                      Source::Global, Source::GlobalFlat, Source::PrivateFlat, Source::Direct, Source::Mixed, Source::MixedDirectFirst}) {
                const auto reference = Emit(source, fix, spanned);
                FlatLdsWrite route = FlatLdsWrite::None;
                Require(Emit(source, fix, spanned, &route) == reference, "trace changed generated SPIR-V");
                const bool constant = source == Source::Flat || source == Source::Atomic || source == Source::Explicit;
                const auto expected = !spanned ? FlatLdsWrite::None : constant ? FlatLdsWrite::Shared :
                                      source == Source::DynamicFlat ? FlatLdsWrite::Possible : FlatLdsWrite::None;
                Require(route == expected, "wrong FLAT-only source or execution mode");
            }
        }
    }
    FlatLdsWrite variable = FlatLdsWrite::Shared;
    const auto any = Emit(Source::Flat, false, true, nullptr, true);
    Require(Emit(Source::Flat, false, true, &variable, true) == any && variable == FlatLdsWrite::None,
            "an unconstrained host subgroup size is not proof of two halves");
    Require(!FlatLdsWriterTrace::Enabled(nullptr) && !FlatLdsWriterTrace::Enabled("") && !FlatLdsWriterTrace::Enabled("0") &&
            !FlatLdsWriterTrace::Enabled("10") && FlatLdsWriterTrace::Enabled("1"), "trace not explicitly opt-in");
    FlatLdsWriterTrace trace;
    std::vector<std::string> lines;
    const auto save = [&](const char* line) { lines.emplace_back(line); };
    trace.Report(42, 12, FlatLdsWrite::None, save);
    trace.Report(42, 12, FlatLdsWrite::Shared, save);
    trace.Report(42, 12, FlatLdsWrite::Possible, save);
    trace.Report(42, 13, FlatLdsWrite::Possible, save);
    Require(lines.size() == 2 && lines[0] == "[flat-lds-writer] code=000000000000002a words=12 guest_wave=64 host_subgroup=32 direct_ds_writes=0 aperture=constant-shared\n" &&
            lines[1].ends_with("aperture=runtime-dependent\n"), "wrong identity, deduplication, or line fields");
    for (std::size_t i = 2; i < FlatLdsWriterTrace::Capacity + 5; ++i) trace.Report(i, 25, FlatLdsWrite::Shared, save);
    Require(lines.size() == FlatLdsWriterTrace::Capacity + 1 && lines.back().find("additional programs omitted") != std::string::npos,
            "trace overflow was silent or emitted more than one notice");
}

struct Shader {
    const Module& words;
    std::vector<std::optional<Scalar>> constants;
    std::vector<Word> bits;
    std::vector<Word> labels;
    std::vector<Word> builtins;
    std::vector<Word> storage;
    Word start = 0;

    explicit Shader(const Module& m) : words(m), constants(m.at(3)), bits(constants.size()), labels(constants.size()),
        builtins(constants.size(), ~0u), storage(constants.size(), ~0u) {
        Word entry = 0;
        for (Word pos = 5; pos < m.size();) {
            const auto* w = m.data() + pos + 1;
            const Word size = m[pos] >> 16;
            Require(size && size <= m.size() - pos, "invalid emitted instruction");
            switch (m[pos] & 65535u) {
            case spv::OpEntryPoint: entry = w[1]; break;
            case spv::OpFunction: if (w[1] == entry) start = pos + size; break;
            case spv::OpTypeInt: bits.at(w[0]) = w[1]; break;
            case spv::OpConstant: constants.at(w[1]) = Scalar(w[2]) | (size == 5 ? Scalar(w[3]) << 32 : 0u); break;
            case spv::OpConstantTrue: case spv::OpConstantFalse: constants.at(w[1]) = (m[pos] & 65535u) == spv::OpConstantTrue; break;
            case spv::OpVariable:
                storage.at(w[1]) = w[2];
                if (w[2] == spv::StorageClassPrivate && size == 5) constants.at(w[1]) = constants.at(w[3]);
                break;
            case spv::OpDecorate: if (w[1] == spv::DecorationBuiltIn) builtins.at(w[0]) = w[2]; break;
            case spv::OpLabel: labels.at(w[0]) = pos; break;
            }
            pos += size;
        }
        Require(start != 0, "no entry function in emitted module");
    }
};

struct Lane {
    enum class Event { Step, Rendezvous, Done };
    Word pc = 0, label = 0, previous = 0;
    std::vector<std::optional<Scalar>> v;
    std::vector<std::optional<Word>> shared;
    std::optional<Word> observed;
    explicit Lane(const Shader& shader) : pc(shader.start), v(shader.constants), shared(v.size()) {}

    Event Step(const Shader& s, Word lane, std::array<Word, 64>& lds) {
        const auto code = s.words.at(pc);
        const auto* w = &s.words.at(pc) + 1;
        pc += code >> 16;
        const auto get = [&](Word id) { return v.at(id).value(); };
        const auto set = [&](Scalar val) {
            const Word bits = s.bits.at(w[0]);
            v.at(w[1]) = bits == 0u || bits == 64u ? val : val & ((Scalar(1) << bits) - 1u);
        };
        switch (code & 65535u) {
        case spv::OpLabel: previous = label; label = w[0]; break;
        case spv::OpSelectionMerge: case spv::OpLoopMerge: case spv::OpMemoryBarrier: break;
        case spv::OpControlBarrier:
            Require(get(w[0]) == spv::ScopeWorkgroup && get(w[1]) == spv::ScopeWorkgroup, "barrier does not cover both halves");
            Require((get(w[2]) & (spv::MemorySemanticsAcquireReleaseMask | spv::MemorySemanticsWorkgroupMemoryMask)) ==
                    (spv::MemorySemanticsAcquireReleaseMask | spv::MemorySemanticsWorkgroupMemoryMask), "barrier does not publish LDS");
            return Event::Rendezvous;
        case spv::OpBranch: pc = s.labels.at(w[0]); break;
        case spv::OpBranchConditional: pc = s.labels.at(get(w[0]) ? w[1] : w[2]); break;
        case spv::OpAccessChain:
            Require(s.storage.at(w[2]) == spv::StorageClassWorkgroup && (code >> 16) == 5, "unexpected pointer on selected LDS path");
            shared.at(w[1]) = static_cast<Word>(get(w[3]));
            break;
        case spv::OpLoad:
            if (s.builtins.at(w[2]) == spv::BuiltInLocalInvocationIndex) set(lane);
            else if (s.builtins.at(w[2]) == spv::BuiltInSubgroupId) set(lane / 32u);
            else if (s.builtins.at(w[2]) == spv::BuiltInSubgroupLocalInvocationId) set(lane % 32u);
            else if (s.storage.at(w[2]) == spv::StorageClassPrivate) set(get(w[2]));
            else {
                const auto index = shared.at(w[2]).value();
                Require(index == (lane ^ 32u) && !observed, "load did not read its unique peer in the other half");
                observed = lds.at(index);
                set(*observed);
            }
            break;
        case spv::OpAtomicLoad: {
            const auto index = shared.at(w[2]).value();
            Require(index == lane, "atomic read outside the lane's own LDS slot");
            set(lds.at(index));
            break;
        }
        case spv::OpAtomicCompareExchange: {
            const auto index = shared.at(w[2]).value();
            Require(index == lane, "atomic write outside the lane's own LDS slot");
            const Word old = lds.at(index);
            if (old == get(w[7])) lds.at(index) = static_cast<Word>(get(w[6]));
            set(old);
            break;
        }
        case spv::OpStore:
            if (s.storage.at(w[0]) == spv::StorageClassPrivate) v.at(w[0]) = get(w[1]);
            else {
                const auto index = shared.at(w[0]).value();
                Require(index == lane, "store outside the lane's own LDS slot");
                lds.at(index) = static_cast<Word>(get(w[1]));
            }
            break;
        case spv::OpPhi: {
            bool found = false;
            for (Word i = 2; i + 1 < (code >> 16) - 1; i += 2) {
                if (w[i + 1] == previous) { set(get(w[i])); found = true; break; }
            }
            Require(found, "no value for phi predecessor");
            break;
        }
        case spv::OpUConvert: set(get(w[2])); break;
        case spv::OpNot: set(~get(w[2])); break;
        case spv::OpLogicalNot: set(!get(w[2])); break;
        case spv::OpIAdd: set(get(w[2]) + get(w[3])); break;
        case spv::OpShiftLeftLogical: set(get(w[2]) << get(w[3])); break;
        case spv::OpShiftRightLogical: set(get(w[2]) >> get(w[3])); break;
        case spv::OpBitwiseXor: set(get(w[2]) ^ get(w[3])); break;
        case spv::OpBitwiseAnd: set(get(w[2]) & get(w[3])); break;
        case spv::OpBitwiseOr: set(get(w[2]) | get(w[3])); break;
        case spv::OpLogicalAnd: set(get(w[2]) && get(w[3])); break;
        case spv::OpLogicalOr: set(get(w[2]) || get(w[3])); break;
        case spv::OpIEqual: set(get(w[2]) == get(w[3])); break;
        case spv::OpINotEqual: set(get(w[2]) != get(w[3])); break;
        case spv::OpULessThan: set(get(w[2]) < get(w[3])); break;
        case spv::OpULessThanEqual: set(get(w[2]) <= get(w[3])); break;
        case spv::OpReturn: return Event::Done;
        default: std::fprintf(stderr, "unsupported executed opcode %u\n", code & 65535u); throw std::runtime_error("unexpected instruction on routed LDS path");
        }
        return Event::Step;
    }
};

Word Run(const Shader& shader, Word first) {
    std::array<Word, 64> memory;
    memory.fill(Sentinel);
    std::vector<Lane> lanes(64, Lane(shader));
    const auto advance = [&](Word half) {
        for (Word steps = 0; steps < 12000; ++steps) {
            const auto pos = lanes[half * 32].pc;
            Lane::Event common{};
            for (Word i = half * 32; i < (half + 1) * 32; ++i) {
                Require(pos == lanes[i].pc, "the straight-line fixture diverged within one half");
                const auto event = lanes[i].Step(shader, i, memory);
                if (i != half * 32) Require(event == common, "different execution boundaries within one half");
                common = event;
            }
            if (common != Lane::Event::Step) return std::pair{common, pos};
        }
        throw std::runtime_error("instruction budget exceeded");
    };
    for (Word phase = 0; phase < 20; ++phase) {
        const auto a = advance(first);
        const auto b = advance(1 - first);
        Require(a == b, "halves did not reach the same execution boundary");
        if (a.first != Lane::Event::Done) continue;
        Word stale = 0;
        for (Word i = 0; i < 64; ++i) {
            Require(memory[i] == 0x1000u + i, "an LDS write was lost or misaddressed");
            const auto peer = lanes[i].observed.value();
            Require(peer == Sentinel || peer == 0x1000u + (i ^ 32u), "unexpected peer value");
            if (peer == Sentinel) { Require(i / 32 == first, "second half observed stale data"); ++stale; }
        }
        return stale;
    }
    throw std::runtime_error("rendezvous budget exceeded");
}
}

int main() {
    try {
        CheckTrace();
        bool allMatch = true;
        for (const auto source : {Source::Flat, Source::Atomic, Source::Direct, Source::Explicit, Source::DynamicFlat}) {
            for (const bool enabled : {false, true}) {
                const auto words = Emit(source, enabled);
                const Shader shader(words);
                bool match = true;
                for (Word first : {0u, 1u}) {
                    const auto stale = Run(shader, first);
                    const auto expected = (!enabled && (source == Source::Flat || source == Source::Atomic || source == Source::DynamicFlat)) ? 32u : 0u;
                    std::printf("source=%u opt-in=%d first=%u stale=%u/64 expected=%u\n", unsigned(source), enabled, first, stale, expected);
                    match &= stale == expected;
                }
                allMatch &= match;
            }
        }
        for (const auto source : {Source::PrivateFlat, Source::GlobalFlat, Source::Global, Source::ReadOnly}) {
            Require(Emit(source, false) == Emit(source, true), "opt-in changed a shader with no possible shared writer");
        }
        Require(Emit(Source::Flat, false, false) == Emit(Source::Flat, true, false), "opt-in changed a non-spanned shader");
        Require(allMatch, "wrong peer values under the complementary split-wave schedules");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
