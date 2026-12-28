#include "SceTypes.hpp"
#include "prx/libScePad/include/Pad.hpp"
#include "prx/libScePad/include/PadState.hpp"
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

void RequireAt(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "GuestPadSlice1Exports check failed at line %d\n", line);
        std::fflush(stderr);
        std::abort();
    }
}

#define Require(value) RequireAt((value), __LINE__)

template <typename TCall>
bool Faults(TCall call, const char* function) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        const char* message = error.what();
        return std::strstr(message, function) != nullptr && std::strstr(message, "faults on") != nullptr;
    }
    return false;
}

void TestPreInit() {
    const PadVibrationParam vib{80, 40};
    Require(scePadSetForceIntercepted(true) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetForceIntercepted(false) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetIsCoPilot(PAD_HANDLE, true) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetIsCoPilot(PAD_HANDLE, false) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadIsCoPilot(PAD_HANDLE) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetVibrationForce(PAD_HANDLE, &vib) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetVibrationForce(PAD_HANDLE, nullptr) == PAD_ERROR_NOT_INITIALIZED);
    Require(scePadSetAngularVelocityBiasCorrectionState(PAD_HANDLE, true) == PAD_ERROR_INVALID_HANDLE);
    Require(scePadSetAngularVelocityBiasCorrectionState(PAD_HANDLE, false) == PAD_ERROR_INVALID_HANDLE);
    Require(scePadResetOrientationForTracker(PAD_HANDLE) == PAD_ERROR_INVALID_HANDLE);
}

