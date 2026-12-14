#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_set>

namespace {

using StackMallocFn = std::uintptr_t (APS5_VABI*)(std::size_t);
using StackFreeFn = void (APS5_VABI*)(std::uintptr_t, std::size_t);

constexpr std::array<StackMallocFn, 11> kStackMalloc = {
    __asan_stack_malloc_0,
    __asan_stack_malloc_1,
    __asan_stack_malloc_2,
    __asan_stack_malloc_3,
    __asan_stack_malloc_4,
    __asan_stack_malloc_5,
    __asan_stack_malloc_6,
    __asan_stack_malloc_7,
    __asan_stack_malloc_8,
    __asan_stack_malloc_9,
    __asan_stack_malloc_10,
};

constexpr std::array<StackMallocFn, 11> kStackMallocAlways = {
    __asan_stack_malloc_always_0,
    __asan_stack_malloc_always_1,
    __asan_stack_malloc_always_2,
    __asan_stack_malloc_always_3,
    __asan_stack_malloc_always_4,
    __asan_stack_malloc_always_5,
    __asan_stack_malloc_always_6,
    __asan_stack_malloc_always_7,
    __asan_stack_malloc_always_8,
    __asan_stack_malloc_always_9,
    __asan_stack_malloc_always_10,
};

constexpr std::array<StackFreeFn, 11> kStackFree = {
    __asan_stack_free_0,
    __asan_stack_free_1,
    __asan_stack_free_2,
    __asan_stack_free_3,
    __asan_stack_free_4,
    __asan_stack_free_5,
    __asan_stack_free_6,
    __asan_stack_free_7,
    __asan_stack_free_8,
    __asan_stack_free_9,
    __asan_stack_free_10,
};

void ClobberErrno(std::uintptr_t, std::size_t) {
    errno = 99;
}

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "%s:%u: address sanitizer slice 4 assertion failed\n", location.file_name(), location.line());
    std::abort();
}

template<typename Fn>
bool ThrowsGuestFault(Fn&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        fn();
        return false;
    } catch (const std::runtime_error& error) {
        return std::string_view(error.what()).find("called with an input the console module faults on") != std::string_view::npos
            && NotImplementedCalls_nid_no_patch() == before;
    }
}

template<typename Fn>
bool ThrowsNotImplemented(Fn&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    try {
        fn();
        return false;
    } catch (const std::runtime_error& error) {
        return std::string_view(error.what()).find("not implemented") != std::string_view::npos
            && NotImplementedCalls_nid_no_patch() == before + 1;
    }
}

void TestSizeClasses(const std::array<StackMallocFn, 11>& allocators) {
    for (std::size_t classId = 0; classId < 11; ++classId) {
        const std::size_t expectedSize = std::size_t{64} << classId;
        const std::size_t usableBytes = expectedSize - sizeof(std::uintptr_t);

        errno = 71;
        Require(allocators[classId](expectedSize + 1) == 0);
        Require(errno == 71);

        errno = 72;
        const std::uintptr_t frame = allocators[classId](expectedSize);
        Require(errno == 72);
        Require(frame != 0);
        Require(frame % expectedSize == 0);

        std::uintptr_t flagAddrBefore = 0;
        std::memcpy(&flagAddrBefore, reinterpret_cast<const void*>(frame + expectedSize - sizeof(std::uintptr_t)), sizeof(flagAddrBefore));
        Require(flagAddrBefore != 0);
        Require(*reinterpret_cast<const std::uint8_t*>(flagAddrBefore) == 1);

        errno = 73;
        void* const fakeStack = __asan_get_current_fake_stack();
        Require(errno == 73);
        Require(fakeStack != nullptr);

        auto* bytes = reinterpret_cast<std::uint8_t*>(frame);
        std::memset(bytes, static_cast<int>(0xA0u + classId), usableBytes);
        Require(bytes[0] == static_cast<std::uint8_t>(0xA0u + classId));
        Require(bytes[usableBytes - 1] == static_cast<std::uint8_t>(0xA0u + classId));

        std::uintptr_t flagAddrAfter = 0;
        std::memcpy(&flagAddrAfter, reinterpret_cast<const void*>(frame + expectedSize - sizeof(std::uintptr_t)), sizeof(flagAddrAfter));
        Require(flagAddrAfter == flagAddrBefore);
        Require(*reinterpret_cast<const std::uint8_t*>(flagAddrAfter) == 1);

        void* beg = nullptr;
        void* end = nullptr;
        errno = 74;
        void* foundStart = __asan_addr_is_in_fake_stack(fakeStack, bytes, &beg, &end);
        Require(errno == 74);
        Require(foundStart == bytes);
        Require(beg == bytes);
        Require(end == bytes + expectedSize);

        void* begMid = nullptr;
        void* endMid = nullptr;
        void* foundMid = __asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize / 2, &begMid, &endMid);
        Require(foundMid == bytes);
        Require(begMid == bytes);
        Require(endMid == bytes + expectedSize);

        void* begLast = nullptr;
        void* endLast = nullptr;
        void* foundLast = __asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize - 1, &begLast, &endLast);
        Require(foundLast == bytes);
        Require(begLast == bytes);
        Require(endLast == bytes + expectedSize);

        void* sentinelBeg = reinterpret_cast<void*>(0x1234);
        void* sentinelEnd = reinterpret_cast<void*>(0x5678);
        Require(__asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize, &sentinelBeg, &sentinelEnd) == nullptr);
        Require(sentinelBeg == reinterpret_cast<void*>(0x1234));
        Require(sentinelEnd == reinterpret_cast<void*>(0x5678));

        errno = 75;
        kStackFree[classId](0, expectedSize);
        Require(errno == 75);

        errno = 76;
        kStackFree[classId](frame, expectedSize);
        Require(errno == 76);

        Require(__asan_addr_is_in_fake_stack(fakeStack, bytes, &sentinelBeg, &sentinelEnd) == nullptr);

        const std::uintptr_t zeroFrame = allocators[classId](0);
        Require(zeroFrame != 0);
        void* zeroBeg = nullptr;
        void* zeroEnd = nullptr;
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(zeroFrame), &zeroBeg, &zeroEnd)
            == reinterpret_cast<void*>(zeroFrame));
        Require(static_cast<std::byte*>(zeroEnd) - static_cast<std::byte*>(zeroBeg) == static_cast<std::ptrdiff_t>(expectedSize));
        kStackFree[classId](zeroFrame, 0);
    }
}

