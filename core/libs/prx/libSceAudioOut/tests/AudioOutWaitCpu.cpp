#include "prx/libSceAudioOut/include/AudioOut.hpp"
#include "SDL.h"
#include "prx/libSceAudioOut/include/AudioOutSdl.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
constexpr SDL_AudioDeviceID device = 11;
constexpr std::uint32_t frameCount = 512;
constexpr std::uint32_t sampleRate = 48000;
constexpr std::uint32_t formatF32_8Ch = 5;
constexpr std::uint32_t expectedBytes = frameCount * 8u * sizeof(float);
constexpr std::uint32_t fullQueueBytes = expectedBytes * 8u;

bool failOpenDevice = false;
int opened = 0;
int closed = 0;
int queued = 0;
int cleared = 0;
int polls = 0;
std::uint32_t queuedBytes = 0;
bool useDeadline = false;
std::chrono::steady_clock::time_point drainDeadline{};
std::uint32_t simulatedQueuedBytes = 0;

void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void ResetStubState() {
    failOpenDevice = false;
    opened = 0;
    closed = 0;
    queued = 0;
    cleared = 0;
    polls = 0;
    queuedBytes = 0;
    useDeadline = false;
    drainDeadline = {};
    simulatedQueuedBytes = 0;
}

#ifdef _WIN32
std::uint64_t CurrentThreadCpuNanos() {
    FILETIME creation{}, exit{}, kernel{}, user{};
    Require(GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user) != 0, "GetThreadTimes failed");
    ULARGE_INTEGER k{};
    ULARGE_INTEGER u{};
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return (k.QuadPart + u.QuadPart) * 100ULL;
}

bool CpuWithinBound(std::uint64_t cpuNanos, std::uint64_t wallNanos, const char* name) {
    Require(wallNanos != 0, "zero wall duration");
    const double pct = 100.0 * static_cast<double>(cpuNanos) / static_cast<double>(wallNanos);
    std::printf("%s: calling-thread CPU %.1f%% (limit <= 15.0%%)\n", name, pct);
    return cpuNanos <= (wallNanos * 15ULL) / 100ULL;
}
#endif

bool RunBackpressureAttempt() {
    ResetStubState();
    std::vector<float> samples(frameCount * 8u, 0.125f);
    const int handle = sceAudioOutOpen(0, 0, 0, frameCount, sampleRate, formatF32_8Ch);
    Require(handle > 0 && opened == 1, "backpressure test did not open its device");

#ifdef _WIN32
    constexpr int iterations = 5;
    constexpr auto waitDuration = std::chrono::milliseconds(100);
    const std::uint64_t cpuStart = CurrentThreadCpuNanos();
#else
    constexpr int iterations = 2;
    constexpr auto waitDuration = std::chrono::milliseconds(40);
#endif
    const auto wallStart = std::chrono::steady_clock::now();

    for (int i = 0; i < iterations; ++i) {
        polls = 0;
        simulatedQueuedBytes = fullQueueBytes;
        useDeadline = true;
        drainDeadline = std::chrono::steady_clock::now() + waitDuration;
        const int result = sceAudioOutOutput(handle, samples.data());
        Require(result == static_cast<int>(frameCount), "backpressure wait did not return frame count");
        Require(polls >= 3, "backpressure wait did not poll queued audio size");
        Require(cleared == 0, "backpressure wait unexpectedly cleared a non-stalled queue");
        Require(queued == i + 1 && queuedBytes == expectedBytes, "backpressure wait did not queue expected bytes");
    }

    const auto wallEnd = std::chrono::steady_clock::now();
    const auto wallNanos = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(wallEnd - wallStart).count());
    Require(wallNanos >= static_cast<std::uint64_t>(iterations) *
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(waitDuration).count()) * 8ULL / 10ULL,
        "backpressure wait completed too early");

#ifdef _WIN32
    const std::uint64_t cpuEnd = CurrentThreadCpuNanos();
    const bool withinCpu = CpuWithinBound(cpuEnd - cpuStart, wallNanos, "AudioOut backpressure wait");
#else
    const bool withinCpu = true;
#endif

    Require(sceAudioOutClose(handle) == 0 && closed == 1, "backpressure test did not close its device");
    return withinCpu;
}