void TestVibrationForce(int handle0, int special, int remote) {
    PadVibrationParam valid{120, 60};
    Require(scePadSetVibrationForce(handle0, nullptr) == PAD_ERROR_INVALID_ARG);
    for (int invalid : {-100, -1, 0, 12345, remote}) {
        Require(scePadSetVibrationForce(invalid, nullptr) == PAD_ERROR_INVALID_ARG);
        Require(scePadSetVibrationForce(invalid, &valid) == PAD_ERROR_INVALID_HANDLE);
    }

    errno = 71;
    Require(Faults([&] { scePadSetVibrationForce(handle0, reinterpret_cast<const PadVibrationParam*>(0x10)); }, "scePadSetVibrationForce"));
    Require(errno == 71);

#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    void* guardPage = VirtualAlloc(nullptr, info.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    Require(guardPage != nullptr);
#else
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* guardPage = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(guardPage != MAP_FAILED);
#endif
    errno = 73;
    Require(Faults([&] { scePadSetVibrationForce(handle0, static_cast<const PadVibrationParam*>(guardPage)); }, "scePadSetVibrationForce"));
    Require(errno == 73);
#ifdef _WIN32
    Require(VirtualFree(guardPage, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(guardPage, static_cast<std::size_t>(pageSize)) == 0);
#endif

    std::uint32_t seen = 0;
    PadOutputState out{};
    Require(scePadSetVibrationForce(handle0, &valid) == PAD_OK);
    Require(PadFetchOutputForPort_nid_postfix(0, &seen, &out));
    Require(out.vibrationLarge == 120 && out.vibrationSmall == 60);

    Require(scePadSetVibrationForce(special, &valid) == PAD_OK);
    Require(scePadSetVibrationForce(special, nullptr) == PAD_ERROR_INVALID_ARG);

    const PadVibrationParam off{0, 0};
    Require(scePadSetVibrationForce(handle0, &off) == PAD_OK);
    Require(PadFetchOutputForPort_nid_postfix(0, &seen, &out));
    Require(out.vibrationLarge == 0 && out.vibrationSmall == 0);
}

void TestForceIntercepted(int handle0) {
    constexpr std::uint32_t kCross = 0x4000u;
    constexpr std::uint32_t kR2 = 0x200u;
    constexpr std::uint32_t kIntercepted = 0x80000000u;

    PadInputState active{};
    active.buttons = kCross | kR2;
    active.analogButtonsR2 = 220;
    active.touchLeft = true;
    active.touch[0] = PadTouchPoint{true, 400, 300, 0};
    PadPublishInputForPort_nid_postfix(0, active);

    PadData before{};
    Require(scePadReadState(handle0, &before) == PAD_OK);
    Require((before.buttons & kCross) != 0);
    Require(before.analog_buttons_r2 == 220);
    Require(before.touch_data_touch_num == 1);
    Require(before.touch_data_touch0_x == 400 && before.touch_data_touch0_y == 300);
    const std::uint8_t contactIdBefore = before.touch_data_touch0_id;

    Require(scePadSetForceIntercepted(true) == PAD_OK);
    Require(Pad::IsForceIntercepted());

    PadData whileIntercepted{};
    Require(scePadReadState(handle0, &whileIntercepted) == PAD_OK);
    Require(whileIntercepted.buttons == kIntercepted);
    Require(whileIntercepted.analog_buttons_r2 == 0);
    Require(whileIntercepted.touch_data_touch_num == 0);
    Require(whileIntercepted.touch_data_touch0_x == 0 && whileIntercepted.touch_data_touch0_y == 0);

    PadData readSamples[4]{};
    Require(scePadRead_nid_postfix(handle0, readSamples, 4) == 1);
    Require(readSamples[0].buttons == kIntercepted);
    Require(readSamples[0].analog_buttons_r2 == 0);
    Require(readSamples[0].touch_data_touch_num == 0);
    Require(readSamples[0].touch_data_touch0_x == 0 && readSamples[0].touch_data_touch0_y == 0);

    Require(scePadSetForceIntercepted(false) == PAD_OK);
    Require(!Pad::IsForceIntercepted());

    PadData afterResume{};
    Require(scePadReadState(handle0, &afterResume) == PAD_OK);
    Require((afterResume.buttons & kCross) != 0);
    Require(afterResume.analog_buttons_r2 == 220);
    Require(afterResume.touch_data_touch_num == 1);
    Require(afterResume.touch_data_touch0_x == 400 && afterResume.touch_data_touch0_y == 300);
    Require(afterResume.touch_data_touch0_id == contactIdBefore);

    Require(scePadSetForceIntercepted(true) == PAD_OK);
    PadInputState released{};
    PadPublishInputForPort_nid_postfix(0, released);
    Require(scePadSetForceIntercepted(false) == PAD_OK);
    Require(!Pad::IsForceIntercepted());

    PadData after{};
    Require(scePadReadState(handle0, &after) == PAD_OK);
    Require(after.buttons == 0);
    Require(after.analog_buttons_r2 == 0);
    Require(after.touch_data_touch_num == 0);

    PadPublishInputForPort_nid_postfix(0, active);
    Require(scePadReadState(handle0, &after) == PAD_OK);
    Require((after.buttons & kCross) != 0);
    Require(after.analog_buttons_r2 == 220);

    PadPublishInputForPort_nid_postfix(0, released);
    PadData drain[8]{};
    scePadRead_nid_postfix(handle0, drain, 8);
}

void TestAngularVelocityBiasCorrectionAndTrackerReset(int handle0, int special, int remote) {
    for (int invalid : {-100, -1, 0, 12345, remote}) {
        Require(scePadSetAngularVelocityBiasCorrectionState(invalid, true) == PAD_ERROR_INVALID_HANDLE);
        Require(scePadSetAngularVelocityBiasCorrectionState(invalid, false) == PAD_ERROR_INVALID_HANDLE);
        Require(scePadResetOrientationForTracker(invalid) == PAD_ERROR_INVALID_HANDLE);
    }
    Require(scePadSetAngularVelocityBiasCorrectionState(special, true) == PAD_OK);
    Require(scePadSetAngularVelocityBiasCorrectionState(special, false) == PAD_OK);
    Require(scePadResetOrientationForTracker(special) == PAD_OK);

    Require(scePadSetMotionSensorState(handle0, true) == PAD_OK);
    Require(scePadSetTiltCorrectionState(handle0, false) == PAD_OK);
    Require(scePadSetAngularVelocityDeadbandState(handle0, false) == PAD_OK);
    Require(scePadSetAngularVelocityBiasCorrectionState(handle0, false) == PAD_OK);
    Require(scePadResetOrientation(handle0) == PAD_OK);

    PadInputState drift{};
    drift.hasMotion = true;
    drift.accel = {0.0f, 9.80665f, 0.0f};
    drift.gyro = {0.02f, -0.015f, 0.01f};
    PadPublishInputForPort_nid_postfix(0, drift);

    PadData uncorrected{};
    Require(scePadReadState(handle0, &uncorrected) == PAD_OK);
    Require(std::fabs(uncorrected.angular_velocity_x - 0.02f) < 1e-4f);
    Require(std::fabs(uncorrected.angular_velocity_y - (-0.015f)) < 1e-4f);
    Require(std::fabs(uncorrected.angular_velocity_z - 0.01f) < 1e-4f);

    Require(scePadSetAngularVelocityBiasCorrectionState(handle0, true) == PAD_OK);
    PadData corrected{};
    for (int i = 0; i < 40; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        Require(scePadReadState(handle0, &corrected) == PAD_OK);
    }
    Require(std::fabs(corrected.angular_velocity_x) < 0.005f);
    Require(std::fabs(corrected.angular_velocity_y) < 0.005f);
    Require(std::fabs(corrected.angular_velocity_z) < 0.005f);

    PadInputState spin{};
    spin.hasMotion = true;
    spin.accel = {0.0f, 9.80665f, 0.0f};
    spin.gyro = {0.0f, 0.8f, 0.0f};
    PadPublishInputForPort_nid_postfix(0, spin);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    PadData spinning{};
    Require(scePadReadState(handle0, &spinning) == PAD_OK);
    Require(spinning.angular_velocity_y > 0.7f);
    Require(std::fabs(spinning.orientation_y) > 0.001f);

    Require(scePadResetOrientationForTracker(handle0) == PAD_OK);
    PadInputState rest{};
    rest.hasMotion = true;
    rest.accel = {0.0f, 9.80665f, 0.0f};
    rest.gyro = {0.0f, 0.0f, 0.0f};
    PadPublishInputForPort_nid_postfix(0, rest);
    PadData afterReset{};
    Require(scePadReadState(handle0, &afterReset) == PAD_OK);
    Require(std::fabs(afterReset.orientation_w - 1.0f) < 1e-4f);
    Require(std::fabs(afterReset.orientation_x) < 1e-4f);
    Require(std::fabs(afterReset.orientation_y) < 1e-4f);
    Require(std::fabs(afterReset.orientation_z) < 1e-4f);

    Require(scePadSetAngularVelocityBiasCorrectionState(handle0, false) == PAD_OK);
    Require(scePadSetTiltCorrectionState(handle0, true) == PAD_OK);
    PadInputState empty{};
    PadPublishInputForPort_nid_postfix(0, empty);
}

void TestCoPilotState(int handle0, int handle1, int special, int remote) {
    for (int invalid : {-100, -1, 0, 12345, remote}) {
        Require(scePadSetIsCoPilot(invalid, true) == PAD_ERROR_INVALID_HANDLE);
        Require(scePadSetIsCoPilot(invalid, false) == PAD_ERROR_INVALID_HANDLE);
        Require(scePadIsCoPilot(invalid) == 0);
    }
    Require(scePadSetIsCoPilot(special, true) == PAD_OK);
    Require(scePadIsCoPilot(special) == 0);

    Require(scePadIsCoPilot(handle0) == 0);
    Require(scePadIsCoPilot(handle1) == 0);

    Require(scePadSetIsCoPilot(handle0, true) == PAD_OK);
    Require(scePadIsCoPilot(handle0) == 1);
    Require(scePadIsCoPilot(handle1) == 0);

    Require(scePadSetIsCoPilot(handle1, true) == PAD_OK);
    Require(scePadIsCoPilot(handle0) == 1);
    Require(scePadIsCoPilot(handle1) == 1);

    Require(scePadSetIsCoPilot(handle0, false) == PAD_OK);
    Require(scePadIsCoPilot(handle0) == 0);
    Require(scePadIsCoPilot(handle1) == 1);

    Require(scePadSetIsCoPilot(handle1, false) == PAD_OK);
    Require(scePadIsCoPilot(handle1) == 0);
}

} // namespace

