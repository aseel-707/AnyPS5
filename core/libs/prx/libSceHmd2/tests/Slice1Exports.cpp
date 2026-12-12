#include "prx/libSceHmd2/Hmd2.hpp"
#include "prx/libSceHmd2/include/Api.hpp"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr std::uint8_t Sentinel = 0x5a;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::abort();
}

template <typename Call>
bool Throws(Call call) {
    try {
        call();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

struct GuardedPage {
    unsigned char* base = nullptr;
    std::size_t page = 0;

    GuardedPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        page = info.dwPageSize != 0 ? info.dwPageSize : 4096u;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, page * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr, "VirtualAlloc failed");
        DWORD previous = 0;
        Require(VirtualProtect(base + page, page, PAGE_NOACCESS, &previous) != 0, "VirtualProtect guard failed");
#else
        const long pageSize = sysconf(_SC_PAGESIZE);
        page = pageSize > 0 ? static_cast<std::size_t>(pageSize) : 4096u;
        void* mapping = mmap(nullptr, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapping != MAP_FAILED, "mmap failed");
        base = static_cast<unsigned char*>(mapping);
        Require(mprotect(base + page, page, PROT_NONE) == 0, "mprotect guard failed");
#endif
    }

    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, page * 2);
#endif
    }

    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;

    template <typename T>
    T* At(std::size_t offset) const {
        return reinterpret_cast<T*>(base + offset);
    }
};

