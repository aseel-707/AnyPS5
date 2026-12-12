#include "prx/libSceHmd/Hmd.hpp"
#include "prx/libSceHmd/include/Api.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "HMD Slice 1: %s\n", message);
        std::abort();
    }
}

template <typename T>
T* InvalidGuestPointer() {
    return reinterpret_cast<T*>(static_cast<std::uintptr_t>(0x10));
}

void CheckByteSettingPair(int (APS5_VABI *getter)(std::uint8_t*), int (APS5_VABI *setter)(std::uint8_t), std::uint8_t expectedDefault, std::uint8_t firstValue, std::uint8_t secondValue, const char* label) {
    std::uint8_t value = 0xee;
    Require(getter(&value) == 0, label);
    Require(value == expectedDefault, label);

    Require(getter(nullptr) == Hmd::ParameterNull, label);
    errno = 43;
    Require(getter(InvalidGuestPointer<std::uint8_t>()) == Hmd::ParameterNull, label);
    Require(errno == 43, label);

    Require(setter(firstValue) == 0, label);
    errno = 51;
    Require(getter(&value) == 0, label);
    Require(errno == 51, label);
    Require(value == firstValue, label);

    Require(setter(secondValue) == 0, label);
    Require(getter(&value) == 0, label);
    Require(value == secondValue, label);
}

void CheckConfigurationState() {
    CheckByteSettingPair(sceHmdInternalGetVirtualDisplaySize, sceHmdInternalSetVirtualDisplaySize, 1, 0, 2, "virtual display size");
    Require(sceHmdInternalSetVirtualDisplaySize(3) == Hmd::ParameterInvalid, "virtual display size > 2 accepted");
    Require(sceHmdInternalSetVirtualDisplaySize(255) == Hmd::ParameterInvalid, "virtual display size 255 accepted");
    std::uint8_t size = 0;
    Require(sceHmdInternalGetVirtualDisplaySize(&size) == 0 && size == 2, "failed virtual display size mutated state");

    CheckByteSettingPair(sceHmdInternalGetVirtualDisplayDepth, sceHmdInternalSetVirtualDisplayDepth, 0, 4, 200, "virtual display depth");
    CheckByteSettingPair(sceHmdInternalGetVirtualDisplayHeight, sceHmdInternalSetVirtualDisplayHeight, 0, 12, 240, "virtual display height");
    CheckByteSettingPair(sceHmdInternalGetBrightness, sceHmdInternalSetBrightness, 31, 0, 16, "brightness");
    CheckByteSettingPair(sceHmdInternalGetIpdSettingEnableForSystemService, sceHmdInternalSetIpdSettingEnableForSystemService, 0, 1, 0, "ipd setting enable");
    Require(sceHmdInternalSetIpdSettingEnableForSystemService(2) == Hmd::ParameterInvalid, "ipd setting enable > 1 accepted");
    std::uint8_t ipdEnabled = 1;
    Require(sceHmdInternalGetIpdSettingEnableForSystemService(&ipdEnabled) == 0 && ipdEnabled == 0, "failed ipd enable mutated state");

    CheckByteSettingPair(sceHmdInternalGetDebugMode, sceHmdInternalSetDebugMode, 0, 1, 3, "debug mode");
    CheckByteSettingPair(sceHmdInternalGetDebugTextMode, sceHmdInternalSetDebugTextMode, 0, 2, 0, "debug text mode");
    CheckByteSettingPair(sceHmdInternalGetDebugSocialScreenMode, sceHmdInternalSetDebugSocialScreenMode, 0, 1, 4, "debug social screen mode");
    CheckByteSettingPair(sceHmdInternalGetDemoMode, sceHmdInternalSetDemoMode, 0, 1, 2, "demo mode");

    HmdEyeDistances ipd{99, 99};
    Require(sceHmdInternalGetIPD(&ipd) == 0, "initial get IPD failed");
    Require(ipd.left == 0 && ipd.right == 0, "initial IPD was not zero");
    Require(sceHmdInternalGetIPD(nullptr) == Hmd::ParameterNull, "null get IPD accepted");
    errno = 61;
    Require(sceHmdInternalGetIPD(InvalidGuestPointer<HmdEyeDistances>()) == Hmd::ParameterNull, "unwritable get IPD accepted");
    Require(errno == 61, "unwritable get IPD changed errno");

    Require(sceHmdInternalSetIPD(-1, HmdEyeDistances{31000, 32000}) == Hmd::ParameterInvalid, "negative IPD mode accepted");
    Require(sceHmdInternalGetIPD(&ipd) == 0 && ipd.left == 0 && ipd.right == 0, "failed set IPD mutated state");

    Require(sceHmdInternalSetIPD(0, HmdEyeDistances{31500, 31800}) == 0, "set IPD failed");
    errno = 67;
    Require(sceHmdInternalGetIPD(&ipd) == 0, "get IPD after set failed");
    Require(errno == 67, "get IPD changed errno on success");
    Require(ipd.left == 31500 && ipd.right == 31800, "IPD round-trip mismatch");
}

