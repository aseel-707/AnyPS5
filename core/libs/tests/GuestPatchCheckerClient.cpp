#include "prx/libScePatchCheckerClient/libScePatchCheckerClient.hpp"

#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

constexpr int kAlreadyInitialized = static_cast<int>(0x80182401u);
constexpr int kNotInitialized = static_cast<int>(0x80182402u);

void Require(bool value) {
    if (!value) std::abort();
}

void RequireServiceExportsNotInitialized() {
    Require(scePatchCheckerCancel() == kNotInitialized);
    Require(scePatchCheckerCheckPatch() == kNotInitialized);
    Require(scePatchCheckerCreateHandler() == kNotInitialized);
    Require(scePatchCheckerDestroyHandler() == kNotInitialized);
    Require(scePatchCheckerDisableAutoDownload() == kNotInitialized);
    Require(scePatchCheckerEnableAutoDownload() == kNotInitialized);
    Require(scePatchCheckerGetApplicableTick() == kNotInitialized);
    Require(scePatchCheckerGetPackageInfo() == kNotInitialized);
    Require(scePatchCheckerRequestCheckPatch() == kNotInitialized);
    Require(scePatchCheckerRequestCheckPatchByType() == kNotInitialized);
}

void TestConcurrentInitialize() {
    constexpr int kThreads = 8;
    constexpr int kRounds = 16;

    for (int round = 0; round < kRounds; ++round) {
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> succeeded{0};
        std::atomic<int> alreadyInitialized{0};
        std::vector<std::thread> threads;
        threads.reserve(kThreads);

        for (int index = 0; index < kThreads; ++index) {
            threads.emplace_back([&]() {
                ready.fetch_add(1, std::memory_order_release);
                while (!go.load(std::memory_order_acquire)) {
                }
                const int result = scePatchCheckerInitialize();
                if (result == 0) {
                    succeeded.fetch_add(1, std::memory_order_relaxed);
                } else if (result == kAlreadyInitialized) {
                    alreadyInitialized.fetch_add(1, std::memory_order_relaxed);
                } else {
                    std::abort();
                }
            });
        }

        while (ready.load(std::memory_order_acquire) < kThreads) {
        }
        go.store(true, std::memory_order_release);

        for (std::thread& thread : threads) {
            thread.join();
        }

        Require(succeeded.load(std::memory_order_relaxed) == 1);
        Require(alreadyInitialized.load(std::memory_order_relaxed) == kThreads - 1);
        Require(scePatchCheckerInitialize() == kAlreadyInitialized);
        Require(scePatchCheckerTerminate() == 0);
    }
}

} // namespace

int main() {
    for (int call = 0; call < 2; ++call) {
        RequireServiceExportsNotInitialized();
        Require(scePatchCheckerTerminate() == 0);
    }

    Require(scePatchCheckerInitialize() == 0);
    Require(scePatchCheckerInitialize() == kAlreadyInitialized);
    Require(scePatchCheckerInitialize() == kAlreadyInitialized);
    RequireServiceExportsNotInitialized();

    Require(scePatchCheckerTerminate() == 0);
    Require(scePatchCheckerTerminate() == 0);
    RequireServiceExportsNotInitialized();

    Require(scePatchCheckerInitialize() == 0);
    Require(scePatchCheckerInitialize() == kAlreadyInitialized);
    Require(scePatchCheckerTerminate() == 0);

    TestConcurrentInitialize();

    RequireServiceExportsNotInitialized();
    Require(scePatchCheckerTerminate() == 0);
    return 0;
}