void TestReprojectionSlice(GuardedPage& guarded) {
    Require(sceHmd2ReprojectionBeginFrame(1) == Hmd2::ReprojectionNotInitialized, "begin frame before session");
    Require(sceHmd2ReprojectionEnableMirroring(nullptr) == Hmd2::ReprojectionNotInitialized, "enable mirroring before session");
    Require(sceHmd2ReprojectionDisableMirroring() == Hmd2::ReprojectionNotInitialized, "disable mirroring before session");
    Require(sceHmd2ReprojectionSetMirroringOption(nullptr) == Hmd2::ReprojectionNotInitialized, "set mirroring option before session");
    Require(sceHmd2ReprojectionDisableVrMode() == Hmd2::ReprojectionNotInitialized, "disable VR mode before session");
    Require(sceHmd2ReprojectionSetRenderConfig(0, 0, 0) == Hmd2::ReprojectionNotInitialized, "set render config before session");
    Require(sceHmd2ReprojectionSetUserEventStart(1, 1) == Hmd2::ReprojectionNotInitialized, "set user event start before session");
    Require(sceHmd2ReprojectionSetUserEventEnd(1, 1) == Hmd2::ReprojectionNotInitialized, "set user event end before session");
    Require(sceHmd2ReprojectionClearUserEventStart() == Hmd2::ReprojectionNotInitialized, "clear user event start before session");
    Require(sceHmd2ReprojectionClearUserEventEnd() == Hmd2::ReprojectionNotInitialized, "clear user event end before session");
    Require(sceHmd2ReprojectionSetEventGpuStart(1, 1) == Hmd2::ReprojectionNotInitialized, "set GPU event start before session");
    Require(sceHmd2ReprojectionSetEventGpuEnd(1, 1) == Hmd2::ReprojectionNotInitialized, "set GPU event end before session");

    alignas(Hmd2::ReprojectionBufferAlign) static std::array<std::uint8_t, Hmd2::ReprojectionBufferSize> work{};
    static std::array<std::uint8_t, 64> display{};
    Hmd2::ReprojectionInitializeParameter initParam{};
    initParam.workMemory = work.data();
    initParam.displayMemory = display.data();
    Require(sceHmd2ReprojectionInitialize(&initParam, nullptr) == 0, "reprojection initialize");

    Require(Throws([] { sceHmd2ReprojectionBeginFrame(0); }), "begin frame 0 throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionBeginFrame(42); }), "begin frame 42 throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionBeginFrame(~0ull); }), "begin frame max throws not implemented");

    Require(sceHmd2ReprojectionEnableMirroring(nullptr) == Hmd2::ParameterNull, "enable mirroring null param");
    errno = ENOENT;
    Require(sceHmd2ReprojectionEnableMirroring(reinterpret_cast<const Hmd2::MirroringParameter*>(0x10)) == Hmd2::ParameterNull,
            "enable mirroring unmapped param");
    Require(errno == ENOENT, "enable mirroring unmapped preserves errno");

    const std::size_t mirrorStraddle = guarded.page - sizeof(Hmd2::MirroringParameter) + 1;
    std::memset(guarded.base + mirrorStraddle, 0x11, guarded.page - mirrorStraddle);
    errno = ERANGE;
    Require(sceHmd2ReprojectionEnableMirroring(guarded.At<const Hmd2::MirroringParameter>(mirrorStraddle)) == Hmd2::ParameterNull,
            "enable mirroring straddling param");
    Require(errno == ERANGE, "enable mirroring straddling preserves errno");

    std::array<std::uint8_t, 64> mirrorWork{};
    std::array<std::uint8_t, 64> mirrorDisplay{};
    Hmd2::MirroringParameter badMirror1{nullptr, mirrorDisplay.data()};
    Hmd2::MirroringParameter badMirror2{mirrorWork.data(), nullptr};
    Hmd2::MirroringParameter goodMirror{mirrorWork.data(), mirrorDisplay.data()};
    Require(sceHmd2ReprojectionEnableMirroring(&badMirror1) == Hmd2::ParameterNull, "enable mirroring null workMemory");
    Require(sceHmd2ReprojectionEnableMirroring(&badMirror2) == Hmd2::ParameterNull, "enable mirroring null displayMemory");
    Require(Throws([&] { sceHmd2ReprojectionEnableMirroring(&goodMirror); }), "enable mirroring valid throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionDisableMirroring(); }), "disable mirroring throws not implemented");

    Require(sceHmd2ReprojectionSetMirroringOption(nullptr) == Hmd2::ParameterNull, "set mirroring option null");
    errno = ENOENT;
    Require(sceHmd2ReprojectionSetMirroringOption(reinterpret_cast<const Hmd2::MirroringOption*>(0x10)) == Hmd2::ParameterNull,
            "set mirroring option unmapped");
    Require(errno == ENOENT, "set mirroring option unmapped preserves errno");

    const std::size_t optionStraddle = guarded.page - sizeof(Hmd2::MirroringOption) + 1;
    std::memset(guarded.base + optionStraddle, 0, guarded.page - optionStraddle);
    errno = ERANGE;
    Require(sceHmd2ReprojectionSetMirroringOption(guarded.At<const Hmd2::MirroringOption>(optionStraddle)) == Hmd2::ParameterNull,
            "set mirroring option straddling");
    Require(errno == ERANGE, "set mirroring option straddling preserves errno");

    Hmd2::MirroringOption badOption{};
    badOption.reserved[3] = 1;
    Require(sceHmd2ReprojectionSetMirroringOption(&badOption) == Hmd2::ParameterInvalid, "set mirroring option nonzero reserved");
    Hmd2::MirroringOption goodOption{};
    goodOption.mode = 1;
    Require(Throws([&] { sceHmd2ReprojectionSetMirroringOption(&goodOption); }), "set mirroring option valid throws not implemented");

    Require(Throws([] { sceHmd2ReprojectionDisableVrMode(); }), "disable VR mode throws not implemented");

    Require(Throws([] { sceHmd2ReprojectionSetRenderConfig(0, 0, 0); }), "render config 0 throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetRenderConfig(1, 0, 0); }), "render config bit 0 throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetRenderConfig(1ull << 32, 0, 0); }), "render config bit 32 throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetRenderConfig(1ull | (1ull << 32), 0, 0); }), "render config both valid bits throws not implemented");
    Require(sceHmd2ReprojectionSetRenderConfig(2, 0, 0) == Hmd2::ParameterInvalid, "render config invalid flag");
    Require(sceHmd2ReprojectionSetRenderConfig(0, 1, 0) == Hmd2::ParameterInvalid, "render config nonzero reserved1");
    Require(sceHmd2ReprojectionSetRenderConfig(0, 0, 1) == Hmd2::ParameterInvalid, "render config nonzero reserved2");

    Require(sceHmd2ReprojectionSetUserEventStart(0, 7) == Hmd2::ParameterNull, "set user event start null queue");
    Require(sceHmd2ReprojectionSetUserEventEnd(0, 8) == Hmd2::ParameterNull, "set user event end null queue");
    Require(sceHmd2ReprojectionSetEventGpuStart(0, 9) == Hmd2::ParameterNull, "set GPU event start null queue");
    Require(sceHmd2ReprojectionSetEventGpuEnd(0, 10) == Hmd2::ParameterNull, "set GPU event end null queue");

    Require(Throws([] { sceHmd2ReprojectionSetUserEventStart(100, 1); }), "set user event start valid throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetUserEventEnd(100, 2); }), "set user event end valid throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionClearUserEventStart(); }), "clear user event start throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionClearUserEventEnd(); }), "clear user event end throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetEventGpuStart(200, 3); }), "set GPU event start valid throws not implemented");
    Require(Throws([] { sceHmd2ReprojectionSetEventGpuEnd(200, 4); }), "set GPU event end valid throws not implemented");

    Require(sceHmd2ReprojectionTerminate() == 0, "reprojection terminate");

    Require(sceHmd2ReprojectionBeginFrame(1) == Hmd2::ReprojectionNotInitialized, "begin frame after terminate");
    Require(sceHmd2ReprojectionEnableMirroring(&goodMirror) == Hmd2::ReprojectionNotInitialized, "enable mirroring after terminate");
    Require(sceHmd2ReprojectionDisableMirroring() == Hmd2::ReprojectionNotInitialized, "disable mirroring after terminate");
    Require(sceHmd2ReprojectionSetMirroringOption(&goodOption) == Hmd2::ReprojectionNotInitialized, "set mirroring option after terminate");
    Require(sceHmd2ReprojectionDisableVrMode() == Hmd2::ReprojectionNotInitialized, "disable VR mode after terminate");
    Require(sceHmd2ReprojectionSetRenderConfig(1, 0, 0) == Hmd2::ReprojectionNotInitialized, "set render config after terminate");
    Require(sceHmd2ReprojectionSetUserEventStart(100, 1) == Hmd2::ReprojectionNotInitialized, "set user event start after terminate");
    Require(sceHmd2ReprojectionSetUserEventEnd(100, 2) == Hmd2::ReprojectionNotInitialized, "set user event end after terminate");
    Require(sceHmd2ReprojectionClearUserEventStart() == Hmd2::ReprojectionNotInitialized, "clear user event start after terminate");
    Require(sceHmd2ReprojectionClearUserEventEnd() == Hmd2::ReprojectionNotInitialized, "clear user event end after terminate");
    Require(sceHmd2ReprojectionSetEventGpuStart(200, 3) == Hmd2::ReprojectionNotInitialized, "set GPU event start after terminate");
    Require(sceHmd2ReprojectionSetEventGpuEnd(200, 4) == Hmd2::ReprojectionNotInitialized, "set GPU event end after terminate");
}

