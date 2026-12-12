#include "prx/libSceAudioOut/include/AudioOut.hpp"
#include "prx/libSceAudioOut/include/AudioOut2.hpp"
#include "prx/libSceAudioOut/include/InventoryExports.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static void Require(bool value, const char* message) {
    if (value) return;
    std::fprintf(stderr, "AudioOutSlice1 failure: %s\n", message);
    std::abort();
}

namespace {

constexpr int kErrInvalidPort = static_cast<int>(0x80260003);
constexpr int kErrInvalidPointer = static_cast<int>(0x80260004);
constexpr int kErrInvalidSize = static_cast<int>(0x80260006);
constexpr int kErrInvalidFormat = static_cast<int>(0x80260007);
constexpr int kErrInvalidSampleFreq = static_cast<int>(0x80260008);
constexpr int kErrInvalidConfParam = static_cast<int>(0x80260009);
constexpr int kErrInvalidPortType = static_cast<int>(0x8026000A);
constexpr int kErrInvalidParam = static_cast<int>(0x8026000C);
constexpr int kErrExMode = static_cast<int>(0x80260015);
constexpr int kErrAo2InvalidParam = static_cast<int>(0x80268001);
constexpr int kErrAo2NotInitialized = static_cast<int>(0x80268006);
constexpr int kErrAo2InvalidHandle = static_cast<int>(0x80260503);
constexpr int kErrAo2Control = static_cast<int>(0x80268009);
constexpr int kErrAo2InvalidPointer = static_cast<int>(0x8026800C);

void TestOpenExAndDeviceIdOpen() {
    Require(sceAudioOutOpenEx(0xFF, 0, 0, 0, 48000, 1) == kErrInvalidSize, "OpenEx rejects length 0");
    Require(sceAudioOutOpenEx(0xFF, 0, 0, 256, 0, 1) == kErrInvalidSampleFreq, "OpenEx rejects freq 0");
    Require(sceAudioOutOpenEx(0xFF, 0, 0, 256, 48000, 99) == kErrInvalidFormat, "OpenEx rejects invalid format");

    const int hEx = sceAudioOutOpenEx(0xFF, 0, 0, 256, 48000, 1);
    Require(hEx > 0, "OpenEx opens a valid stereo main port");
    AudioOutPortState state{};
    Require(sceAudioOutGetPortState(hEx, &state) == 0, "GetPortState succeeds on OpenEx handle");
    Require(state.channel == 2, "OpenEx stereo port reports 2 channels");
    Require(sceAudioOutClose(hEx) == 0, "Close succeeds on OpenEx handle");

    Require(sceAudioOutDeviceIdOpen(0, -1, 0, 256, 48000, 1) == kErrInvalidPortType, "DeviceIdOpen rejects negative type");
    Require(sceAudioOutDeviceIdOpen(0, 0, 0, 0, 48000, 1) == kErrInvalidSize, "DeviceIdOpen rejects length 0");
    Require(sceAudioOutDeviceIdOpen(0, 0, 0, 256, 0, 1) == kErrInvalidSampleFreq, "DeviceIdOpen rejects freq 0");
    Require(sceAudioOutDeviceIdOpen(0, 0, 0, 256, -48000, 1) == kErrInvalidSampleFreq, "DeviceIdOpen rejects negative freq");
    Require(sceAudioOutDeviceIdOpen(0, 0, 0, 256, 48000, 99) == kErrInvalidFormat, "DeviceIdOpen rejects invalid format");

    const int hDev = sceAudioOutDeviceIdOpen(0x12345678ULL, 0, 0, 256, 48000, 1);
    Require(hDev > 0, "DeviceIdOpen opens a valid port");
    Require(sceAudioOutClose(hDev) == 0, "Close succeeds on DeviceIdOpen handle");
}

void TestPtAndExPtAndTimestamps() {
    Require(sceAudioOutPtOpen(0xFF, -1, 0, 256, 48000, 1) == kErrInvalidPortType, "PtOpen rejects negative type");
    const int hPt = sceAudioOutPtOpen(0xFF, 0, 0, 256, 48000, 1);
    Require(hPt > 0, "PtOpen succeeds");

    std::vector<std::int16_t> silence(256 * 2, 0);
    Require(sceAudioOutOutput(hPt, silence.data()) >= 0, "Output succeeds on Pt port");

    std::uint64_t tsPt = 0;
    Require(sceAudioOutPtGetLastOutputTime(hPt, nullptr) == kErrInvalidPointer, "PtGetLastOutputTime rejects null");
    errno = 71;
    Require(sceAudioOutPtGetLastOutputTime(hPt, reinterpret_cast<std::uint64_t*>(0x10)) == kErrInvalidPointer, "PtGetLastOutputTime rejects unwritable ptr");
    Require(errno == 71, "PtGetLastOutputTime preserves errno");
    Require(sceAudioOutPtGetLastOutputTime(hPt, &tsPt) == 0, "PtGetLastOutputTime succeeds");
    Require(tsPt > 0, "PtGetLastOutputTime reports non-zero timestamp after output");
    Require(sceAudioOutPtClose(hPt) == 0, "PtClose succeeds");
    Require(sceAudioOutPtClose(hPt) == kErrInvalidPort, "PtClose rejects already-closed handle");

    Require(sceAudioOutExPtOpen(0xFF, 11) == kErrExMode, "ExPtOpen rejects invalid mode");
    const int hExPt = sceAudioOutExPtOpen(0xFF, 1);
    Require(hExPt > 0, "ExPtOpen succeeds for valid mode");
    Require(sceAudioOutOutput(hExPt, silence.data()) >= 0, "Output succeeds on ExPt port");

    std::uint64_t tsExPt = 0;
    Require(sceAudioOutExPtGetLastOutputTime(hExPt, &tsExPt) == 0, "ExPtGetLastOutputTime succeeds");
    Require(tsExPt > 0, "ExPtGetLastOutputTime reports non-zero timestamp");

    const int hEx = sceAudioOutExOpen(0xFF, 1);
    Require(hEx > 0, "ExOpen succeeds");
    Require(sceAudioOutOutput(hEx, silence.data()) >= 0, "Output succeeds on Ex port");
    std::uint64_t tsEx = 0;
    Require(sceAudioOutExGetLastOutputTime(hEx, &tsEx) == 0, "ExGetLastOutputTime succeeds on Ex port");
    Require(tsEx > 0, "ExGetLastOutputTime reports non-zero timestamp");
    Require(sceAudioOutExClose(hEx) == 0, "ExClose succeeds");

    const int hMain = sceAudioOutOpen(0xFF, 0, 0, 256, 48000, 1);
    Require(hMain > 0, "Open main port succeeds");
    Require(sceAudioOutExGetLastOutputTime(hMain, &tsEx) == kErrInvalidPort, "ExGetLastOutputTime rejects non-Ex port");
    Require(sceAudioOutExPtClose(hMain) == kErrInvalidPort, "ExPtClose rejects non-Ex port");
    Require(sceAudioOutSysGetLastOutputTime(hMain, &tsEx) == kErrInvalidPort, "SysGetLastOutputTime rejects non-Sys port");
    Require(sceAudioOutClose(hMain) == 0, "Close main port succeeds");

    Require(sceAudioOutExPtClose(hExPt) == 0, "ExPtClose succeeds");

    const int hSys = sceAudioOutSysOpen(0xFF, 5);
    Require(hSys > 0, "SysOpen succeeds for mode 5");
    std::vector<std::int16_t> matBuf(1024 * 8, 0);
    Require(sceAudioOutOutput(hSys, matBuf.data()) >= 0, "Output succeeds on Sys port");
    std::uint64_t tsSys = 0;
    Require(sceAudioOutSysGetLastOutputTime(hSys, nullptr) == kErrInvalidPointer, "SysGetLastOutputTime rejects null");
    errno = 73;
    Require(sceAudioOutSysGetLastOutputTime(hSys, reinterpret_cast<std::uint64_t*>(0x10)) == kErrInvalidPointer, "SysGetLastOutputTime rejects unwritable ptr");
    Require(errno == 73, "SysGetLastOutputTime preserves errno");
    Require(sceAudioOutSysGetLastOutputTime(hSys, &tsSys) == 0, "SysGetLastOutputTime succeeds");
    Require(tsSys > 0, "SysGetLastOutputTime reports non-zero timestamp");
    Require(sceAudioOutSysClose(hSys) == 0, "SysClose succeeds");
}

void TestExAndSysInfoAndModes() {
    Require(sceAudioOutExConfigureOutputMode(11) == kErrExMode, "ExConfigureOutputMode rejects mode 11");
    Require(sceAudioOutExConfigureOutputMode(6) == kErrExMode, "ExConfigureOutputMode rejects unsupported mode 6");
    Require(sceAudioOutExConfigureOutputMode(2) == 0, "ExConfigureOutputMode accepts mode 2");

    AudioOutExOutputInfo exOut{};
    Require(sceAudioOutExGetOutputInfo(1, &exOut, sizeof(exOut)) == kErrAo2Control, "ExGetOutputInfo rejects control != 0");
    Require(sceAudioOutExGetOutputInfo(0, nullptr, sizeof(exOut)) == kErrInvalidPointer, "ExGetOutputInfo rejects null");
    Require(sceAudioOutExGetOutputInfo(0, &exOut, 0) == kErrInvalidSize, "ExGetOutputInfo rejects size 0");
    errno = 74;
    Require(sceAudioOutExGetOutputInfo(0, reinterpret_cast<void*>(0x10), sizeof(exOut)) == kErrInvalidPointer, "ExGetOutputInfo rejects unwritable ptr");
    Require(errno == 74, "ExGetOutputInfo preserves errno");
    Require(sceAudioOutExGetOutputInfo(0, &exOut, sizeof(exOut)) == 0, "ExGetOutputInfo succeeds");
    Require(exOut.activeMode == 2, "ExGetOutputInfo reflects configured mode");

    Require(sceAudioOutExConfigureOutput(0, 0, 9, 2, 0) == 0, "ExConfigureOutput sets mode 9 target 2");
    Require(sceAudioOutExGetOutputInfo(0, &exOut, sizeof(exOut)) == 0, "ExGetOutputInfo reflects ExConfigureOutput");
    Require(exOut.activeMode == 9 && exOut.activeTarget == 2, "ExGetOutputInfo matches ExConfigureOutput mode and target");
    Require(sceAudioOutExConfigureOutputMode(0xFF) == 0, "ExConfigureOutputMode resets to 0xFF");

    AudioOutExSystemInfo exSys{};
    Require(sceAudioOutExGetSystemInfo(nullptr, sizeof(exSys)) == kErrInvalidPointer, "ExGetSystemInfo rejects null");
    Require(sceAudioOutExGetSystemInfo(&exSys, 0) == kErrInvalidSize, "ExGetSystemInfo rejects size 0");
    errno = 75;
    Require(sceAudioOutExGetSystemInfo(reinterpret_cast<void*>(0x10), sizeof(exSys)) == kErrInvalidPointer, "ExGetSystemInfo rejects unwritable ptr");
    Require(errno == 75, "ExGetSystemInfo preserves errno");
    Require(sceAudioOutExGetSystemInfo(&exSys, sizeof(exSys)) == 0, "ExGetSystemInfo succeeds");
    Require(exSys.supportedModesMask == 0x61Fu, "ExGetSystemInfo reports supported mode mask 0x61F");

    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(nullptr, 0) == kErrInvalidPointer, "ExSystemInfoIsSupported rejects null");
    errno = 76;
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(reinterpret_cast<const void*>(0x10), 0) == kErrInvalidPointer, "ExSystemInfoIsSupported rejects unreadable ptr");
    Require(errno == 76, "ExSystemInfoIsSupported preserves errno");
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(&exSys, 0) == 1, "Mode 0 is supported");
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(&exSys, 9) == 1, "Mode 9 is supported");
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(&exSys, 10) == 1, "Mode 10 is supported");
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(&exSys, 5) == 0, "Mode 5 is not supported in Ex mask");
    Require(sceAudioOutExSystemInfoIsSupportedAudioOutExMode(&exSys, 32) == 0, "Mode 32 is not supported");

    Require(sceAudioOutSysConfigureOutputMode(0) == kErrExMode, "SysConfigureOutputMode rejects unsupported mode 0");
    Require(sceAudioOutSysConfigureOutputMode(5) == 0, "SysConfigureOutputMode accepts mode 5");

    AudioOutSysOutputInfo sysOut{};
    Require(sceAudioOutSysGetOutputInfo(0, &sysOut, sizeof(sysOut)) == kErrInvalidParam, "SysGetOutputInfo rejects invalid type 0");
    Require(sceAudioOutSysGetOutputInfo(1, nullptr, sizeof(sysOut)) == kErrInvalidPointer, "SysGetOutputInfo rejects null");
    Require(sceAudioOutSysGetOutputInfo(1, &sysOut, 0) == kErrInvalidSize, "SysGetOutputInfo rejects size 0");
    errno = 77;
    Require(sceAudioOutSysGetOutputInfo(1, reinterpret_cast<void*>(0x10), sizeof(sysOut)) == kErrInvalidPointer, "SysGetOutputInfo rejects unwritable ptr");
    Require(errno == 77, "SysGetOutputInfo preserves errno");
    Require(sceAudioOutSysGetOutputInfo(1, &sysOut, sizeof(sysOut)) == 0, "SysGetOutputInfo succeeds");
    Require(sysOut.activeMode == 5, "SysGetOutputInfo reflects configured mode 5");
    Require(sceAudioOutSysConfigureOutputMode(0xFF) == 0, "SysConfigureOutputMode resets to 0xFF");

    AudioOutSysSystemInfo sysInfo{};
    Require(sceAudioOutSysGetSystemInfo(nullptr, sizeof(sysInfo)) == kErrInvalidPointer, "SysGetSystemInfo rejects null");
    Require(sceAudioOutSysGetSystemInfo(&sysInfo, 0) == kErrInvalidSize, "SysGetSystemInfo rejects size 0");
    Require(sceAudioOutSysGetSystemInfo(&sysInfo, sizeof(sysInfo)) == 0, "SysGetSystemInfo succeeds");
    Require(sysInfo.supportedModesMask == (1u << 5), "SysGetSystemInfo reports TrueHD MAT mode 5");

    std::uint8_t monBuf[384]{};
    std::memset(monBuf, 0xA5, sizeof(monBuf));
    Require(sceAudioOutSysGetMonitorInfo(0, monBuf, sizeof(monBuf)) == kErrInvalidParam, "SysGetMonitorInfo rejects invalid type");
    Require(sceAudioOutSysGetMonitorInfo(1, nullptr, sizeof(monBuf)) == kErrInvalidPointer, "SysGetMonitorInfo rejects null");
    Require(sceAudioOutSysGetMonitorInfo(1, monBuf, 32) == kErrInvalidSize, "SysGetMonitorInfo rejects wrong size");
    errno = 78;
    Require(sceAudioOutSysGetMonitorInfo(1, reinterpret_cast<void*>(0x10), sizeof(monBuf)) == kErrInvalidPointer, "SysGetMonitorInfo rejects unwritable ptr");
    Require(errno == 78, "SysGetMonitorInfo preserves errno");
    Require(sceAudioOutSysGetMonitorInfo(1, monBuf, sizeof(monBuf)) == 0, "SysGetMonitorInfo succeeds");
    Require(monBuf[0] == 0 && monBuf[383] == 0, "SysGetMonitorInfo zeroes monitor buffer");

    AudioOutSysHdmiMonitorInfo monInfo{};
    monInfo.supportedModesMask = 0x61Fu;
    Require(sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode(nullptr, 0) == kErrInvalidPointer, "SysHdmiMonitorInfoIsSupported rejects null");
    errno = 79;
    Require(sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode(reinterpret_cast<const void*>(0x10), 0) == kErrInvalidPointer, "SysHdmiMonitorInfoIsSupported rejects unreadable ptr");
    Require(errno == 79, "SysHdmiMonitorInfoIsSupported preserves errno");
    Require(sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode(&monInfo, 0) == 1, "SysHdmiMonitorInfo supports mode 0");
    Require(sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode(&monInfo, 10) == 1, "SysHdmiMonitorInfo supports mode 10");
    Require(sceAudioOutSysHdmiMonitorInfoIsSupportedAudioOutMode(&monInfo, 5) == 0, "SysHdmiMonitorInfo rejects mode 5");
}

