#include "prx/libSceAgcDriver/Submit/include/Acb.hpp"
#include "prx/libSceAgcDriver/Submit/include/CommandBuffer.hpp"
#include "prx/libSceAgcDriver/Submit/include/Dcb.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libc/include/Shutdown.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

struct alignas(64) SharedState {
    volatile std::uint32_t label = 0;
    volatile std::uint32_t bufferB = 0;
    volatile std::uint32_t out = 0;
    volatile std::uint32_t done = 0;
    volatile std::uint32_t scratch[32]{};
};

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::uint64_t Addr(volatile const void* ptr) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(ptr));
}

void AppendWriteData(std::vector<std::uint32_t>& words, volatile std::uint32_t* dst, std::uint32_t value) {
    const auto addr = Addr(dst);
    words.insert(words.end(), {0xc0033700u, 0x00100200u, static_cast<std::uint32_t>(addr), static_cast<std::uint32_t>(addr >> 32u), value});
}

void AppendReleaseMem32(std::vector<std::uint32_t>& words, volatile std::uint32_t* dst, std::uint32_t value) {
    const auto addr = Addr(dst);
    words.insert(words.end(), {0xc0064900u, 0x0030c514u, 1u << 29u, static_cast<std::uint32_t>(addr), static_cast<std::uint32_t>(addr >> 32u), value, 0u, 0u});
}

void AppendWaitRegMemGe(std::vector<std::uint32_t>& words, volatile std::uint32_t* src, std::uint32_t ref) {
    const auto addr = Addr(src);
    words.insert(words.end(), {0xc0053c00u, 0x15u, static_cast<std::uint32_t>(addr), static_cast<std::uint32_t>(addr >> 32u), ref, 0xffffffffu, 0x19u});
}

void AppendCopyDataU32(std::vector<std::uint32_t>& words, volatile std::uint32_t* src, volatile std::uint32_t* dst) {
    const auto srcAddr = Addr(src);
    const auto dstAddr = Addr(dst);
    words.insert(words.end(), {0xc0044000u, 0x00000501u, static_cast<std::uint32_t>(srcAddr), static_cast<std::uint32_t>(srcAddr >> 32u), static_cast<std::uint32_t>(dstAddr), static_cast<std::uint32_t>(dstAddr >> 32u)});
}

void Submit(std::uint32_t queue, const std::vector<std::uint32_t>& words) {
    Packet packet{const_cast<std::uint32_t*>(words.data()), static_cast<std::uint32_t>(words.size()), 0, {}};
    const auto result = queue == 0 ? sceAgcDriverSubmitDcb(&packet) : sceAgcDriverSubmitAcb(queue, &packet);
    Require(result == 0, "cross-queue stale-label submission failed");
}

bool WaitUntil(volatile std::uint32_t* target, std::uint32_t expected, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (*target != expected) {
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::yield();
    }
    return true;
}

}

int main() {
    SharedState state{};
    constexpr std::uint32_t ComputeQueue = 0x24u;
    constexpr std::uint32_t Iterations = 16u;
    for (std::uint32_t iter = 1u; iter <= Iterations; ++iter) {
        const std::uint32_t expected = 0x12340000u | iter;
        state.bufferB = 0u;
        state.out = 0u;
        state.done = 0u;

        std::vector<std::uint32_t> seed;
        AppendWriteData(seed, &state.label, 19u);
        Submit(0u, seed);
        Require(WaitUntil(&state.label, 19u, std::chrono::milliseconds(5000)), "queue 0 did not land stale label 19");

        std::vector<std::uint32_t> producer;
        AppendWriteData(producer, &state.label, 0u);
        for (std::uint32_t i = 0; i < 32u; ++i) {
            AppendWriteData(producer, &state.scratch[i], iter + i);
        }
        AppendWriteData(producer, &state.bufferB, expected);
        AppendReleaseMem32(producer, &state.label, 2u);

        std::vector<std::uint32_t> consumer;
        AppendWaitRegMemGe(consumer, &state.label, 2u);
        AppendCopyDataU32(consumer, &state.bufferB, &state.out);
        AppendWriteData(consumer, &state.done, iter);

        Submit(0u, producer);
        Submit(ComputeQueue, consumer);

        Require(WaitUntil(&state.done, iter, std::chrono::milliseconds(5000)), "queue 0x24 did not complete after waiting on label");
        if (state.out != expected) {
            std::fprintf(stderr, "iteration %u: out=0x%08x expected=0x%08x label=%u bufferB=0x%08x\n", iter, state.out, expected, state.label, state.bufferB);
            LibcRunShutdown_nid_postfix();
            return 1;
        }
    }
    LibcRunShutdown_nid_postfix();
    return 0;
}