void RunBackpressure() {
#ifdef _WIN32
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (RunBackpressureAttempt()) return;
    }
    Require(false, "backpressure wait calling-thread CPU exceeded 15% across all attempts");
#else
    Require(RunBackpressureAttempt(), "backpressure wait failed");
#endif
}

bool RunDrainAttempt() {
    ResetStubState();
    const int handle = sceAudioOutOpen(0, 0, 0, frameCount, sampleRate, formatF32_8Ch);
    Require(handle > 0 && opened == 1, "drain test did not open its device");

#ifdef _WIN32
    constexpr int iterations = 5;
    constexpr auto waitDuration = std::chrono::milliseconds(100);
    const std::uint64_t cpuStart = CurrentThreadCpuNanos();
#else
    constexpr int iterations = 2;
    constexpr auto waitDuration = std::chrono::milliseconds(40);
#endif
    const auto wallStart = std::chrono::steady_clock::now();

    for (int i = 0; i < iterations; ++i) {
        polls = 0;
        simulatedQueuedBytes = expectedBytes;
        useDeadline = true;
        drainDeadline = std::chrono::steady_clock::now() + waitDuration;
        const int result = sceAudioOutOutput(handle, nullptr);
        Require(result == static_cast<int>(frameCount), "null-data drain did not return frame count");
        Require(polls >= 3, "null-data drain did not poll queued audio size");
        Require(cleared == 0, "null-data drain unexpectedly cleared a non-stalled queue");
        Require(queued == 0, "null-data drain unexpectedly queued audio");
    }

    const auto wallEnd = std::chrono::steady_clock::now();
    const auto wallNanos = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(wallEnd - wallStart).count());
    Require(wallNanos >= static_cast<std::uint64_t>(iterations) *
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(waitDuration).count()) * 8ULL / 10ULL,
        "null-data drain completed too early");

#ifdef _WIN32
    const std::uint64_t cpuEnd = CurrentThreadCpuNanos();
    const bool withinCpu = CpuWithinBound(cpuEnd - cpuStart, wallNanos, "AudioOut null-data drain");
#else
    const bool withinCpu = true;
#endif

    Require(sceAudioOutClose(handle) == 0 && closed == 1, "drain test did not close its device");
    return withinCpu;
}

void RunDrain() {
#ifdef _WIN32
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (RunDrainAttempt()) return;
    }
    Require(false, "null-data drain calling-thread CPU exceeded 15% across all attempts");
#else
    Require(RunDrainAttempt(), "null-data drain failed");
#endif
}

void RunStallTimeout() {
    ResetStubState();
    std::vector<float> samples(frameCount * 8u, 0.25f);
    const int handle = sceAudioOutOpen(0, 0, 0, frameCount, sampleRate, formatF32_8Ch);
    Require(handle > 0 && opened == 1, "stall timeout test did not open its device");

    simulatedQueuedBytes = fullQueueBytes;
    useDeadline = false;
    const auto drainStart = std::chrono::steady_clock::now();
    Require(sceAudioOutOutput(handle, nullptr) == static_cast<int>(frameCount), "stalled null-data drain did not return frame count");
    const auto drainElapsed = std::chrono::steady_clock::now() - drainStart;
    Require(drainElapsed >= std::chrono::milliseconds(190), "stalled null-data drain timed out before DRAIN_TIMEOUT_US");
    Require(cleared == 1, "stalled null-data drain did not clear the queue");
    Require(queued == 0, "stalled null-data drain unexpectedly queued audio");

    simulatedQueuedBytes = fullQueueBytes;
    useDeadline = false;
    const auto backpressureStart = std::chrono::steady_clock::now();
    Require(sceAudioOutOutput(handle, samples.data()) == static_cast<int>(frameCount), "stalled backpressure wait did not return frame count");
    const auto backpressureElapsed = std::chrono::steady_clock::now() - backpressureStart;
    Require(backpressureElapsed >= std::chrono::milliseconds(190), "stalled backpressure wait timed out before DRAIN_TIMEOUT_US");
    Require(cleared == 2, "stalled backpressure wait did not clear the queue");
    Require(queued == 1 && queuedBytes == expectedBytes, "stalled backpressure wait did not queue audio after clearing");

    Require(sceAudioOutClose(handle) == 0 && closed == 1, "stall timeout test did not close its device");
}