void CheckSessionAndMinColorSettings() {
    const float nanValue = std::numeric_limits<float>::quiet_NaN();
    const float infValue = std::numeric_limits<float>::infinity();

    Require(sceHmdSetVr2dEnable(1) == Hmd::NotInitialized, "vr2d enable succeeded before initialize");
    Require(sceHmdDistortionSetOutputMinColor(0.1f, 0.2f, 0.3f) == Hmd::NotInitialized, "distortion min color succeeded before initialize");

    Require(sceHmdReprojectionSetOutputMinColor(-0.01f, 0.0f, 0.0f) == Hmd::ParameterInvalid, "reprojection min color accepted negative red");
    Require(sceHmdReprojectionSetOutputMinColor(0.0f, 1.01f, 0.0f) == Hmd::ParameterInvalid, "reprojection min color accepted green > 1");
    Require(sceHmdReprojectionSetOutputMinColor(0.0f, 0.0f, nanValue) == Hmd::ParameterInvalid, "reprojection min color accepted NaN blue");
    Require(sceHmdReprojectionSetOutputMinColor(infValue, 0.0f, 0.0f) == Hmd::ParameterInvalid, "reprojection min color accepted +Inf");
    Require(sceHmdReprojectionSetOutputMinColor(0.0f, -infValue, 0.0f) == Hmd::ParameterInvalid, "reprojection min color accepted -Inf");
    Require(sceHmdReprojectionSetOutputMinColor(0.0f, 0.5f, 1.0f) == Hmd::NotInitialized, "reprojection min color did not report NotInitialized");

    Hmd::InitializeParam param{};
    Require(sceHmdInitialize(&param) == 0, "initialize failed");

    Require(sceHmdSetVr2dEnable(-1) == Hmd::ParameterInvalid, "vr2d enable accepted -1");
    Require(sceHmdSetVr2dEnable(2) == Hmd::ParameterInvalid, "vr2d enable accepted 2");
    Require(sceHmdSetVr2dEnable(1) == 0, "vr2d enable(1) failed");
    Require(sceHmdSetVr2dEnable(0) == 0, "vr2d enable(0) failed");

    Require(sceHmdDistortionSetOutputMinColor(-0.1f, 0.5f, 0.5f) == Hmd::ParameterInvalid, "distortion min color accepted negative red");
    Require(sceHmdDistortionSetOutputMinColor(0.5f, 1.5f, 0.5f) == Hmd::ParameterInvalid, "distortion min color accepted green > 1");
    Require(sceHmdDistortionSetOutputMinColor(0.5f, 0.5f, nanValue) == Hmd::ParameterInvalid, "distortion min color accepted NaN blue");
    Require(sceHmdDistortionSetOutputMinColor(infValue, 0.0f, 0.0f) == Hmd::ParameterInvalid, "distortion min color accepted +Inf");
    Require(sceHmdDistortionSetOutputMinColor(0.0f, 0.5f, 1.0f) == 0, "distortion min color failed for valid values");
    Require(sceHmdReprojectionSetOutputMinColor(0.0f, 0.5f, 1.0f) == Hmd::NotInitialized, "reprojection min color succeeded without reprojection init");

    Require(sceHmdTerminate() == 0, "terminate failed");
    Require(sceHmdSetVr2dEnable(1) == Hmd::NotInitialized, "vr2d enable succeeded after terminate");
    Require(sceHmdDistortionSetOutputMinColor(0.0f, 0.0f, 0.0f) == Hmd::NotInitialized, "distortion min color succeeded after terminate");
}