void TestDeviceConfigAndVr2d(GuardedPage& guarded) {
    Require(sceHmd2SetFieldOfView(nullptr) == Hmd2::ParameterNull, "set FOV null");
    errno = ENOENT;
    Require(sceHmd2SetFieldOfView(reinterpret_cast<const Hmd2::FieldOfView*>(0x10)) == Hmd2::ParameterNull,
            "set FOV unmapped");
    Require(errno == ENOENT, "set FOV unmapped preserves errno");

    const std::size_t fovStraddle = guarded.page - sizeof(Hmd2::FieldOfView) + 1;
    std::memset(guarded.base + fovStraddle, 0, guarded.page - fovStraddle);
    errno = ERANGE;
    Require(sceHmd2SetFieldOfView(guarded.At<const Hmd2::FieldOfView>(fovStraddle)) == Hmd2::ParameterNull,
            "set FOV straddling");
    Require(errno == ERANGE, "set FOV straddling preserves errno");

    const Hmd2::FieldOfView customFov{1.5f, 0.9f, 1.2f, 1.2f};
    Require(sceHmd2SetFieldOfView(&customFov) == 0, "set FOV valid");

    Require(sceHmd2SetIpdOffset(0, 0.0f) == 0, "set IPD offset disabled");
    Require(sceHmd2SetIpdOffset(1, 0.0025f) == 0, "set IPD offset enabled");

    Require(sceHmd2InternalIsGameVr2d() == 0, "is game VR2D offline");
    Require(sceHmd2InternalIsMiniAppVr2d() == 0, "is mini-app VR2D offline");
    Require(sceHmd2InternalIsCommonDlgVr2d() == 0, "is common dialog VR2D offline");
    Require(sceHmd2InternalIsCommonDlgMiniAppVr2d() == 0, "is common dialog mini-app VR2D offline");
}

