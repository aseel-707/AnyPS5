#include "IntermediateRepresentation/IrProgram.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ShaderRecompiler;

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void ExpectValidationError(const IrProgram& program, bool requireSsa, const std::string& expectedMessage) {
    try {
        ValidateProgram(program, requireSsa);
    } catch (const std::runtime_error& error) {
        if (std::string(error.what()) != expectedMessage) {
            throw std::runtime_error("unexpected validation error: got \"" + std::string(error.what()) + "\", expected \"" + expectedMessage + "\"");
        }
        return;
    }
    throw std::runtime_error("ValidateProgram succeeded when expected to fail with: " + expectedMessage);
}

IrBlock& AddSingleReturnBlock(IrProgram& program) {
    auto& block = program.CreateBlock();
    program.SetEntryBlock(block);
    program.BlockOrder().push_back(&block);
    auto& info = program.Metadata().blockInfo.emplace_back();
    info.id = 0u;
    info.terminator.kind = TerminatorKind::Return;
    return block;
}

void CheckHighFanoutValid() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(7u);

    constexpr std::size_t count = 16000;
    for (std::size_t index = 0; index < count; ++index) {
        auto& inst = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
        inst.AddArgument(&root);
        inst.AddArgument(&imm);
        block.AppendInstruction(&inst);
    }

    ValidateProgram(program, true);
}

void CheckRepeatedOperandSlotsAndImmediates() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(42u);

    auto& selfAdd = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    selfAdd.AddArgument(&root);
    selfAdd.AddArgument(&root);
    block.AppendInstruction(&selfAdd);

    auto& immAdd = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    immAdd.AddArgument(&imm);
    immAdd.AddArgument(&imm);
    block.AppendInstruction(&immAdd);

    ValidateProgram(program, true);
}

void CheckMissingReverseUseRejected() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(1u);

    auto& inst = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    inst.SetDetachedOperands({&root, &imm}, {});
    block.AppendInstruction(&inst);

    ExpectValidationError(program, true, "IAdd32 argument 0 is absent from UndefU32 reverse uses");
}

void CheckMissingSecondRepeatedOperandRejected() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& other = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&other);

    auto& first = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    first.AddArgument(&root);
    first.AddArgument(&other);
    block.AppendInstruction(&first);

    auto& broken = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    broken.SetDetachedOperands({&root, &root}, {});
    block.AppendInstruction(&broken);

    ExpectValidationError(program, true, "IAdd32 argument 0 is absent from UndefU32 reverse uses");
}

void CheckMissingImmediateReverseUseRejected() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(9u);

    auto& valid = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    valid.AddArgument(&root);
    valid.AddArgument(&imm);
    block.AppendInstruction(&valid);

    auto& detached = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    detached.SetDetachedOperands({&imm, &root}, {});
    block.AppendInstruction(&detached);

    ExpectValidationError(program, true, "IAdd32 argument 0 is absent from Void reverse uses");
}

void CheckCollidingValueIdsHandledSafely() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);

    IrValue externalImm(IrOpcode::Void, IrType::U32, root.Id());
    externalImm.SetImmediateU32(3u);

    auto& valid = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    valid.AddArgument(&root);
    valid.AddArgument(&externalImm);
    block.AppendInstruction(&valid);

    ValidateProgram(program, true);

    auto& broken = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    broken.SetDetachedOperands({&externalImm, &root}, {});
    block.AppendInstruction(&broken);

    ExpectValidationError(program, true, "IAdd32 argument 0 is absent from Void reverse uses");
}

void CheckSameBlockOrderRejected() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(5u);
    auto& laterDef = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    auto& earlierUse = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    earlierUse.AddArgument(&laterDef);
    earlierUse.AddArgument(&imm);
    block.AppendInstruction(&earlierUse);
    block.AppendInstruction(&laterDef);

    ExpectValidationError(program, true, "value IR instruction uses a same-block definition before it");
}

void CheckNonBlockUserInOperandUsesIgnored() {
    IrProgram program;
    auto& block = AddSingleReturnBlock(program);
    auto& root = program.CreateValue(IrOpcode::UndefU32, IrType::U32);
    block.AppendInstruction(&root);
    auto& imm = program.CreateValue(IrOpcode::Void, IrType::U32);
    imm.SetImmediateU32(2u);

    auto& detachedUser = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    detachedUser.AddArgument(&root);
    detachedUser.AddArgument(&imm);

    auto& inBlockUser = program.CreateValue(IrOpcode::IAdd32, IrType::U32);
    inBlockUser.AddArgument(&root);
    inBlockUser.AddArgument(&imm);
    block.AppendInstruction(&inBlockUser);

    ValidateProgram(program, true);
}

}

int main() {
    try {
        CheckHighFanoutValid();
        CheckRepeatedOperandSlotsAndImmediates();
        CheckMissingReverseUseRejected();
        CheckMissingSecondRepeatedOperandRejected();
        CheckMissingImmediateReverseUseRejected();
        CheckCollidingValueIdsHandledSafely();
        CheckSameBlockOrderRejected();
        CheckNonBlockUserInOperandUsesIgnored();
        Require(true, "unreachable");
        std::puts("8 ValidateProgram reverse-use suites passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "ValidateProgram test failed: %s\n", error.what());
        return 1;
    }
}