void RunVirtualPacing() {
    ResetStubState();
    failOpenDevice = true;
    std::vector<float> samples(frameCount * 8u, 0.5f);
    const int handle = sceAudioOutOpen(0, 0, 0, frameCount, sampleRate, formatF32_8Ch);
    Require(handle > 0 && opened == 0, "virtual pacing test did not open a virtual port");

    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 6; ++i) {
        Require(sceAudioOutOutput(handle, samples.data()) == static_cast<int>(frameCount), "virtual port data output failed");
    }
    Require(sceAudioOutOutput(handle, nullptr) == static_cast<int>(frameCount), "virtual port null-data drain failed");
    const auto elapsed = std::chrono::steady_clock::now() - start;

    Require(elapsed >= std::chrono::milliseconds(50), "virtual port pacing did not sleep for queued audio duration");
    Require(opened == 0 && queued == 0 && cleared == 0, "virtual port touched physical SDL audio device");
    Require(sceAudioOutClose(handle) == 0 && closed == 0, "virtual port close failed");
}
}

int InitializeSdlAudio_nid_no_patch() { return 0; }
bool WasapiDefaultOutputAbsent_nid_no_patch() { return false; }
extern "C" Uint32 SDLCALL SDL_WasInit(Uint32) { return SDL_INIT_AUDIO; }
extern "C" int SDLCALL SDL_GetNumAudioDevices(int) { return 1; }
extern "C" const char* SDLCALL SDL_GetAudioDeviceName(int, int) { return "Main speakers"; }
extern "C" int SDLCALL SDL_GetAudioDeviceSpec(int, int, SDL_AudioSpec* spec) { *spec = {}; spec->channels = 2; return 0; }
extern "C" int SDLCALL SDL_GetDefaultAudioInfo(char**, SDL_AudioSpec*, int) { return -1; }
extern "C" void SDLCALL SDL_free(void*) {}
extern "C" const char* SDLCALL SDL_GetCurrentAudioDriver() { return "dummy"; }
extern "C" const char* SDLCALL SDL_GetError() { return "test error"; }
extern "C" SDL_AudioDeviceID SDLCALL SDL_OpenAudioDevice(const char* name, int capture, const SDL_AudioSpec* desired, SDL_AudioSpec* obtained, int) {
    Require(name == nullptr && capture == 0 && desired->callback == nullptr, "the main port did not open the default device");
    if (failOpenDevice) return 0;
    ++opened;
    *obtained = *desired;
    return device;
}
extern "C" void SDLCALL SDL_PauseAudioDevice(SDL_AudioDeviceID id, int) { Require(id == device, "wrong device paused"); }
extern "C" Uint32 SDLCALL SDL_GetQueuedAudioSize(SDL_AudioDeviceID id) {
    Require(id == device, "wrong queue queried");
    ++polls;
    if (useDeadline && std::chrono::steady_clock::now() >= drainDeadline) {
        simulatedQueuedBytes = 0;
    }
    return simulatedQueuedBytes;
}
extern "C" int SDLCALL SDL_QueueAudio(SDL_AudioDeviceID id, const void*, Uint32 bytes) {
    Require(id == device, "wrong queue fed");
    ++queued;
    queuedBytes = bytes;
    return 0;
}
extern "C" void SDLCALL SDL_ClearQueuedAudio(SDL_AudioDeviceID id) {
    Require(id == device, "wrong queue cleared");
    ++cleared;
    simulatedQueuedBytes = 0;
}
extern "C" void SDLCALL SDL_CloseAudioDevice(SDL_AudioDeviceID id) { Require(id == device, "wrong device closed"); ++closed; }
extern "C" SDL_AudioStatus SDLCALL SDL_GetAudioDeviceStatus(SDL_AudioDeviceID) { return SDL_AUDIO_PLAYING; }

int main(int argc, char** argv) {
    try {
        Require(argc == 2, "invalid test arguments");
        const std::string_view mode = argv[1];
        if (mode == "backpressure") RunBackpressure();
        else if (mode == "drain") RunDrain();
        else if (mode == "stall_timeout") RunStallTimeout();
        else if (mode == "virtual_pacing") RunVirtualPacing();
        else Require(false, "invalid wait cpu mode");
        std::puts("audio out wait cpu tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