void TestGazeSlice(GuardedPage& guarded) {
    Require(sceHmd2GazeActivateGazeTracking(0) == 0, "gaze activate 0");
    Require(sceHmd2GazeActivateGazeTracking(1) == 0, "gaze activate 1");

    std::int32_t deviceStatus = 0x12345678;
    Require(sceHmd2GazeGetDeviceStatus(nullptr) == Hmd2::ParameterNull, "gaze device status null");
    Require(sceHmd2GazeGetDeviceStatus(&deviceStatus) == Hmd2::Error0004, "gaze device status offline");
    Require(deviceStatus == 0x12345678, "gaze device status untouched on error");

    Hmd2::GazeUserCalibrationStatus calStatus{};
    std::memset(&calStatus, Sentinel, sizeof(calStatus));
    const Hmd2::GazeUserCalibrationStatus calBefore = calStatus;
    Require(sceHmd2GazeGetUserCalibrationStatus(nullptr) == Hmd2::ParameterNull, "gaze cal status null");
    Require(sceHmd2GazeGetUserCalibrationStatus(&calStatus) == Hmd2::Error0004, "gaze cal status offline");
    Require(std::memcmp(&calStatus, &calBefore, sizeof(calStatus)) == 0, "gaze cal status untouched");

    Require(sceHmd2GazeStartUserCalibration() == Hmd2::Error0004, "gaze start calibration offline");
    Require(sceHmd2GazeStopUserCalibration() == Hmd2::Error0004, "gaze stop calibration offline");
    Require(sceHmd2GazeSetUserCalibrationPoint(Hmd2::CalibrationPoint{0.1f, -0.2f, 1.5f}) == Hmd2::Error0004,
            "gaze set calibration point offline");
    Require(sceHmd2GazeSetEnabledEye(1) == Hmd2::Error0004, "gaze set enabled eye offline");

    std::int32_t enabledEye = 0x55aa55aa;
    Require(sceHmd2GazeGetEnabledEye(nullptr) == Hmd2::ParameterNull, "gaze get enabled eye null");
    Require(sceHmd2GazeGetEnabledEye(&enabledEye) == Hmd2::Error0004, "gaze get enabled eye offline");
    Require(enabledEye == 0x55aa55aa, "gaze get enabled eye untouched");

    Require(sceHmd2GazeGetCalibrationData(0, nullptr) == Hmd2::ParameterNull, "gaze get cal data null");
    errno = ENOENT;
    Require(sceHmd2GazeGetCalibrationData(0, reinterpret_cast<Hmd2::GazeCalibrationData*>(0x10)) == Hmd2::ParameterNull,
            "gaze get cal data unmapped");
    Require(errno == ENOENT, "gaze get cal data unmapped preserves errno");

    const std::size_t calStraddle = guarded.page - sizeof(Hmd2::GazeCalibrationData) + 1;
    std::memset(guarded.base + calStraddle, 0, guarded.page - calStraddle);
    errno = ERANGE;
    Require(sceHmd2GazeGetCalibrationData(0, guarded.At<Hmd2::GazeCalibrationData>(calStraddle)) == Hmd2::ParameterNull,
            "gaze get cal data straddling");
    Require(errno == ERANGE, "gaze get cal data straddling preserves errno");

    std::array<std::uint8_t, 64> calBuf{};
    Hmd2::GazeCalibrationData nullBufCal{nullptr, 64};
    Hmd2::GazeCalibrationData zeroSizeCal{calBuf.data(), 0};
    Hmd2::GazeCalibrationData negSizeCal{calBuf.data(), -4};
    Hmd2::GazeCalibrationData validCal{calBuf.data(), 64};
    Require(sceHmd2GazeGetCalibrationData(0, &nullBufCal) == Hmd2::ParameterNull, "gaze get cal data null buffer");
    Require(sceHmd2GazeGetCalibrationData(0, &zeroSizeCal) == Hmd2::ParameterInvalid, "gaze get cal data zero size");
    Require(sceHmd2GazeGetCalibrationData(0, &negSizeCal) == Hmd2::ParameterInvalid, "gaze get cal data negative size");
    Require(sceHmd2GazeGetCalibrationData(0, &validCal) == Hmd2::Error0004, "gaze get cal data valid offline");

    Require(sceHmd2GazeSetUserCalibrationData(nullptr) == Hmd2::ParameterNull, "gaze set user cal data null");
    errno = ENOENT;
    Require(sceHmd2GazeSetUserCalibrationData(reinterpret_cast<const Hmd2::GazeUserCalibrationData*>(0x10)) == Hmd2::ParameterNull,
            "gaze set user cal data unmapped");
    Require(errno == ENOENT, "gaze set user cal data unmapped preserves errno");

    Hmd2::GazeUserCalibrationData nullUserCal{nullptr, 64};
    Hmd2::GazeUserCalibrationData zeroUserCal{calBuf.data(), 0};
    Hmd2::GazeUserCalibrationData validUserCal{calBuf.data(), 64};
    Require(sceHmd2GazeSetUserCalibrationData(&nullUserCal) == Hmd2::ParameterNull, "gaze set user cal null buffer");
    Require(sceHmd2GazeSetUserCalibrationData(&zeroUserCal) == Hmd2::ParameterInvalid, "gaze set user cal zero size");
    Require(sceHmd2GazeSetUserCalibrationData(&validUserCal) == Hmd2::Error0004, "gaze set user cal valid offline");

    std::array<std::uint8_t, 64> rawBuf{};
    Require(sceHmd2GazeInsertRawDataWithHandle(0, nullptr) == Hmd2::ParameterNull, "gaze insert raw null");
    Require(sceHmd2GazeInsertRawDataWithHandle(0, reinterpret_cast<Hmd2::GazeRawData*>(rawBuf.data())) == Hmd2::InvalidHandle,
            "gaze insert raw handle 0");
    Require(sceHmd2GazeInsertRawDataWithHandle(0x0e010000, reinterpret_cast<Hmd2::GazeRawData*>(rawBuf.data())) == Hmd2::InvalidHandle,
            "gaze insert raw unopened handle");

    const Hmd2::GazeResultParameter param{sizeof(Hmd2::GazeResultParameter), 0x0e010000, {}};
    std::array<unsigned char, 0x38> gazeOut{};
    gazeOut.fill(Sentinel);
    const std::uint32_t gazeSize = 0x38;
    std::memcpy(gazeOut.data(), &gazeSize, sizeof(gazeSize));
    Require(sceHmd2GazeGetResult(&param, reinterpret_cast<Hmd2::GazeResult*>(gazeOut.data())) == Hmd2::InvalidHandle,
            "gaze get result invalid handle");
    float dirX = 0.0f;
    float dirZ = 0.0f;
    std::memcpy(&dirX, gazeOut.data() + 0x14, sizeof(dirX));
    std::memcpy(&dirZ, gazeOut.data() + 0x1c, sizeof(dirZ));
    Require(dirX == 0.0f && std::signbit(dirX) && dirZ == -1.0f, "gaze get result invalid payload");

    Hmd2::FoveatedRenderingResult fovOut{};
    std::memset(&fovOut, Sentinel, sizeof(fovOut));
    fovOut.size = sizeof(fovOut);
    Require(sceHmd2GazeGetResultForFoveatedRendering(&param, &fovOut) == Hmd2::InvalidHandle,
            "foveated gaze get result invalid handle");
    Require(fovOut.status == -1 && fovOut.direction[0] == 0.0f && std::signbit(fovOut.direction[0]) && fovOut.direction[2] == -1.0f,
            "foveated gaze get result invalid payload");
}

}

int main() {
    GuardedPage guarded;
    TestReprojectionSlice(guarded);
    TestDeviceConfigAndVr2d(guarded);
    TestGazeSlice(guarded);
    std::puts("HMD2 slice 1 tests passed");
    return 0;
}
