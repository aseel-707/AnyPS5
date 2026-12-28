#include "prx/libSceAgc/include/Agc.hpp"
#include "prx/libSceAgc/Misc/include/Suspend.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Execution/include/QueueState.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/Shutdown.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void testSetSubmitMode() {
    alignas(4096) std::array<std::uint8_t, 4096> gpuPage{};
    {
        GuestAllocations::Mutation registration;
        registration.Add(gpuPage.data(), gpuPage.size(), true, true, true);
    }
    std::atomic<bool> mappingStarted{false};
    std::atomic<bool> stopMapping{false};
    std::thread mapper([&] {
        while (!stopMapping.load(std::memory_order_acquire)) {
            GuestAllocations::Mutation mutation;
            mutation.NoteGpuMapping(gpuPage.data(), gpuPage.size());
            mappingStarted.store(true, std::memory_order_release);
        }
    });
    while (!mappingStarted.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    constexpr std::uint32_t SubmitModeFlag = 0x20000u;
    const int initialResult = sceAgcSetSubmitMode(0u);
    stopMapping.store(true, std::memory_order_release);
    mapper.join();
    {
        GuestAllocations::Mutation cleanup;
        cleanup.Remove(gpuPage.data());
    }

    check(initialResult == 0, "sceAgcSetSubmitMode(0) failed");
    check((AgcDriverGetSubmitFlags_nid_postfix() & SubmitModeFlag) == 0u, "mode 0 did not clear submit flag");

    check(sceAgcSetSubmitMode(1u) == 0, "sceAgcSetSubmitMode(1) failed");
    check((AgcDriverGetSubmitFlags_nid_postfix() & SubmitModeFlag) == SubmitModeFlag, "mode 1 did not set submit flag");

    check(sceAgcSetSubmitMode(0x12345678u) == 0, "sceAgcSetSubmitMode(nonzero) failed");
    check((AgcDriverGetSubmitFlags_nid_postfix() & SubmitModeFlag) == SubmitModeFlag, "arbitrary nonzero mode did not keep submit flag");

    check(sceAgcSetSubmitMode(0u) == 0, "sceAgcSetSubmitMode(0) reset failed");
    check((AgcDriverGetSubmitFlags_nid_postfix() & SubmitModeFlag) == 0u, "mode 0 did not clear submit flag after nonzero");
}

void testSuspendPointAndCheckStatus() {
    check(sceAgcSuspendPoint() == 0, "sceAgcSuspendPoint failed");
    check(sceAgcSuspendPointAndCheckStatus() == 0, "sceAgcSuspendPointAndCheckStatus failed");
    check(sceAgcSuspendPointAndCheckStatus() == 0, "repeated sceAgcSuspendPointAndCheckStatus failed");
}

}

int main() {
    try {
        testSetSubmitMode();
        testSuspendPointAndCheckStatus();
        LibcRunShutdown_nid_postfix();
        std::puts("AGC final exports tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        try { LibcRunShutdown_nid_postfix(); }
        catch (const std::exception& shutdown) { std::fprintf(stderr, "shutdown: %s\n", shutdown.what()); }
        return 1;
    }
}
