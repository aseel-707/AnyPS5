#include <codegen/x86/X64InstructionDecoder.hpp>
#include <codegen/x86/X64OpcodeConstants.hpp>
#include <codegen/CodegenException.hpp>
#include <cstring>

namespace Codegen {

using namespace X64OpcodeConstants;

namespace {

template <bool CollectInfo>
std::size_t DecodeImpl(const std::uint8_t* data, std::size_t available, DecodedInstructionInfo* outInfo) {
    constexpr std::size_t maxInstructionLength = 15;
    std::size_t pos = 0;
    bool rexPresent = false;
    std::uint8_t rex = 0;
    bool operandSizeOverride = false;
    bool addressSizeOverride = false;
    bool repnePrefix = false;
    bool repPrefix = false;

    while (pos < available) {
        if (pos == maxInstructionLength) throw CodegenException("Instruction exceeds 15 bytes");
        const std::uint8_t b = data[pos];

        if (b >= RexMin && b <= RexMax) {
            rexPresent = true;
            rex = b;
            pos += 1;
            continue;
        }

        if (b == PrefixRepne) {
            repnePrefix = true;
        } else if (b == PrefixOperandSize) {
            operandSizeOverride = true;
        } else if (b == PrefixAddressSize) {
            addressSizeOverride = true;
        } else if (b == PrefixRep) {
            if constexpr (CollectInfo) {
                repPrefix = true;
            }
        } else if (b == PrefixSegFs || b == PrefixSegGs) {
            if constexpr (CollectInfo) {
                outInfo->SegmentPrefix = b;
            }
        } else if (b != PrefixLock &&
                   b != PrefixSegCs && b != PrefixSegSs && b != PrefixSegDs &&
                   b != PrefixSegEs) {
            break;
        }

        rexPresent = false;
        rex = 0;
        pos += 1;
    }

    const bool rexW = rexPresent && (rex & RexWBit) != 0;
    const std::size_t operandImmediateSize = operandSizeOverride && !rexW ? ImmSize16 : ImmSize32;

    if (pos >= available) {
        throw CodegenException("Instruction truncated after prefixes");
    }

    if constexpr (CollectInfo) {
        outInfo->RexPrefix = rex;
        outInfo->AddressSize32 = addressSizeOverride;
        outInfo->OpcodeOffset = pos;
    }

    std::uint8_t opcode = data[pos];
    pos += 1;
    bool twoByteOpcode = false;
    bool vexPresent = false;
    bool evexPresent = false;
    std::uint8_t vexMap = 0;
    std::uint8_t xopMap = 0;
    std::uint8_t threeByteMap = 0;
    bool threeByteEscape = false;

    if (opcode == OneByteVex2) {
        if (pos >= available) {
            throw CodegenException("Instruction truncated after VEX2 prefix");
        }
        vexPresent = true;
        vexMap = 1;
        pos += 1;
    } else if (opcode == OneByteVex3) {
        if (pos >= available) {
            throw CodegenException("Instruction truncated after VEX3 prefix");
        }
        vexPresent = true;
        vexMap = static_cast<std::uint8_t>(data[pos] & Vex3MapMask);
        pos += 1;
        if (pos >= available) {
            throw CodegenException("Instruction truncated after VEX3 prefix");
        }
        pos += 1;
    } else if (opcode == XopPrefix && pos < available && (data[pos] & Vex3MapMask) >= XopMapMin) {
        if (pos + 1 >= available) {
            throw CodegenException("Instruction truncated after XOP prefix");
        }
        xopMap = static_cast<std::uint8_t>(data[pos] & Vex3MapMask);
        pos += 2;
    } else if (opcode == EvexPrefix) {
        if (pos + 2 >= available) {
            throw CodegenException("Instruction truncated after EVEX prefix");
        }
        evexPresent = true;
        vexMap = static_cast<std::uint8_t>(data[pos] & EvexMapMask);
        pos += 3;
    } else if (opcode == TwoByteOpcodeEscape) {
        if (pos >= available) {
            throw CodegenException("Instruction truncated after two-byte opcode escape");
        }
        twoByteOpcode = true;
        opcode = data[pos];
        pos += 1;
        if (opcode == ThreeByteEscape38 || opcode == ThreeByteEscape3A) {
            threeByteEscape = true;
            threeByteMap = opcode;
            if (pos >= available) {
                throw CodegenException("Instruction truncated after three-byte opcode escape");
            }
            opcode = data[pos];
            pos += 1;
        }
    }

    if (vexPresent || evexPresent || xopMap != 0) {
        if (pos >= available) {
            throw CodegenException("Instruction truncated after VEX prefix");
        }
        opcode = data[pos];
        pos += 1;
    }

    bool hasModRm = false;
    std::size_t immediateSize = ImmSizeNone;

    const bool vectorImmediate = vexMap == 1 && ((opcode >= 0x70 && opcode <= 0x73) || opcode == 0xC2 || opcode == 0xC4 || opcode == 0xC5 || opcode == 0xC6);

    if (xopMap != 0) {
        hasModRm = true;
        if (xopMap == XopMap8) {
            immediateSize = ImmSize8;
        } else if (xopMap == XopMapA) {
            immediateSize = ImmSize32;
        }
    } else if (vexPresent) {
        if (vexMap == 1 && opcode >= VexNoModRmMin && opcode <= VexNoModRmMax) {
            hasModRm = false;
        } else {
            hasModRm = true;
            if (vexMap == Vex3Map0F3A || vectorImmediate) {
                immediateSize = ImmSize8;
            }
        }
    } else if (evexPresent) {
        hasModRm = true;
        if (vexMap == EvexMap0F3A || vectorImmediate) {
            immediateSize = ImmSize8;
        }
    } else if (threeByteEscape) {
        hasModRm = true;
        if (threeByteMap == ThreeByteEscape3A) {
            immediateSize = ImmSize8;
        }
    } else if (!twoByteOpcode) {
        if ((opcode >= OneByteModRmRangeAMin && opcode <= OneByteModRmRangeAMax) ||
            (opcode >= OneByteModRmRangeBMin && opcode <= OneByteModRmRangeBMax) ||
            (opcode >= OneByteModRmRangeCMin && opcode <= OneByteModRmRangeCMax) ||
            (opcode >= OneByteModRmRangeDMin && opcode <= OneByteModRmRangeDMax) ||
            (opcode >= OneByteModRmRangeEMin && opcode <= OneByteModRmRangeEMax) ||
            (opcode >= OneByteModRmRangeFMin && opcode <= OneByteModRmRangeFMax) ||
            (opcode >= OneByteModRmRangeGMin && opcode <= OneByteModRmRangeGMax) ||
            (opcode >= OneByteModRmRangeHMin && opcode <= OneByteModRmRangeHMax) ||
            opcode == OneByteArpl || opcode == OneByteMovsxd ||
            (opcode >= OneByteModRmRangeIMin && opcode <= OneByteModRmRangeIMax) ||
            opcode == OneByteGrp2Rm8Imm8 || opcode == OneByteGrp2RmImm8 ||
            opcode == OneByteMovImm8 || opcode == OneByteMovImm32 ||
            opcode == OneByteImm32AluCmp || opcode == OneByteImm8Grp1 ||
            opcode == OneByteImm8AluCmp ||
            opcode == OneByteImulRm32Imm32 || opcode == OneByteImulRm32Imm8 ||
            opcode == OneByteShiftRm8By1 || opcode == OneByteShiftRmBy1 ||
            opcode == OneByteShiftRm8ByCl || opcode == OneByteShiftRmByCl ||
            opcode == OneByteTestGrp3Rm8 || opcode == OneByteTestGrp3Rm ||
            opcode == OneByteIncDecRm8 || opcode == OneByteGrp5Rm ||
            (opcode >= OneByteModRmRangeJMin && opcode <= OneByteModRmRangeJMax) ||
            (opcode >= OneByteX87Min && opcode <= OneByteX87Max)) {
            hasModRm = true;
        }

        if (opcode == OneByteImm8AluOrGrp3 || opcode == OneByteImm8AluCmp ||
            opcode == OneByteImm8AddAl || opcode == OneByteImm8OrAl ||
            opcode == OneByteImm8AdcAl || opcode == OneByteImm8SbbAl ||
            opcode == OneByteImm8AndAl || opcode == OneByteImm8SubAl ||
            opcode == OneByteImm8XorAl || opcode == OneByteImm8CmpAl ||
            opcode == OneByteGrp2Rm8Imm8 || opcode == OneByteGrp2RmImm8 ||
            (opcode >= OneByteMovImm8RegMin && opcode <= OneByteMovImm8RegMax) ||
            opcode == OneBytePushImm8 ||
            opcode == OneByteTestAlImm8) {
            immediateSize = ImmSize8;
        } else if (opcode == OneByteImm32AluCmp || opcode == OneByteMovImm32 ||
                   opcode == OneByteImulRm32Imm32 ||
                   opcode == OneByteImm32AddEax || opcode == OneByteImm32OrEax ||
                   opcode == OneByteImm32AdcEax || opcode == OneByteImm32SbbEax ||
                   opcode == OneByteImm32AndEax || opcode == OneByteImm32SubEax ||
                   opcode == OneByteImm32XorEax || opcode == OneByteImm32CmpEax ||
                   opcode == OneBytePushImm32 ||
                   opcode == OneByteTestEaxImm32 ||
                   (opcode >= OneByteMovImm32RegMin && opcode <= OneByteMovImm32RegMax)) {
            if (opcode >= OneByteMovImm32RegMin && opcode <= OneByteMovImm32RegMax) {
                immediateSize = rexW ? ImmSize64 : operandImmediateSize;
            } else {
                immediateSize = operandImmediateSize;
            }
        } else if (opcode == OneByteImm8Grp1 || opcode == OneByteImulRm32Imm8) {
            immediateSize = ImmSize8;
        }

        if (opcode >= OneByteJccRel8Min && opcode <= OneByteJccRel8Max) {
            immediateSize = ImmSize8;
        }

        if (opcode == OneByteCallRel32 || opcode == OneByteJmpRel32) {
            immediateSize = operandImmediateSize;
        }

        if (opcode == OneByteJmpRel8 || opcode == OneByteJrcxz ||
            (opcode >= OneByteLoop && opcode <= OneByteLoopMax) ||
            (opcode >= OneByteInOutImm8Min && opcode <= OneByteInOutImm8Max) ||
            opcode == OneByteInt) {
            immediateSize = ImmSize8;
        }

        if (opcode == OneByteRetImm16 || opcode == OneByteRetFarImm16) {
            immediateSize = ImmSize16;
        }

        if (opcode == OneByteEnter) {
            immediateSize = ImmSizeEnter;
        }

        if (opcode >= OneByteMovMoffsMin && opcode <= OneByteMovMoffsMax) {
            immediateSize = addressSizeOverride ? ImmSize32 : ImmSize64;
        }
    } else {
        if (opcode == TwoByteExtrqInsertqImm8Imm8) {
            if (!operandSizeOverride && !repnePrefix) {
                throw CodegenException("Unsupported 0F 78 opcode without SSE4A prefix");
            }
            hasModRm = true;
            immediateSize = ImmSize16;
        } else if (opcode == TwoByteExtrqInsertqModRm) {
            if (!operandSizeOverride && !repnePrefix) {
                throw CodegenException("Unsupported 0F 79 opcode without SSE4A prefix");
            }
            hasModRm = true;
        } else if (opcode >= TwoByteJccRel32Min && opcode <= TwoByteJccRel32Max) {
            immediateSize = operandImmediateSize;
        } else if (opcode == TwoByteMovImm8ModRm || opcode == TwoByte3DNow) {
            hasModRm = true;
            immediateSize = ImmSize8;
        } else if (opcode >= TwoByteShiftImm8Min && opcode <= TwoByteShiftImm8Max) {
            hasModRm = true;
            immediateSize = ImmSize8;
        } else if (opcode == TwoByteShldImm8 || opcode == TwoByteShrdImm8 ||
                   opcode == TwoByteShufpsImm8 || opcode == TwoByteShufpdImm8 ||
                   opcode == TwoBytePextrw || opcode == TwoBytePinsrw) {
            hasModRm = true;
            immediateSize = ImmSize8;
        } else if (opcode == TwoByteShldCl || opcode == TwoByteShrdCl ||
                   opcode == TwoBytePopcnt || opcode == TwoByteUd1 || opcode == TwoByteUd0 || opcode == TwoByteBtc ||
                   opcode == TwoBytePrefetchw || opcode == TwoByteXaddRm8 ||
                   opcode == TwoByteMovnti || opcode == TwoByteGrp6 ||
                   opcode == TwoByteLar || opcode == TwoByteLsl ||
                   (opcode >= TwoByteMovCrDrMin && opcode <= TwoByteMovCrDrMax)) {
            hasModRm = true;
        } else if ((opcode >= TwoByteCmovRangeMin && opcode <= TwoByteCmovRangeMax) ||
                   (opcode >= TwoByteModRmRangeAMin && opcode <= TwoByteModRmRangeAMax) ||
                   opcode == TwoByteBts ||
                   (opcode >= TwoByteModRmRangeBMin && opcode <= TwoByteModRmRangeBMax) ||
                   (opcode >= TwoByteModRmRangeCMin && opcode <= TwoByteModRmRangeCMax) ||
                   (opcode >= TwoByteModRmRangeDMin && opcode <= TwoByteModRmRangeDMax) ||
                   (opcode >= TwoByteModRmRangeEMin && opcode <= TwoByteModRmRangeEMax) ||
                   (opcode >= TwoByteModRmRangeGMin && opcode <= TwoByteModRmRangeGMax && opcode != TwoByteEmms) ||
                   (opcode >= TwoByteModRmRangeHMin && opcode <= TwoByteModRmRangeHMax) ||
                   (opcode >= TwoByteModRmRangeIMin && opcode <= TwoByteModRmRangeIMax) ||
                   (opcode >= TwoBytePrefetchGrpMin && opcode <= TwoBytePrefetchGrpMax) ||
                   (opcode >= TwoByteSetccMin && opcode <= TwoByteSetccMax) ||
                   opcode == TwoByteImulRmModRm ||
                   opcode == TwoByteGrp7 ||
                   opcode == TwoByteGrp15 ||
                   opcode == TwoByteXadd ||
                   opcode == TwoByteGrp9 ||
                   opcode == TwoByteNopModRm || opcode == TwoByteEndbr) {
            hasModRm = true;
        }
    }

    if (!hasModRm) {
        const std::size_t immPos = pos;
        const std::size_t length = pos + immediateSize;
        if (length > maxInstructionLength) throw CodegenException("Instruction exceeds 15 bytes");
        if (length > available) {
            throw CodegenException("Instruction truncated in immediate operand");
        }
        if constexpr (CollectInfo) {
            outInfo->Length = length;
            if (vexPresent || evexPresent || xopMap != 0) {
                outInfo->FlowKind = ControlFlowKind::Sequential;
                return length;
            }
            outInfo->Opcode = opcode;
            outInfo->IsTwoByteOpcode = twoByteOpcode;
            const bool relativeNearBranch = twoByteOpcode
                ? opcode >= TwoByteJccRel32Min && opcode <= TwoByteJccRel32Max
                : opcode == OneByteCallRel32 || opcode == OneByteJmpRel32 || opcode == OneByteJmpRel8 ||
                  (opcode >= OneByteJccRel8Min && opcode <= OneByteJccRel8Max) ||
                  opcode == OneByteJrcxz || (opcode >= OneByteLoop && opcode <= OneByteLoopMax);
            if (relativeNearBranch) {
                if (operandSizeOverride && !rexW) {
                    outInfo->TruncatesBranchTarget = true;
                    outInfo->FlowKind = twoByteOpcode || (opcode != OneByteCallRel32 && opcode != OneByteJmpRel32 && opcode != OneByteJmpRel8)
                        ? ControlFlowKind::ConditionalBranch
                        : opcode == OneByteCallRel32 ? ControlFlowKind::Call : ControlFlowKind::UnconditionalJump;
                    return length;
                }
                outInfo->HasBranchTarget = true;
                if (!twoByteOpcode) {
                    if (opcode == OneByteCallRel32) {
                        std::int32_t disp = 0;
                        std::memcpy(&disp, data + immPos, 4);
                        outInfo->FlowKind = ControlFlowKind::Call;
                        outInfo->BranchDisp = disp;
                    } else if (opcode == OneByteJmpRel32) {
                        std::int32_t disp = 0;
                        std::memcpy(&disp, data + immPos, 4);
                        outInfo->FlowKind = ControlFlowKind::UnconditionalJump;
                        outInfo->BranchDisp = disp;
                    } else if (opcode == OneByteJmpRel8) {
                        outInfo->FlowKind = ControlFlowKind::UnconditionalJump;
                        outInfo->BranchDisp = static_cast<std::int8_t>(data[immPos]);
                    } else {
                        outInfo->FlowKind = ControlFlowKind::ConditionalBranch;
                        outInfo->BranchDisp = static_cast<std::int8_t>(data[immPos]);
                    }
                } else {
                    std::int32_t disp = 0;
                    std::memcpy(&disp, data + immPos, 4);
                    outInfo->FlowKind = ControlFlowKind::ConditionalBranch;
                    outInfo->BranchDisp = disp;
                }
                return length;
            }
            if (!twoByteOpcode) {
                if (opcode == 0xC3 || opcode == 0xCB || opcode == 0xC2 || opcode == 0xCA) {
                    outInfo->FlowKind = ControlFlowKind::Return;
                    return length;
                }
                if ((opcode >= 0x6c && opcode <= 0x6f) || (opcode >= 0xa0 && opcode <= 0xa7) ||
                    (opcode >= 0xaa && opcode <= 0xaf) || opcode == 0xd7) {
                    outInfo->HasMemoryOperand = true;
                }
                if (opcode == 0x6c || opcode == 0x6d || opcode == 0xaa || opcode == 0xab || opcode == 0xae || opcode == 0xaf) {
                    outInfo->SegmentPrefix = 0;
                }
            } else if (opcode == 0x0B) {
                outInfo->FlowKind = ControlFlowKind::Trap;
                return length;
            }
            outInfo->FlowKind = ControlFlowKind::Sequential;
        }
        return length;
    }

    if (pos >= available) {
        throw CodegenException("Instruction truncated before ModRM byte");
    }

    const std::size_t modrmPos = pos;
    const std::uint8_t modrm = data[pos];
    pos += 1;

    const bool registerOnlyModRm = twoByteOpcode && !threeByteEscape && opcode >= TwoByteMovCrDrMin && opcode <= TwoByteMovCrDrMax;
    const auto mod = registerOnlyModRm ? ModRmModRegister : static_cast<std::uint8_t>((modrm >> ModRmModShift) & ModRmModMask);
    const auto reg = static_cast<std::uint8_t>((modrm >> ModRmRegShift) & ModRmRegMask);
    const auto rm = static_cast<std::uint8_t>(modrm & ModRmRmMask);

    if (!vexPresent && !evexPresent && !twoByteOpcode &&
        (opcode == OneByteTestGrp3Rm8 || opcode == OneByteTestGrp3Rm) &&
        reg <= Grp3RegTestMax) {
        immediateSize = (opcode == OneByteTestGrp3Rm8)
            ? ImmSize8
            : operandImmediateSize;
    }

    if (mod != ModRmModRegister && rm == ModRmRmSibPresent) {
        if (pos >= available) {
            throw CodegenException("Instruction truncated before SIB byte");
        }
        const std::uint8_t sib = data[pos];
        const auto base = static_cast<std::uint8_t>(sib & SibBaseMask);
        pos += 1;

        if (mod == ModRmModIndirect && base == SibBaseDisp32) {
            pos += Disp32Size;
        }
    }

    const bool isRipRel = mod == ModRmModIndirect && rm == ModRmRmRipRelative;

    if (mod == ModRmModDisp8) {
        pos += Disp8Size;
    } else if (mod == ModRmModDisp32 || isRipRel) {
        pos += Disp32Size;
    }

    pos += immediateSize;

    if (pos > maxInstructionLength) throw CodegenException("Instruction exceeds 15 bytes");
    if (pos > available) {
        throw CodegenException("Instruction truncated in displacement or immediate operand");
    }

    if constexpr (CollectInfo) {
        outInfo->Length = pos;
        outInfo->HasModRm = true;
        outInfo->ModRmByte = modrm;
        outInfo->ModRmOffset = modrmPos;
        outInfo->ModRmRegField = reg;
        if (mod != ModRmModRegister) {
            outInfo->HasMemoryOperand = true;
        }
        if (isRipRel) {
            outInfo->HasRipRelativeDisp = true;
            outInfo->RipRelativeDispOffset = modrmPos + 1;
        }

        if (vexPresent || evexPresent || xopMap != 0) {
            if (vexPresent && vexMap == 1 && opcode == TwoByteMaskmov &&
                ((modrm >> ModRmModShift) & ModRmModMask) == ModRmModRegister) {
                outInfo->HasMemoryOperand = true;
            }
            outInfo->FlowKind = ControlFlowKind::Sequential;
            return pos;
        }

        outInfo->Opcode = threeByteEscape ? threeByteMap : opcode;
        outInfo->IsTwoByteOpcode = twoByteOpcode;

        if (!twoByteOpcode) {
            if (opcode == OneByteGrp5Rm) {
                if (reg == 2) {
                    outInfo->FlowKind = isRipRel ? ControlFlowKind::Call : ControlFlowKind::IndirectCall;
                    return pos;
                }
                if (reg == 4) {
                    if (isRipRel) {
                        std::int32_t disp = 0;
                        std::memcpy(&disp, data + modrmPos + 1, 4);
                        outInfo->FlowKind = ControlFlowKind::UnconditionalJump;
                        outInfo->HasBranchTarget = true;
                        outInfo->BranchDisp = disp;
                    } else {
                        outInfo->FlowKind = ControlFlowKind::IndirectJump;
                    }
                    return pos;
                }
                if (reg == 3 || reg == 5) {
                    outInfo->FlowKind = reg == 3 ? ControlFlowKind::IndirectCall : ControlFlowKind::IndirectJump;
                    return pos;
                }
            }
            if (opcode == OneByteLea) {
                outInfo->HasMemoryOperand = false;
            }
        } else if (!threeByteEscape) {
            if (opcode == TwoByteUd1 || opcode == TwoByteUd0) {
                outInfo->FlowKind = ControlFlowKind::Trap;
                return pos;
            }
            if (opcode == TwoByteMaskmov && mod == ModRmModRegister) {
                outInfo->HasMemoryOperand = true;
            } else if (opcode == TwoByteGrp7 && (modrm == 0xC8 || modrm == 0xFA || modrm == 0xFC)) {
                outInfo->HasMemoryOperand = true;
            } else if (opcode == TwoByteGrp15 && repPrefix && reg == 6 && mod == ModRmModRegister) {
                outInfo->HasMemoryOperand = true;
            } else if (opcode == TwoByteNopModRm) {
                outInfo->HasMemoryOperand = false;
            }
        }

        outInfo->FlowKind = ControlFlowKind::Sequential;
    }

    return pos;
}

}

std::size_t X64InstructionDecoder::Decode(const std::uint8_t* data, std::size_t available) const {
    return DecodeImpl<false>(data, available, nullptr);
}

DecodedInstructionInfo X64InstructionDecoder::DecodeInstruction(
    const std::uint8_t* data,
    std::size_t available
) const {
    DecodedInstructionInfo info{};
    (void)DecodeImpl<true>(data, available, &info);
    return info;
}

}