void CheckHandleGatedInternalExports(std::int32_t expected) {
    HmdEyeOffset left{1.0f, 2.0f, 3.0f};
    HmdEyeOffset right{4.0f, 5.0f, 6.0f};
    const HmdEyeOffset savedLeft = left;
    const HmdEyeOffset savedRight = right;
    std::array<unsigned char, 64> devInfo{};
    std::array<unsigned char, 64> report{};
    std::memset(devInfo.data(), 0x5a, devInfo.size());
    std::memset(report.data(), 0x5a, report.size());
    std::uint32_t ledMaskOut = 0xdeadbeefu;
    HmdLedData ledData{};
    std::memset(ledData.values, 0x5a, sizeof(ledData.values));
    const std::uint8_t brightness = 128;

    for (const auto handle : {0, -1, 1, 0x0f000000}) {
        Require(sceHmdInternalGetEyeStatus(handle, nullptr, &right) == Hmd::ParameterNull, "eye status null left");
        Require(sceHmdInternalGetEyeStatus(handle, &left, nullptr) == Hmd::ParameterNull, "eye status null right");
        Require(sceHmdInternalGetEyeStatus(handle, &left, &right) == expected, "eye status handle gate");

        Require(sceHmdInternalGetDeviceInformationByHandle(handle, nullptr) == Hmd::ParameterNull, "internal dev info null");
        Require(sceHmdInternalGetDeviceInformationByHandle(handle, reinterpret_cast<HmdDeviceInformation*>(devInfo.data())) == expected, "internal dev info handle gate");

        Require(sceHmdInternalGetStatusReport(handle, nullptr) == Hmd::ParameterNull, "status report null");
        Require(sceHmdInternalGetStatusReport(handle, reinterpret_cast<HmdStatusReport*>(report.data())) == expected, "status report handle gate");

        Require(sceHmdInternalBindDeviceWithUserId(handle, -1) == Hmd::ParameterInvalid, "bind device invalid user -1");
        Require(sceHmdInternalBindDeviceWithUserId(handle, 0xff) == Hmd::ParameterInvalid, "bind device invalid user 0xff");
        Require(sceHmdInternalBindDeviceWithUserId(handle, 1) == expected, "bind device handle gate");

        Require(sceHmdInternalSetLedOn(handle, 0x1ff) == expected, "set led on handle gate");
        Require(sceHmdInternalSetM2LedOn(handle, 0x1ff, 128) == expected, "set m2 led on handle gate");

        Require(sceHmdInternalSetM2LedBrightness(handle, 0x1ff, nullptr) == Hmd::ParameterNull, "set m2 led brightness null");
        Require(sceHmdInternalSetM2LedBrightness(handle, 0x1ff, &brightness) == expected, "set m2 led brightness handle gate");

        Require(sceHmdInternalGetDefaultLedData(handle, nullptr, &ledData) == Hmd::ParameterNull, "get default led data null mask");
        Require(sceHmdInternalGetDefaultLedData(handle, &ledMaskOut, nullptr) == Hmd::ParameterNull, "get default led data null data");
        Require(sceHmdInternalGetDefaultLedData(handle, &ledMaskOut, &ledData) == expected, "get default led data handle gate");

        Require(sceHmdInternalSetDefaultLedData(handle, 0x1ff, nullptr) == Hmd::ParameterNull, "set default led data null");
        Require(sceHmdInternalSetDefaultLedData(handle, 0x1ff, &ledData) == expected, "set default led data handle gate");
    }

    Require(std::memcmp(&left, &savedLeft, sizeof(left)) == 0, "refused eye status modified left");
    Require(std::memcmp(&right, &savedRight, sizeof(right)) == 0, "refused eye status modified right");
    Require(ledMaskOut == 0xdeadbeefu, "refused get default led data modified mask");
    for (const auto byte : devInfo) Require(byte == 0x5a, "refused internal dev info modified buffer");
    for (const auto byte : report) Require(byte == 0x5a, "refused status report modified buffer");
    for (const auto byte : ledData.values) Require(byte == 0x5a, "refused get default led data modified buffer");
}

void Check3dAudioSendData() {
    std::array<std::uint8_t, 32> payload{};
    Require(sceHmdInternal3dAudioSendData(1, payload.data(), static_cast<std::int32_t>(payload.size())) == Hmd::ParameterInvalid, "3d audio send accepted port 1");
    Require(sceHmdInternal3dAudioSendData(-1, payload.data(), static_cast<std::int32_t>(payload.size())) == Hmd::ParameterInvalid, "3d audio send accepted port -1");
    Require(sceHmdInternal3dAudioSendData(0, nullptr, static_cast<std::int32_t>(payload.size())) == Hmd::ParameterNull, "3d audio send accepted null buffer");
    Require(sceHmdInternal3dAudioSendData(0, payload.data(), 0) == Hmd::ParameterInvalid, "3d audio send accepted size 0");
    Require(sceHmdInternal3dAudioSendData(0, payload.data(), -4) == Hmd::ParameterInvalid, "3d audio send accepted negative size");

    errno = 73;
    Require(sceHmdInternal3dAudioSendData(0, InvalidGuestPointer<const void>(), 16) == Hmd::ParameterNull, "3d audio send accepted unreadable buffer");
    Require(errno == 73, "3d audio send changed errno on unreadable buffer");

    errno = 79;
    Require(sceHmdInternal3dAudioSendData(0, payload.data(), static_cast<std::int32_t>(payload.size())) == Hmd::AudioNotOpened, "3d audio send did not return AudioNotOpened");
    Require(errno == 79, "3d audio send changed errno on readable buffer");
}

}

int main() {
    CheckConfigurationState();
    CheckSessionAndMinColorSettings();
    CheckHandleGatedInternalExports(Hmd::NotInitialized);

    Hmd::InitializeParam param{};
    Require(sceHmdInitialize(&param) == 0, "initialize for handle-gated checks failed");
    CheckHandleGatedInternalExports(Hmd::InvalidHandle);
    Require(sceHmdTerminate() == 0, "terminate after handle-gated checks failed");

    Check3dAudioSendData();
    return 0;
}