void TestIntrospectionAndFaults() {
    const std::uintptr_t frame = __asan_stack_malloc_2(200);
    Require(frame != 0);
    void* const fakeStack = __asan_get_current_fake_stack();
    Require(fakeStack != nullptr);
    auto* const ptr = reinterpret_cast<void*>(frame + 16);

    Require(__asan_addr_is_in_fake_stack(nullptr, ptr, nullptr, nullptr) == nullptr);
    Require(__asan_addr_is_in_fake_stack(reinterpret_cast<void*>(0x10), ptr, nullptr, nullptr) == nullptr);
    Require(__asan_addr_is_in_fake_stack(fakeStack, nullptr, nullptr, nullptr) == nullptr);

    int stackLocal = 42;
    Require(__asan_addr_is_in_fake_stack(fakeStack, &stackLocal, nullptr, nullptr) == nullptr);

    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, nullptr) == reinterpret_cast<void*>(frame));

    void* onlyBeg = nullptr;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, &onlyBeg, nullptr) == reinterpret_cast<void*>(frame));
    Require(onlyBeg == reinterpret_cast<void*>(frame));

    void* onlyEnd = nullptr;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, &onlyEnd) == reinterpret_cast<void*>(frame));
    Require(onlyEnd == reinterpret_cast<void*>(frame + 256));

    auto* const invalidOut = reinterpret_cast<void**>(0x10);
    errno = 81;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, invalidOut, nullptr);
    }));
    Require(errno == 81);

    void* untouchedBeg = reinterpret_cast<void*>(0xBEEF);
    errno = 82;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &untouchedBeg, invalidOut);
    }));
    Require(errno == 82);
    Require(untouchedBeg == reinterpret_cast<void*>(0xBEEF));

    errno = 83;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, invalidOut, invalidOut);
    }));
    Require(errno == 83);

    __asan_stack_free_2(frame, 200);
}

void TestDestroyAndRecreate() {
    const std::uintptr_t leaked1 = __asan_stack_malloc_0(32);
    const std::uintptr_t leaked2 = __asan_stack_malloc_always_4(512);
    Require(leaked1 != 0 && leaked2 != 0);
    void* const oldFakeStack = __asan_get_current_fake_stack();
    Require(oldFakeStack != nullptr);

    errno = 84;
    __asan_destroy_fake_stack();
    Require(errno == 84);

    Require(__asan_get_current_fake_stack() == nullptr);
    Require(__asan_addr_is_in_fake_stack(oldFakeStack, reinterpret_cast<void*>(leaked1), nullptr, nullptr) == nullptr);
    Require(__asan_addr_is_in_fake_stack(oldFakeStack, reinterpret_cast<void*>(leaked2), nullptr, nullptr) == nullptr);

    errno = 85;
    __asan_destroy_fake_stack();
    Require(errno == 85);
    Require(__asan_get_current_fake_stack() == nullptr);

    const std::uintptr_t fresh = __asan_stack_malloc_1(100);
    Require(fresh != 0);
    void* const newFakeStack = __asan_get_current_fake_stack();
    Require(newFakeStack != nullptr);
    void* beg = nullptr;
    void* end = nullptr;
    Require(__asan_addr_is_in_fake_stack(newFakeStack, reinterpret_cast<void*>(fresh + 8), &beg, &end)
        == reinterpret_cast<void*>(fresh));
    Require(beg == reinterpret_cast<void*>(fresh));
    Require(end == reinterpret_cast<void*>(fresh + 128));
    __asan_stack_free_1(fresh, 100);
    __asan_destroy_fake_stack();
}

