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

template <typename TAction>
void expectFailure(TAction action) {
    try {
        action();
    } catch (const std::runtime_error& error) {
        check(error.what()[0] != '\0', "empty exception message");
        return;
    }
    throw std::runtime_error("expected an exception");
}

struct Storage {
    std::array<std::uint32_t, 128> words{};
    CommandBuffer buffer{};

    Storage() {
        words.fill(0xdeadbeefu);
        buffer.bottom = words.data();
        buffer.top = words.data() + words.size();
        buffer.cursor_up = words.data();
        buffer.cursor_down = words.data() + words.size();
        buffer.reserved_dw = 0;
        buffer.callback = nullptr;
        buffer.user_data = nullptr;
    }
};

bool APS5_VABI failGrowCallback(CommandBuffer*, std::uint32_t, void*) {
    return false;
}

bool APS5_VABI growCallback(CommandBuffer* buffer, std::uint32_t requiredDwords, void* userData) {
    auto* backing = static_cast<std::vector<std::uint32_t>*>(userData);
    backing->assign(std::max<std::size_t>(requiredDwords + 16u, 64u), 0xdeadbeefu);
    buffer->bottom = backing->data();
    buffer->top = backing->data() + backing->size();
    buffer->cursor_up = backing->data();
    buffer->cursor_down = backing->data() + backing->size();
    return true;
}

void testAcbInitializeDefaultHardwareStatePackets() {
    Storage storage;
    auto* packet = sceAgcAcbInitializeDefaultHardwareState(&storage.buffer);
    check(packet == storage.words.data(), "returned packet pointer mismatch");
    const std::size_t written = static_cast<std::size_t>(storage.buffer.cursor_up - packet);
    check(written == 43u, "unexpected dword count emitted by sceAgcAcbInitializeDefaultHardwareState");
    check(storage.words[written] == 0xdeadbeefu, "buffer overrun past cursor_up");
    check(packet[0] == 0xc0001024u && packet[1] == 0u, "missing DISPATCH_RESET packet");

    AgcDriver::QueueState queue;
    queue.shader[0x0204u] = 0x1234u;
    queue.shader[0x0216u] = 0x0u;
    queue.shader[0x0240u] = 0x5678u;
    queue.dispatchIndirectBase = 0x1000u;

    std::size_t offset = 0;
    while (offset < written) {
        const auto packetWords = AgcDriver::Pm4::PacketWords(packet[offset]);
        check(packetWords > 0 && offset + packetWords <= written, "malformed PM4 packet length");
        const std::span<const std::uint32_t> view(packet + offset, packetWords);
        AgcDriver::Pm4::Validate(view, 0x20u);
        AgcDriver::Pm4::Execute(view, queue);
        offset += packetWords;
    }

    check(queue.dispatchIndirectBase == 0u, "dispatchIndirectBase was not reset");
    check(queue.shader.at(0x0204u) == 0u && queue.shader.at(0x0205u) == 0u && queue.shader.at(0x0206u) == 0u, "COMPUTE_START_X/Y/Z defaults mismatch");
    check(queue.shader.at(0x0215u) == 0u, "COMPUTE_RESOURCE_LIMITS default mismatch");
    check(queue.shader.at(0x0216u) == 0xffffffffu && queue.shader.at(0x0217u) == 0xffffffffu, "COMPUTE_STATIC_THREAD_MGMT_SE0/1 defaults mismatch");
    check(queue.shader.at(0x0218u) == 0u, "COMPUTE_TMPRING_SIZE default mismatch");
    check(queue.shader.at(0x0219u) == 0xffffffffu && queue.shader.at(0x021au) == 0xffffffffu, "COMPUTE_STATIC_THREAD_MGMT_SE2/3 defaults mismatch");
    for (std::uint32_t reg = 0x0224u; reg <= 0x0228u; ++reg) {
        check(queue.shader.at(reg) == 0u, "COMPUTE_RESTART/RSRC3 default mismatch");
    }
    check(queue.shader.at(0x022au) == 0u, "COMPUTE_DISPATCH_TUNNEL default mismatch");
    for (std::uint32_t reg = 0x0240u; reg <= 0x024fu; ++reg) {
        check(queue.shader.at(reg) == 0u, "COMPUTE_USER_DATA default mismatch");
    }
}

void testAcbInitializeDefaultHardwareStateErrorsAndGrowth() {
    expectFailure([] { sceAgcAcbInitializeDefaultHardwareState(nullptr); });
    expectFailure([] { sceAgcAcbInitializeDefaultHardwareState(reinterpret_cast<CommandBuffer*>(std::uintptr_t{0x10})); });
    expectFailure([] { sceAgcAcbInitializeDefaultHardwareState(reinterpret_cast<CommandBuffer*>(std::uintptr_t{0x11})); });

    Storage tight;
    tight.buffer.cursor_down = tight.words.data() + 42u;
    expectFailure([&] { sceAgcAcbInitializeDefaultHardwareState(&tight.buffer); });
    check(tight.buffer.cursor_up == tight.words.data(), "failed allocation advanced cursor_up");
    check(tight.words[0] == 0xdeadbeefu, "failed allocation modified command buffer");

    tight.buffer.callback = &failGrowCallback;
    expectFailure([&] { sceAgcAcbInitializeDefaultHardwareState(&tight.buffer); });
    check(tight.buffer.cursor_up == tight.words.data(), "failed callback advanced cursor_up");

    std::vector<std::uint32_t> grownStorage;
    tight.buffer.callback = &growCallback;
    tight.buffer.user_data = &grownStorage;
    auto* grownPacket = sceAgcAcbInitializeDefaultHardwareState(&tight.buffer);
    check(grownPacket == grownStorage.data(), "growth callback packet pointer mismatch");
    check(static_cast<std::size_t>(tight.buffer.cursor_up - grownPacket) == 43u, "growth callback cursor mismatch");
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
        testAcbInitializeDefaultHardwareStatePackets();
        testAcbInitializeDefaultHardwareStateErrorsAndGrowth();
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