int main() {
    TestPreInit();
    Require(scePadInit_nid_postfix() == PAD_OK);

    const int handle0 = scePadOpen_nid_postfix(0x10000000, PAD_PORT_TYPE_STANDARD, 0, nullptr);
    const int handle1 = scePadOpen_nid_postfix(0x10000001, PAD_PORT_TYPE_STANDARD, 0, nullptr);
    const int special = scePadOpen_nid_postfix(0x10000000, PAD_PORT_TYPE_SPECIAL, 0, nullptr);
    const int remote = scePadOpen_nid_postfix(PAD_USER_ID_SYSTEM, PAD_PORT_TYPE_REMOTE, 0, nullptr);
    Require(handle0 > 0 && handle1 > 0 && special >= PAD_SPECIAL_HANDLE && remote == PAD_REMOTE_HANDLE);

    TestVibrationForce(handle0, special, remote);
    TestForceIntercepted(handle0);
    TestAngularVelocityBiasCorrectionAndTrackerReset(handle0, special, remote);
    TestCoPilotState(handle0, handle1, special, remote);

    Require(scePadClose_nid_postfix(remote) == PAD_OK);
    Require(scePadClose_nid_postfix(special) == PAD_OK);
    Require(scePadClose_nid_postfix(handle1) == PAD_OK);
    Require(scePadClose_nid_postfix(handle0) == PAD_OK);
    return 0;
}