void TestMultiThreadedIsolation() {
    const std::uintptr_t mainFrame = __asan_stack_malloc_3(300);
    Require(mainFrame != 0);
    void* const mainFakeStack = __asan_get_current_fake_stack();
    Require(mainFakeStack != nullptr);

    std::atomic<void*> workerFakeStack{nullptr};
    std::atomic<std::uintptr_t> workerFrame{0};
    std::atomic<bool> workerReady{false};
    std::atomic<bool> mainDoneChecking{false};

    std::thread worker([&] {
        Require(__asan_get_current_fake_stack() == nullptr);
        const std::uintptr_t frame = __asan_stack_malloc_always_5(1500);
        Require(frame != 0);
        void* const fs = __asan_get_current_fake_stack();
        Require(fs != nullptr);
        Require(fs != mainFakeStack);
        Require(__asan_addr_is_in_fake_stack(fs, reinterpret_cast<void*>(mainFrame), nullptr, nullptr) == nullptr);
        Require(__asan_addr_is_in_fake_stack(mainFakeStack, reinterpret_cast<void*>(mainFrame), nullptr, nullptr)
            == reinterpret_cast<void*>(mainFrame));

        workerFrame.store(frame, std::memory_order_release);
        workerFakeStack.store(fs, std::memory_order_release);
        workerReady.store(true, std::memory_order_release);

        while (!mainDoneChecking.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    });

    while (!workerReady.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    void* const wfs = workerFakeStack.load(std::memory_order_acquire);
    const std::uintptr_t wframe = workerFrame.load(std::memory_order_acquire);
    Require(wfs != nullptr && wframe != 0);
    Require(__asan_addr_is_in_fake_stack(mainFakeStack, reinterpret_cast<void*>(wframe), nullptr, nullptr) == nullptr);
    void* wbeg = nullptr;
    void* wend = nullptr;
    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe + 100), &wbeg, &wend)
        == reinterpret_cast<void*>(wframe));
    Require(wbeg == reinterpret_cast<void*>(wframe));
    Require(wend == reinterpret_cast<void*>(wframe + 2048));

    __asan_stack_free_5(wframe, 1500);
    wbeg = nullptr;
    wend = nullptr;
    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe + 100), &wbeg, &wend)
        == reinterpret_cast<void*>(wframe));
    Require(wbeg == reinterpret_cast<void*>(wframe));
    Require(wend == reinterpret_cast<void*>(wframe + 2048));

    mainDoneChecking.store(true, std::memory_order_release);
    worker.join();

    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe), nullptr, nullptr) == nullptr);

    __asan_stack_free_3(mainFrame, 300);
    __asan_destroy_fake_stack();
}

void TestReleaseFlagSlot(const std::array<StackMallocFn, 11>& allocators) {
    std::array<std::uintptr_t, 11> liveFrames{};
    std::array<std::uintptr_t, 11> liveFlags{};
    for (std::size_t classId = 0; classId < 11; ++classId) {
        const std::size_t frameSize = std::size_t{64} << classId;
        const std::uintptr_t frame = allocators[classId](frameSize);
        Require(frame != 0);
        Require(frame % frameSize == 0);

        std::uintptr_t flagAddr = 0;
        std::memcpy(&flagAddr, reinterpret_cast<const void*>(frame + frameSize - sizeof(std::uintptr_t)), sizeof(flagAddr));
        Require(flagAddr != 0);

        auto* flagPtr = reinterpret_cast<std::uint8_t*>(flagAddr);
        Require(*flagPtr == 1);

        for (std::size_t prev = 0; prev < classId; ++prev) {
            Require(liveFlags[prev] != flagAddr);
        }
        liveFrames[classId] = frame;
        liveFlags[classId] = flagAddr;
    }

    for (std::size_t classId = 0; classId < 11; ++classId) {
        auto* flagPtr = reinterpret_cast<std::uint8_t*>(liveFlags[classId]);
        Require(*flagPtr == 1);
        *flagPtr = 0;
        Require(*flagPtr == 0);
        const std::size_t frameSize = std::size_t{64} << classId;
        kStackFree[classId](liveFrames[classId], frameSize);
    }

    const std::uintptr_t destroyedFrame = allocators[0](32);
    Require(destroyedFrame != 0);
    std::uintptr_t destroyedFlagAddr = 0;
    std::memcpy(&destroyedFlagAddr, reinterpret_cast<const void*>(destroyedFrame + 64 - sizeof(std::uintptr_t)), sizeof(destroyedFlagAddr));
    Require(destroyedFlagAddr != 0);
    auto* destroyedFlagPtr = reinterpret_cast<std::uint8_t*>(destroyedFlagAddr);
    Require(*destroyedFlagPtr == 1);
    *destroyedFlagPtr = 0;
    Require(*destroyedFlagPtr == 0);
    __asan_destroy_fake_stack();
}

