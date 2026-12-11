#include "prx/libSceFlexContent/libSceFlexContent.hpp"

#include <atomic>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int ErrorNotInitialized = static_cast<int>(0x81B60001u);
constexpr int ErrorAlreadyInitialized = static_cast<int>(0x81B60002u);

void Require(bool value) {
    if (!value) std::abort();
}

template <typename TCall>
void RequireServiceUnavailable(TCall call, const std::string& expectedPrefix) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        Require(std::string(error.what()) == expectedPrefix + ": IPMI service unavailable");
        return;
    }
    std::abort();
}

void CheckAllReturnNotInitialized() {
    for (int call = 0; call < 2; ++call) {
        Require(sceFlexContentTerminate() == ErrorNotInitialized);
        Require(sceFlexContentUnknown00() == ErrorNotInitialized);
        Require(sceFlexContentUnknown01() == ErrorNotInitialized);
        Require(sceFlexContentMount() == ErrorNotInitialized);
        Require(sceFlexContentUnknown02() == ErrorNotInitialized);
        Require(sceFlexContentGetDownloadProgress() == ErrorNotInitialized);
        Require(sceFlexContentDelete() == ErrorNotInitialized);
        Require(sceFlexContentGetLatestVersion() == ErrorNotInitialized);
        Require(sceFlexContentGetInstalledVersion() == ErrorNotInitialized);
        Require(sceFlexContentUnknown03() == ErrorNotInitialized);
        Require(sceFlexContentUnknown04() == ErrorNotInitialized);
    }
}

void CheckLifecycle() {
    Require(sceFlexContentInitialize() == 0);
    Require(sceFlexContentInitialize() == ErrorAlreadyInitialized);

    RequireServiceUnavailable([] { return sceFlexContentUnknown00(); }, "7n4PI+iTKws");
    RequireServiceUnavailable([] { return sceFlexContentUnknown01(); }, "bgXJD9PYROo");
    RequireServiceUnavailable([] { return sceFlexContentMount(); }, "sceFlexContentMount");
    RequireServiceUnavailable([] { return sceFlexContentUnknown02(); }, "EP5ByjgbB2Y");
    RequireServiceUnavailable([] { return sceFlexContentGetDownloadProgress(); }, "sceFlexContentGetDownloadProgress");
    RequireServiceUnavailable([] { return sceFlexContentDelete(); }, "sceFlexContentDelete");
    RequireServiceUnavailable([] { return sceFlexContentGetLatestVersion(); }, "sceFlexContentGetLatestVersion");
    RequireServiceUnavailable([] { return sceFlexContentGetInstalledVersion(); }, "sceFlexContentGetInstalledVersion");
    RequireServiceUnavailable([] { return sceFlexContentUnknown03(); }, "TNwR02XaltA");
    RequireServiceUnavailable([] { return sceFlexContentUnknown04(); }, "EQWWghng4OI");

    Require(sceFlexContentTerminate() == 0);
    Require(sceFlexContentTerminate() == ErrorNotInitialized);

    CheckAllReturnNotInitialized();

    Require(sceFlexContentInitialize() == 0);
    Require(sceFlexContentTerminate() == 0);
}

void CheckConcurrentInitialize() {
    constexpr int threadCount = 8;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> succeeded{0};
    std::atomic<int> alreadyInitialized{0};
    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (int index = 0; index < threadCount; ++index) {
        threads.emplace_back([&] {
            ready.fetch_add(1, std::memory_order_acq_rel);
            while (!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            const int result = sceFlexContentInitialize();
            if (result == 0) {
                succeeded.fetch_add(1, std::memory_order_relaxed);
            } else if (result == ErrorAlreadyInitialized) {
                alreadyInitialized.fetch_add(1, std::memory_order_relaxed);
            } else {
                std::abort();
            }
        });
    }
    while (ready.load(std::memory_order_acquire) < threadCount) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);
    for (auto& thread : threads) {
        thread.join();
    }
    Require(succeeded.load() == 1);
    Require(alreadyInitialized.load() == threadCount - 1);
    Require(sceFlexContentTerminate() == 0);
    Require(sceFlexContentTerminate() == ErrorNotInitialized);
}

} // namespace

int main() {
    CheckAllReturnNotInitialized();
    CheckLifecycle();
    CheckConcurrentInitialize();
    return 0;
}