void TestVolumeMuteStatusAndPid() {
    const int hMain = sceAudioOutOpen(0xFF, 0, 0, 256, 48000, 1);
    Require(hMain > 0, "Open main port succeeds");
    const int hPad = sceAudioOutOpen(0xFF, 4, 0, 256, 48000, 0);
    Require(hPad > 0, "Open pad speaker port succeeds");

    Require(sceAudioOutSetPadSpkVolume(hMain, 64) == kErrInvalidPortType, "SetPadSpkVolume rejects non-pad-speaker port");
    Require(sceAudioOutSetPadSpkVolume(hPad, -1) == kErrInvalidConfParam, "SetPadSpkVolume rejects negative volume");
    Require(sceAudioOutSetPadSpkVolume(hPad, 128) == kErrInvalidConfParam, "SetPadSpkVolume rejects volume > 127");
    Require(sceAudioOutSetPadSpkVolume(hPad, 64) == 0, "SetPadSpkVolume accepts 64");

    AudioOutPortState padState{};
    Require(sceAudioOutGetPortState(hPad, &padState) == 0, "GetPortState succeeds on pad port");
    Require(padState.volume == 64, "GetPortState reflects pad speaker volume");

    Require(sceAudioOutSetAllMute(2) == kErrInvalidParam, "SetAllMute rejects value > 1");
    Require(sceAudioOutSetAllMute(1) == 0, "SetAllMute enables mute");
    Require(sceAudioOutSetAllMute(0) == 0, "SetAllMute disables mute");

    Require(sceAudioOutSetVolumeDown(-1) == kErrInvalidParam, "SetVolumeDown rejects negative");
    Require(sceAudioOutSetVolumeDown(2) == kErrInvalidParam, "SetVolumeDown rejects > 1");
    Require(sceAudioOutSetVolumeDown(1) == 0, "SetVolumeDown accepts 1");
    Require(sceAudioOutSetVolumeDown(0) == 0, "SetVolumeDown resets to 0");

    std::vector<std::int16_t> mainBuf(256 * 2, 0);
    Require(sceAudioOutOutput(hMain, mainBuf.data()) >= 0, "Output succeeds on main port");
    AudioOutHandleStatusInfo statusInfo{};
    Require(sceAudioOutGetHandleStatusInfo(hMain, nullptr) == kErrInvalidPointer, "GetHandleStatusInfo rejects null");
    errno = 80;
    Require(sceAudioOutGetHandleStatusInfo(hMain, reinterpret_cast<AudioOutHandleStatusInfo*>(0x10)) == kErrInvalidPointer, "GetHandleStatusInfo rejects unwritable ptr");
    Require(errno == 80, "GetHandleStatusInfo preserves errno");
    Require(sceAudioOutGetHandleStatusInfo(hMain, &statusInfo) == 0, "GetHandleStatusInfo succeeds");
    Require(statusInfo.handle == hMain && statusInfo.active == 1 && statusInfo.channels == 2 && statusInfo.type == 0, "GetHandleStatusInfo reports active stereo main port");
    Require(sceAudioOutGetHandleStatusInfo(-1, &statusInfo) == kErrInvalidPort, "GetHandleStatusInfo rejects invalid handle");

    Require(sceAudioOutGetSimulatedBusUsableStatusByBusType(0) == 1, "Main bus type 0 is usable");
    Require(sceAudioOutGetSimulatedBusUsableStatusByBusType(4) == 1, "Pad speaker bus type 4 is usable");
    Require(sceAudioOutGetSimulatedBusUsableStatusByBusType(10) == 1, "Vibration bus type 10 is usable");
    Require(sceAudioOutGetSimulatedBusUsableStatusByBusType(99) == kErrInvalidPortType, "Unknown bus type is rejected");

    Require(sceAudioOutAttachToApplicationByPid(-1) == kErrInvalidParam, "AttachToApplicationByPid rejects negative pid");
    Require(sceAudioOutDetachFromApplicationByPid(-1) == kErrInvalidParam, "DetachFromApplicationByPid rejects negative pid");
    int focusPid = -1;
    Require(sceAudioOutGetFocusEnablePid(nullptr) == kErrInvalidPointer, "GetFocusEnablePid rejects null");
    errno = 81;
    Require(sceAudioOutGetFocusEnablePid(reinterpret_cast<int*>(0x10)) == kErrInvalidPointer, "GetFocusEnablePid rejects unwritable ptr");
    Require(errno == 81, "GetFocusEnablePid preserves errno");
    Require(sceAudioOutGetFocusEnablePid(&focusPid) == 0, "GetFocusEnablePid succeeds initially");
    Require(focusPid == 0, "Initial focus pid is 0");
    Require(sceAudioOutAttachToApplicationByPid(4242) == 0, "AttachToApplicationByPid succeeds");
    Require(sceAudioOutGetFocusEnablePid(&focusPid) == 0 && focusPid == 4242, "GetFocusEnablePid returns attached pid");
    Require(sceAudioOutDetachFromApplicationByPid(9999) == 0, "Detach of non-matching pid succeeds without clearing");
    Require(sceAudioOutGetFocusEnablePid(&focusPid) == 0 && focusPid == 4242, "Focus pid stays 4242");
    Require(sceAudioOutDetachFromApplicationByPid(4242) == 0, "Detach of matching pid succeeds");
    Require(sceAudioOutGetFocusEnablePid(&focusPid) == 0 && focusPid == 0, "Focus pid returns to 0");

    Require(sceAudioOutClose(hPad) == 0, "Close pad port succeeds");
    Require(sceAudioOutClose(hMain) == 0, "Close main port succeeds");
}