void TestClearedFlagReclamationAndReuse(const std::array<StackMallocFn, 11>& allocators) {
    const std::uintptr_t liveFrame = allocators[0](32);
    Require(liveFrame != 0);
    std::uintptr_t liveFlagAddr = 0;
    std::memcpy(&liveFlagAddr, reinterpret_cast<const void*>(liveFrame + 64 - sizeof(std::uintptr_t)), sizeof(liveFlagAddr));
    Require(liveFlagAddr != 0);
    Require(*reinterpret_cast<const std::uint8_t*>(liveFlagAddr) == 1);

    void* const fakeStack = __asan_get_current_fake_stack();
    Require(fakeStack != nullptr);

    std::unordered_set<std::uintptr_t> distinctSameClass;
    for (std::size_t iter = 0; iter < 200; ++iter) {
        const std::uintptr_t frame = allocators[0](64);
        Require(frame != 0);
        Require(frame != liveFrame);
        distinctSameClass.insert(frame);

        void* liveBeg = nullptr;
        void* liveEnd = nullptr;
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(frame + 8), &liveBeg, &liveEnd)
            == reinterpret_cast<void*>(frame));
        Require(liveBeg == reinterpret_cast<void*>(frame));
        Require(liveEnd == reinterpret_cast<void*>(frame + 64));

        std::uintptr_t flagAddr = 0;
        std::memcpy(&flagAddr, reinterpret_cast<const void*>(frame + 64 - sizeof(std::uintptr_t)), sizeof(flagAddr));
        Require(flagAddr != 0);
        auto* flagPtr = reinterpret_cast<std::uint8_t*>(flagAddr);
        Require(*flagPtr == 1);
        *flagPtr = 0;

        void* sentinelBeg = reinterpret_cast<void*>(0x1357);
        void* sentinelEnd = reinterpret_cast<void*>(0x2468);
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(frame + 8), &sentinelBeg, &sentinelEnd)
            == nullptr);
        Require(sentinelBeg == reinterpret_cast<void*>(0x1357));
        Require(sentinelEnd == reinterpret_cast<void*>(0x2468));
    }
    Require(distinctSameClass.size() <= 4);
    Require(*reinterpret_cast<const std::uint8_t*>(liveFlagAddr) == 1);
    Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(liveFrame), nullptr, nullptr)
        == reinterpret_cast<void*>(liveFrame));

    std::uintptr_t prevFrame = 0;
    for (std::size_t iter = 0; iter < 64; ++iter) {
        const std::size_t classId = 1 + (iter % 4);
        const std::size_t frameSize = std::size_t{64} << classId;
        const std::uintptr_t frame = allocators[classId](frameSize);
        Require(frame != 0);
        Require(frame != liveFrame);
        if (prevFrame != 0) {
            Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(prevFrame), nullptr, nullptr) == nullptr);
        }

        std::uintptr_t flagAddr = 0;
        std::memcpy(&flagAddr, reinterpret_cast<const void*>(frame + frameSize - sizeof(std::uintptr_t)), sizeof(flagAddr));
        Require(flagAddr != 0);
        auto* flagPtr = reinterpret_cast<std::uint8_t*>(flagAddr);
        Require(*flagPtr == 1);
        *flagPtr = 0;
        prevFrame = frame;
    }

    Require(*reinterpret_cast<const std::uint8_t*>(liveFlagAddr) == 1);
    Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(liveFrame), nullptr, nullptr)
        == reinterpret_cast<void*>(liveFrame));

    __asan_stack_free_0(liveFrame, 32);
    __asan_destroy_fake_stack();
}

}

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);

    Require(__asan_get_current_fake_stack() == nullptr);
    errno = 61;
    __asan_destroy_fake_stack();
    Require(errno == 61);

    TestSizeClasses(kStackMalloc);
    TestSizeClasses(kStackMallocAlways);
    TestReleaseFlagSlot(kStackMalloc);
    TestReleaseFlagSlot(kStackMallocAlways);
    TestClearedFlagReclamationAndReuse(kStackMalloc);
    TestClearedFlagReclamationAndReuse(kStackMallocAlways);
    TestIntrospectionAndFaults();
    TestDestroyAndRecreate();
    TestMultiThreadedIsolation();

    Require(ThrowsNotImplemented([] { (void)__asan_handle_no_return(); }));

    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    return 0;
}
