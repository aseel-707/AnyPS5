#include "prx/libSceAgc/include/Agc.hpp"
#include "prx/libSceAgc/Command/include/Packet.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include <array>
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

extern "C" {

int APS5_VABI sceAgcSuspendPointAndCheckStatus(void) {
    AgcDriverSuspendPoint_nid_postfix();
    return 0;
}

std::uint32_t* APS5_VABI sceAgcAcbInitializeDefaultHardwareState(CommandBuffer* buffer) {
    Agc::Command::CheckAddress(reinterpret_cast<std::uintptr_t>(buffer), alignof(CommandBuffer), __func__);
    Agc::Command::Require(GuestWritable_nid_no_patch(buffer, sizeof(CommandBuffer)), __func__, "command buffer is not writable");

    constexpr std::uint32_t OpcodeNop = 0x10u;
    constexpr std::uint32_t CustomDispatchReset = 0x09u;
    constexpr std::uint32_t OpcodeSetShReg = 0x76u;
    constexpr std::array<std::uint32_t, 3> StartRegs{0u, 0u, 0u};
    constexpr std::array<std::uint32_t, 6> ResourceAndMgmtRegs{0u, 0xffffffffu, 0xffffffffu, 0u, 0xffffffffu, 0xffffffffu};
    constexpr std::array<std::uint32_t, 5> RestartAndRsrc3Regs{0u, 0u, 0u, 0u, 0u};
    constexpr std::array<std::uint32_t, 1> TunnelRegs{0u};
    constexpr std::array<std::uint32_t, 16> UserDataRegs{};
    constexpr std::uint32_t TotalWords = 2u + (2u + StartRegs.size()) + (2u + ResourceAndMgmtRegs.size()) +
        (2u + RestartAndRsrc3Regs.size()) + (2u + TunnelRegs.size()) + (2u + UserDataRegs.size());

    Agc::Command::Reserve(buffer, TotalWords, __func__);
    auto* first = Agc::Command::Allocate(buffer, 2u, __func__);
    first[0] = Agc::Command::Header(OpcodeNop, 2u, CustomDispatchReset << 2u);
    first[1] = 0u;
    Agc::Command::WriteRegisterRange(buffer, OpcodeSetShReg, 0x0204u, StartRegs.data(), static_cast<std::uint32_t>(StartRegs.size()), __func__);
    Agc::Command::WriteRegisterRange(buffer, OpcodeSetShReg, 0x0215u, ResourceAndMgmtRegs.data(), static_cast<std::uint32_t>(ResourceAndMgmtRegs.size()), __func__);
    Agc::Command::WriteRegisterRange(buffer, OpcodeSetShReg, 0x0224u, RestartAndRsrc3Regs.data(), static_cast<std::uint32_t>(RestartAndRsrc3Regs.size()), __func__);
    Agc::Command::WriteRegisterRange(buffer, OpcodeSetShReg, 0x022au, TunnelRegs.data(), static_cast<std::uint32_t>(TunnelRegs.size()), __func__);
    Agc::Command::WriteRegisterRange(buffer, OpcodeSetShReg, 0x0240u, UserDataRegs.data(), static_cast<std::uint32_t>(UserDataRegs.size()), __func__);
    return first;
}

}
