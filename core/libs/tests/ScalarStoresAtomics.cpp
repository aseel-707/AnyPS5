#include "Translation/TranslationContext.hpp"
#include "RdnaDecoder/RdnaMemoryOpDecoder.hpp"
#include <array>
#include <stdexcept>
#include <string>

using namespace ShaderRecompiler;
static void Require(bool value, const std::string& what) { if (!value) throw std::runtime_error("scalar stores and atomics: " + what); }
static void Check(std::uint32_t opcode, RdnaOpcode expected, std::uint32_t dwords, std::uint32_t offsetField, std::uint32_t offset, IrOpcode effect) {
    const std::array<std::uint32_t, 2> code{
        (0x3du << 26u) | (opcode << 18u) | (4u << 6u) | 1u,
        (125u << 25u) | offsetField
    };
    const RdnaInstruction instruction = DecodeRdnaSmem(0u, code, 0u);
    const std::string name = "opcode " + std::to_string(opcode);
    Require(instruction.op == expected, name + " decoded as another instruction");
    Require(instruction.family == RdnaInstructionFamily::SMEM, name + " is not SMEM");
    Require(instruction.dataDwordCount == dwords, name + " has the wrong dword count");
    Require(instruction.memoryOffset == offset, name + " has the wrong offset");
    IrProgram program;
    auto& block = program.CreateBlock();
    program.SetEntryBlock(block);
    TranslationContext context(program, block, 256);
    context.TranslateInstruction(instruction);
    bool writes = false;
    for (const auto* value : block.Instructions()) writes = writes || value->Opcode() == effect;
    Require(writes, name + " was not translated to its memory operation");
}
int main() {
    Check(0x10u, RdnaOpcode::SStoreDword, 1u, 0x1ffff0u, 0xfffffff0u, IrOpcode::StoreAddressU32);
    Check(0x12u, RdnaOpcode::SStoreDwordx4, 4u, 0x10u, 0x10u, IrOpcode::StoreAddressU32x4);
    Check(0x18u, RdnaOpcode::SBufferStoreDword, 1u, 0xffff0u, 0xffff0u, IrOpcode::StoreBufferU32);
    Check(0x1au, RdnaOpcode::SBufferStoreDwordx4, 4u, 0x1ffff0u, 0xffff0u, IrOpcode::StoreBufferU32x4);
    Check(0x41u, RdnaOpcode::SBufferAtomicCmpswap, 2u, 0x20u, 0x20u, IrOpcode::BufferAtomicCmpSwap32);
    Check(0x61u, RdnaOpcode::SBufferAtomicCmpswapX2, 4u, 0x20u, 0x20u, IrOpcode::BufferAtomicCmpSwap64);
    Check(0x6cu, RdnaOpcode::SBufferAtomicDecX2, 2u, 0xffff0u, 0xffff0u, IrOpcode::BufferAtomicDec64);
    Check(0x80u, RdnaOpcode::SAtomicSwap, 1u, 0x1ffff0u, 0xfffffff0u, IrOpcode::AddressAtomicSwap32);
    Check(0x8cu, RdnaOpcode::SAtomicDec, 1u, 0x8u, 0x8u, IrOpcode::AddressAtomicDec32);
    Check(0xa1u, RdnaOpcode::SAtomicCmpswapX2, 4u, 0x8u, 0x8u, IrOpcode::AddressAtomicCmpSwap64);
    Check(0xacu, RdnaOpcode::SAtomicDecX2, 2u, 0x1ffff8u, 0xfffffff8u, IrOpcode::AddressAtomicDec64);
}