void TestAudioOut2BeforeInit() {
    AudioOut2SystemDebugStateParam dbgParam{};
    std::uint32_t loudnessOut[2] = {0, 0};
    dbgParam.debug_state_id = 1;
    dbgParam.param = loudnessOut;
    dbgParam.param_size = sizeof(loudnessOut);
    Require(sceAudioOut2GetSystemDebugState(&dbgParam) == kErrAo2NotInitialized, "GetSystemDebugState requires AudioOut2 init");
}

void TestAudioOut2Slice1() {
    AudioOut2SystemDebugStateParam dbgParam{};
    std::uint32_t loudnessOut[2] = {0, 0};
    dbgParam.debug_state_id = 1;
    dbgParam.param = loudnessOut;
    dbgParam.param_size = sizeof(loudnessOut);

    Require(sceAudioOut2LoInit() == 0, "AudioOut2LoInit succeeds");

    std::uint32_t loudnessIn[2] = {0x11223344u, 0x55667788u};
    AudioOut2SystemDebugStateParam setParam{1, 0, loudnessIn, sizeof(loudnessIn)};
    Require(sceAudioOut2SetSystemDebugState(&setParam) == 0, "SetSystemDebugState stores loudness payload");

    Require(sceAudioOut2GetSystemDebugState(nullptr) == kErrAo2InvalidPointer, "GetSystemDebugState rejects null");
    AudioOut2SystemDebugStateParam badInner{1, 0, nullptr, 8};
    Require(sceAudioOut2GetSystemDebugState(&badInner) == kErrAo2InvalidPointer, "GetSystemDebugState rejects null inner ptr");
    AudioOut2SystemDebugStateParam badSize{1, 0, loudnessOut, 4};
    Require(sceAudioOut2GetSystemDebugState(&badSize) == kErrAo2InvalidParam, "GetSystemDebugState rejects wrong size");
    AudioOut2SystemDebugStateParam badId{2, 0, loudnessOut, 8};
    Require(sceAudioOut2GetSystemDebugState(&badId) == kErrAo2InvalidParam, "GetSystemDebugState rejects unknown id");
    AudioOut2SystemDebugStateParam badGuest{1, 0, reinterpret_cast<void*>(0x10), 8};
    errno = 82;
    Require(sceAudioOut2GetSystemDebugState(&badGuest) == kErrAo2InvalidPointer, "GetSystemDebugState rejects unwritable guest ptr");
    Require(errno == 82, "GetSystemDebugState preserves errno");

    Require(sceAudioOut2GetSystemDebugState(&dbgParam) == 0, "GetSystemDebugState reads stored loudness");
    Require(loudnessOut[0] == 0x11223344u && loudnessOut[1] == 0x55667788u, "GetSystemDebugState round-trips payload");

    AudioOut2UserHandle mainUser = 0;
    Require(sceAudioOut2GetMainUserHandle(nullptr) == kErrAo2InvalidParam, "GetMainUserHandle rejects null");
    errno = 83;
    Require(sceAudioOut2GetMainUserHandle(reinterpret_cast<AudioOut2UserHandle*>(0x10)) == kErrAo2InvalidParam, "GetMainUserHandle rejects unwritable ptr");
    Require(errno == 83, "GetMainUserHandle preserves errno");
    Require(sceAudioOut2GetMainUserHandle(&mainUser) == 0 && mainUser != 0, "GetMainUserHandle creates/returns main user");
    AudioOut2UserHandle mainUserAgain = 0;
    Require(sceAudioOut2GetMainUserHandle(&mainUserAgain) == 0 && mainUserAgain == mainUser, "GetMainUserHandle returns same handle");
    Require(sceAudioOut2UserDestroy(mainUser) == 0, "UserDestroy destroys main user");
    AudioOut2UserHandle mainUserReacquired = 0;
    Require(sceAudioOut2GetMainUserHandle(&mainUserReacquired) == 0 && mainUserReacquired != 0 && mainUserReacquired != mainUser, "GetMainUserHandle reacquires after destroy");

    AudioOut2ContextHandle loHandle = 0;
    Require(sceAudioOut2GetLoContextHandle(nullptr) == kErrAo2InvalidParam, "GetLoContextHandle rejects null");
    Require(sceAudioOut2GetLoContextHandle(&loHandle) == kErrAo2InvalidHandle, "GetLoContextHandle fails when no Lo context exists");

    AudioOut2ContextParam ctxParam{};
    Require(sceAudioOut2ContextResetParam(&ctxParam) == 0, "ContextResetParam succeeds");
    ctxParam.max_ports = 4;
    ctxParam.num_grains = 256;
    ctxParam.queue_depth = 2;

    std::size_t memSize = 0;
    Require(sceAudioOut2LoContextQueryMemory(&ctxParam, &memSize) == 0 && memSize > 0, "LoContextQueryMemory succeeds");
    std::vector<std::uint8_t> ctxBuf(memSize, 0);
    AudioOut2ContextHandle loCtx = 0;
    Require(sceAudioOut2LoContextCreate(&ctxParam, ctxBuf.data(), ctxBuf.size(), &loCtx) == 0 && loCtx != 0, "LoContextCreate succeeds");

    errno = 84;
    Require(sceAudioOut2GetLoContextHandle(reinterpret_cast<AudioOut2ContextHandle*>(0x10)) == kErrAo2InvalidParam, "GetLoContextHandle rejects unwritable ptr");
    Require(errno == 84, "GetLoContextHandle preserves errno");
    Require(sceAudioOut2GetLoContextHandle(&loHandle) == 0 && loHandle == loCtx, "GetLoContextHandle returns active Lo context");

    AudioOut2ContextParam readCtxParam{};
    Require(sceAudioOut2GetLoContextParam(loCtx, nullptr) == kErrAo2InvalidParam, "GetLoContextParam rejects null");
    Require(sceAudioOut2GetLoContextParam(0x1234, &readCtxParam) == kErrAo2InvalidHandle, "GetLoContextParam rejects unknown handle");
    errno = 85;
    Require(sceAudioOut2GetLoContextParam(loCtx, reinterpret_cast<AudioOut2ContextParam*>(0x10)) == kErrAo2InvalidParam, "GetLoContextParam rejects unwritable ptr");
    Require(errno == 85, "GetLoContextParam preserves errno");
    Require(sceAudioOut2GetLoContextParam(loCtx, &readCtxParam) == 0, "GetLoContextParam succeeds");
    Require(readCtxParam.max_ports == 4 && readCtxParam.num_grains == 256 && readCtxParam.queue_depth == 2, "GetLoContextParam returns stored params");

    AudioOut2PortParam portParam{};
    portParam.user_handle = mainUserReacquired;
    portParam.port_type = 0;
    portParam.data_format = 0x201;
    portParam.sampling_freq = 48000;
    portParam.flags = 0;
    AudioOut2PortHandle loPort = 0;
    Require(sceAudioOut2LoPortCreate(loCtx, &portParam, &loPort) == 0 && loPort != 0, "LoPortCreate succeeds");

    AudioOut2PortParam readPortParam{};
    Require(sceAudioOut2LoPortGetParam(loPort, nullptr) == kErrAo2InvalidParam, "LoPortGetParam rejects null");
    Require(sceAudioOut2LoPortGetParam(0x1234, &readPortParam) == kErrAo2InvalidHandle, "LoPortGetParam rejects unknown handle");
    errno = 86;
    Require(sceAudioOut2LoPortGetParam(loPort, reinterpret_cast<AudioOut2PortParam*>(0x10)) == kErrAo2InvalidParam, "LoPortGetParam rejects unwritable ptr");
    Require(errno == 86, "LoPortGetParam preserves errno");
    Require(sceAudioOut2LoPortGetParam(loPort, &readPortParam) == 0, "LoPortGetParam succeeds");
    Require(readPortParam.user_handle == mainUserReacquired && readPortParam.data_format == 0x201 && readPortParam.sampling_freq == 48000, "LoPortGetParam returns stored params");

    Require(sceAudioOut2PortRegister(0x1234) == kErrAo2InvalidHandle, "PortRegister rejects unknown port");
    Require(sceAudioOut2PortUnregister(0x1234) == kErrAo2InvalidHandle, "PortUnregister rejects unknown port");
    Require(sceAudioOut2PortUnregister(loPort) == kErrAo2NotInitialized, "PortUnregister rejects unregistered port");
    Require(sceAudioOut2PortRegister(loPort) == 0, "PortRegister succeeds");
    Require(sceAudioOut2PortRegister(loPort) == static_cast<int>(0x80268004), "PortRegister rejects already-registered port");
    Require(sceAudioOut2PortUnregister(loPort) == 0, "PortUnregister succeeds");

    AudioOut2DebugMemoryInfo memInfo{};
    Require(sceAudioOut2GetDebugMemoryInfo(nullptr) == kErrAo2InvalidPointer, "GetDebugMemoryInfo rejects null");
    errno = 87;
    Require(sceAudioOut2GetDebugMemoryInfo(reinterpret_cast<AudioOut2DebugMemoryInfo*>(0x10)) == kErrAo2InvalidPointer, "GetDebugMemoryInfo rejects unwritable ptr");
    Require(errno == 87, "GetDebugMemoryInfo preserves errno");
    Require(sceAudioOut2GetDebugMemoryInfo(&memInfo) == 0, "GetDebugMemoryInfo succeeds");
    Require(memInfo.totalContextMemoryBytes >= memSize, "GetDebugMemoryInfo reports context buffer bytes");
    Require(memInfo.liveContexts >= 1 && memInfo.livePorts >= 1, "GetDebugMemoryInfo reports live context and port counts");

    Require(sceAudioOut2LoPortDestroy(loPort) == 0, "LoPortDestroy succeeds");
    Require(sceAudioOut2LoContextDestroy(loCtx) == 0, "LoContextDestroy succeeds");
    Require(sceAudioOut2GetLoContextHandle(&loHandle) == kErrAo2InvalidHandle, "GetLoContextHandle fails after Lo context destroy");
    Require(sceAudioOut2UserDestroy(mainUserReacquired) == 0, "UserDestroy succeeds");
}

}

int main() {
    TestAudioOut2BeforeInit();
    Require(sceAudioOut2Initialize() == 0, "sceAudioOut2Initialize succeeds");
    Require(sceAudioOutInit() == 0, "sceAudioOutInit succeeds");
    TestOpenExAndDeviceIdOpen();
    TestPtAndExPtAndTimestamps();
    TestExAndSysInfoAndModes();
    TestVolumeMuteStatusAndPid();
    TestAudioOut2Slice1();
    return 0;
}
