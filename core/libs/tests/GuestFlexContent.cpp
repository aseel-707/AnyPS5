#include "prx/libSceFlexContent/libSceFlexContent.hpp"
#include "prx/libc/include/General.hpp"

#include <atomic>
#include <cstdint>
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
void RequireNotImplemented(TCall call, const std::string& expectedFunction) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        call();
    } catch (const std::runtime_error& error) {
        Require(std::string(error.what()) == expectedFunction + " not implemented");
        Require(NotImplementedCalls_nid_no_patch() == before + 1);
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

    RequireNotImplemented([] { return sceFlexContentUnknown00(); }, "sceFlexContentUnknown00");
    RequireNotImplemented([] { return sceFlexContentUnknown01(); }, "sceFlexContentUnknown01");
    RequireNotImplemented([] { return sceFlexContentMount(); }, "sceFlexContentMount");
    RequireNotImplemented([] { return sceFlexContentUnknown02(); }, "sceFlexContentUnknown02");
    RequireNotImplemented([] { return sceFlexContentGetDownloadProgress(); }, "sceFlexContentGetDownloadProgress");
    RequireNotImplemented([] { return sceFlexContentDelete(); }, "sceFlexContentDelete");
    RequireNotImplemented([] { return sceFlexContentGetLatestVersion(); }, "sceFlexContentGetLatestVersion");
    RequireNotImplemented([] { return sceFlexContentGetInstalledVersion(); }, "sceFlexContentGetInstalledVersion");
    RequireNotImplemented([] { return sceFlexContentUnknown03(); }, "sceFlexContentUnknown03");
    RequireNotImplemented([] { return sceFlexContentUnknown04(); }, "sceFlexContentUnknown04");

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
