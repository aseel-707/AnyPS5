#include "prx/libSceAddressSanitizer/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestErrno.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libkernel/Pthread/include/Cancel.hpp"
#include "prx/libkernel/Pthread/include/Pthread.hpp"
#include "prx/libkernel/Pthread/include/ThreadLifecycle.hpp"
#include "prx/libkernel/include/Api.hpp"
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_set>

extern "C" int GuestThreadStackSlotState_nid_no_patch(const void* pointer, std::size_t bytes);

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

struct GuestPtrPair {
    void** slots = nullptr;

    GuestPtrPair(void* first = nullptr, void* second = nullptr) {
        slots = static_cast<void**>(GuestHeap::GuestHeapAllocate_nid_postfix(sizeof(void*) * 2));
        Require(slots != nullptr);
        Reset(first, second);
    }

    ~GuestPtrPair() {
        if (slots != nullptr) GuestHeap::GuestHeapFree_nid_postfix(slots);
    }

    GuestPtrPair(const GuestPtrPair&) = delete;
    GuestPtrPair& operator=(const GuestPtrPair&) = delete;

    void Reset(void* first = nullptr, void* second = nullptr) {
        slots[0] = first;
        slots[1] = second;
    }

    void** First() const { return &slots[0]; }
    void** Second() const { return &slots[1]; }
    void* ReadFirst() const { return slots[0]; }
    void* ReadSecond() const { return slots[1]; }
};

void TestSizeClasses(const std::array<StackMallocFn, 11>& allocators) {
    GuestPtrPair out;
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

        out.Reset();
        errno = 74;
        void* foundStart = __asan_addr_is_in_fake_stack(fakeStack, bytes, out.First(), out.Second());
        Require(errno == 74);
        Require(foundStart == bytes);
        Require(out.ReadFirst() == bytes);
        Require(out.ReadSecond() == bytes + expectedSize);

        out.Reset();
        void* foundMid = __asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize / 2, out.First(), out.Second());
        Require(foundMid == bytes);
        Require(out.ReadFirst() == bytes);
        Require(out.ReadSecond() == bytes + expectedSize);

        out.Reset();
        void* foundLast = __asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize - 1, out.First(), out.Second());
        Require(foundLast == bytes);
        Require(out.ReadFirst() == bytes);
        Require(out.ReadSecond() == bytes + expectedSize);

        out.Reset(reinterpret_cast<void*>(0x1234), reinterpret_cast<void*>(0x5678));
        Require(__asan_addr_is_in_fake_stack(fakeStack, bytes + expectedSize, out.First(), out.Second()) == nullptr);
        Require(out.ReadFirst() == reinterpret_cast<void*>(0x1234));
        Require(out.ReadSecond() == reinterpret_cast<void*>(0x5678));

        errno = 75;
        kStackFree[classId](0, expectedSize);
        Require(errno == 75);

        errno = 76;
        kStackFree[classId](frame, expectedSize);
        Require(errno == 76);

        Require(__asan_addr_is_in_fake_stack(fakeStack, bytes, out.First(), out.Second()) == nullptr);

        const std::uintptr_t zeroFrame = allocators[classId](0);
        Require(zeroFrame != 0);
        out.Reset();
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(zeroFrame), out.First(), out.Second())
            == reinterpret_cast<void*>(zeroFrame));
        Require(static_cast<std::byte*>(out.ReadSecond()) - static_cast<std::byte*>(out.ReadFirst()) == static_cast<std::ptrdiff_t>(expectedSize));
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

    GuestPtrPair out;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, out.First(), nullptr) == reinterpret_cast<void*>(frame));
    Require(out.ReadFirst() == reinterpret_cast<void*>(frame));

    out.Reset();
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, out.Second()) == reinterpret_cast<void*>(frame));
    Require(out.ReadSecond() == reinterpret_cast<void*>(frame + 256));

    auto* const invalidOut = reinterpret_cast<void**>(0x10);
    errno = 81;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, invalidOut, nullptr);
    }));
    Require(errno == 81);

    out.Reset(reinterpret_cast<void*>(0xBEEF), reinterpret_cast<void*>(0xDEAD));
    errno = 82;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, out.First(), invalidOut);
    }));
    Require(errno == 82);
    Require(out.ReadFirst() == reinterpret_cast<void*>(0xBEEF));

    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, invalidOut, out.Second());
    }));
    Require(out.ReadSecond() == reinterpret_cast<void*>(0xDEAD));

    errno = 83;
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, invalidOut, invalidOut);
    }));
    Require(errno == 83);

    void* hostStackBeg = reinterpret_cast<void*>(0xCAFE);
    void* hostStackEnd = reinterpret_cast<void*>(0xD00D);
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &hostStackBeg, nullptr);
    }));
    Require(hostStackBeg == reinterpret_cast<void*>(0xCAFE));

    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, &hostStackEnd);
    }));
    Require(hostStackEnd == reinterpret_cast<void*>(0xD00D));

    out.Reset(reinterpret_cast<void*>(0x1111), reinterpret_cast<void*>(0x2222));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, out.First(), &hostStackEnd);
    }));
    Require(out.ReadFirst() == reinterpret_cast<void*>(0x1111));
    Require(hostStackEnd == reinterpret_cast<void*>(0xD00D));

    auto hostHeapBeg = std::make_unique<void*>(reinterpret_cast<void*>(0xF00D));
    auto hostHeapEnd = std::make_unique<void*>(reinterpret_cast<void*>(0xBAAD));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, hostHeapBeg.get(), out.Second());
    }));
    Require(*hostHeapBeg == reinterpret_cast<void*>(0xF00D));
    Require(out.ReadSecond() == reinterpret_cast<void*>(0x2222));

    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, out.First(), hostHeapEnd.get());
    }));
    Require(out.ReadFirst() == reinterpret_cast<void*>(0x1111));
    Require(*hostHeapEnd == reinterpret_cast<void*>(0xBAAD));

    void* const roPage = GuestArena::GuestArenaAllocate_nid_postfix(0x10000, 0x10000);
    Require(roPage != nullptr);
    GuestArena::GuestArenaCommit_nid_postfix(roPage, 0x10000, 0x04u, 0x10000);
    auto** roSlot = static_cast<void**>(roPage);
    *roSlot = reinterpret_cast<void*>(0x7777);
    GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(roPage), 0x10000, 0x02u);

    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, roSlot, nullptr);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, roSlot);
    }));
    out.Reset(reinterpret_cast<void*>(0x3333), nullptr);
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, out.First(), roSlot);
    }));
    Require(out.ReadFirst() == reinterpret_cast<void*>(0x3333));

    GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(roPage), 0x10000, 0x04u);
    Require(*roSlot == reinterpret_cast<void*>(0x7777));
    GuestArena::GuestArenaRelease_nid_postfix(roPage, 0x10000);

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
    GuestPtrPair out;
    Require(__asan_addr_is_in_fake_stack(newFakeStack, reinterpret_cast<void*>(fresh + 8), out.First(), out.Second())
        == reinterpret_cast<void*>(fresh));
    Require(out.ReadFirst() == reinterpret_cast<void*>(fresh));
    Require(out.ReadSecond() == reinterpret_cast<void*>(fresh + 128));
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
    GuestPtrPair wout;
    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe + 100), wout.First(), wout.Second())
        == reinterpret_cast<void*>(wframe));
    Require(wout.ReadFirst() == reinterpret_cast<void*>(wframe));
    Require(wout.ReadSecond() == reinterpret_cast<void*>(wframe + 2048));

    __asan_stack_free_5(wframe, 1500);
    wout.Reset();
    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe + 100), wout.First(), wout.Second())
        == reinterpret_cast<void*>(wframe));
    Require(wout.ReadFirst() == reinterpret_cast<void*>(wframe));
    Require(wout.ReadSecond() == reinterpret_cast<void*>(wframe + 2048));

    mainDoneChecking.store(true, std::memory_order_release);
    worker.join();

    Require(__asan_addr_is_in_fake_stack(wfs, reinterpret_cast<void*>(wframe), nullptr, nullptr) == nullptr);

    __asan_stack_free_3(mainFrame, 300);
    __asan_destroy_fake_stack();
}

struct PeerGuestStackState {
    std::atomic<void**> peerSlot{nullptr};
    std::atomic<bool> ready{false};
    std::atomic<bool> done{false};
};

void* APS5_VABI PeerGuestStackWorker(void* arg) {
    auto* state = static_cast<PeerGuestStackState*>(arg);
    void* peerLocal = reinterpret_cast<void*>(0x6666);
    Require(GuestThreadStackSlotState_nid_no_patch(&peerLocal, sizeof(peerLocal)) == 1);
    state->peerSlot.store(&peerLocal, std::memory_order_release);
    state->ready.store(true, std::memory_order_release);
    while (!state->done.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    Require(peerLocal == reinterpret_cast<void*>(0x6666));
    return nullptr;
}

struct GuestStackOutputResult {
    PeerGuestStackState* peer = nullptr;
    std::atomic<bool> completed{false};
    std::atomic<const void*> observedSlot{nullptr};
};

void* APS5_VABI GuestStackOutputWorker(void* arg) {
    auto* result = static_cast<GuestStackOutputResult*>(arg);
    const std::uintptr_t frame = __asan_stack_malloc_2(200);
    Require(frame != 0);
    void* const fakeStack = __asan_get_current_fake_stack();
    Require(fakeStack != nullptr);
    auto* const ptr = reinterpret_cast<void*>(frame + 16);

    void* stackBeg = nullptr;
    void* stackEnd = nullptr;
    Require(GuestThreadStackSlotState_nid_no_patch(&stackBeg, sizeof(stackBeg)) == 1);
    Require(GuestThreadStackSlotState_nid_no_patch(&stackEnd, sizeof(stackEnd)) == 1);
    result->observedSlot.store(&stackBeg, std::memory_order_release);

    errno = 86;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, &stackEnd) == reinterpret_cast<void*>(frame));
    Require(errno == 86);
    Require(stackBeg == reinterpret_cast<void*>(frame));
    Require(stackEnd == reinterpret_cast<void*>(frame + 256));

    stackBeg = nullptr;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, nullptr) == reinterpret_cast<void*>(frame));
    Require(stackBeg == reinterpret_cast<void*>(frame));

    stackEnd = nullptr;
    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, nullptr, &stackEnd) == reinterpret_cast<void*>(frame));
    Require(stackEnd == reinterpret_cast<void*>(frame + 256));

    stackBeg = reinterpret_cast<void*>(0x4444);
    auto* const invalidOut = reinterpret_cast<void**>(0x10);
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, invalidOut);
    }));
    Require(stackBeg == reinterpret_cast<void*>(0x4444));

    auto hostHeapOut = std::make_unique<void*>(reinterpret_cast<void*>(0x5555));
    Require(GuestThreadStackSlotState_nid_no_patch(hostHeapOut.get(), sizeof(*hostHeapOut)) == 0);
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, hostHeapOut.get());
    }));
    Require(stackBeg == reinterpret_cast<void*>(0x4444));
    Require(*hostHeapOut == reinterpret_cast<void*>(0x5555));

    while (!result->peer->ready.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    void** const peerSlot = result->peer->peerSlot.load(std::memory_order_acquire);
    Require(peerSlot != nullptr);
    Require(GuestThreadStackSlotState_nid_no_patch(peerSlot, sizeof(void*)) == 2);
    void* peerCopy = nullptr;
    Require(ThrowsGuestFault([&] {
        (void)__asan_memcpy(&peerCopy, peerSlot, sizeof(peerCopy));
    }));
    Require(ThrowsGuestFault([&] {
        __sanitizer_unaligned_store64(peerSlot, 0x1122334455667788ULL);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, peerSlot, nullptr);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, peerSlot);
    }));
    Require(stackBeg == reinterpret_cast<void*>(0x4444));

    const auto entryFrameBase = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    auto* const returnAddrSlot = reinterpret_cast<void**>(entryFrameBase + sizeof(void*));
    auto* const hostAboveSlot = reinterpret_cast<void**>(entryFrameBase + 2 * sizeof(void*));
    auto* const straddleSlot = reinterpret_cast<void**>(entryFrameBase + sizeof(void*) / 2);

    std::uintptr_t returnAddrBefore = 0;
    std::uintptr_t hostAboveBefore = 0;
    std::memcpy(&returnAddrBefore, returnAddrSlot, sizeof(returnAddrBefore));
    std::memcpy(&hostAboveBefore, hostAboveSlot, sizeof(hostAboveBefore));

    Require(GuestThreadStackSlotState_nid_no_patch(returnAddrSlot, sizeof(void*)) == 2);
    Require(GuestThreadStackSlotState_nid_no_patch(hostAboveSlot, sizeof(void*)) == 2);
    Require(GuestThreadStackSlotState_nid_no_patch(straddleSlot, sizeof(void*)) == 2);

    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, hostAboveSlot, nullptr);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, &stackBeg, hostAboveSlot);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, returnAddrSlot, nullptr);
    }));
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, straddleSlot, nullptr);
    }));

    std::uintptr_t returnAddrAfter = 0;
    std::uintptr_t hostAboveAfter = 0;
    std::memcpy(&returnAddrAfter, returnAddrSlot, sizeof(returnAddrAfter));
    std::memcpy(&hostAboveAfter, hostAboveSlot, sizeof(hostAboveAfter));
    Require(returnAddrAfter == returnAddrBefore);
    Require(hostAboveAfter == hostAboveBefore);
    Require(stackBeg == reinterpret_cast<void*>(0x4444));

    __asan_stack_free_2(frame, 200);
    __asan_destroy_fake_stack();
    result->completed.store(true, std::memory_order_release);
    return nullptr;
}

struct KeyDtorStackState {
    PthreadKey key = 0;
    std::atomic<bool> inDtor{false};
    std::atomic<bool> allowDtorExit{false};
    std::atomic<bool> completed{false};
    std::atomic<void*> stackPage{nullptr};
    std::atomic<const void*> observedSlot{nullptr};
};

constexpr std::uint64_t kStackPageSentinel = 0x5A5AA5A5DEADBEEFULL;

void APS5_VABI KeyDtorStackOutput(void* arg) {
    auto* state = static_cast<KeyDtorStackState*>(arg);
    const std::uintptr_t frame = __asan_stack_malloc_1(100);
    Require(frame != 0);
    void* const fakeStack = __asan_get_current_fake_stack();
    Require(fakeStack != nullptr);
    auto* const ptr = reinterpret_cast<void*>(frame + 8);

    void* dtorBeg = nullptr;
    void* dtorEnd = nullptr;
    Require(GuestThreadStackSlotState_nid_no_patch(&dtorBeg, sizeof(dtorBeg)) == 1);
    Require(GuestThreadStackSlotState_nid_no_patch(&dtorEnd, sizeof(dtorEnd)) == 1);
    state->observedSlot.store(&dtorBeg, std::memory_order_release);

    Require(__asan_addr_is_in_fake_stack(fakeStack, ptr, &dtorBeg, &dtorEnd) == reinterpret_cast<void*>(frame));
    Require(dtorBeg == reinterpret_cast<void*>(frame));
    Require(dtorEnd == reinterpret_cast<void*>(frame + 128));

    const auto dtorFrameBase = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    auto* const hostAboveSlot = reinterpret_cast<void**>(dtorFrameBase + 2 * sizeof(void*));
    Require(GuestThreadStackSlotState_nid_no_patch(hostAboveSlot, sizeof(void*)) == 2);
    Require(ThrowsGuestFault([&] {
        (void)__asan_addr_is_in_fake_stack(fakeStack, ptr, hostAboveSlot, nullptr);
    }));

    void* const page = state->stackPage.load(std::memory_order_acquire);
    Require(page != nullptr);
    Require(reinterpret_cast<std::uintptr_t>(page) + 0x4000 < reinterpret_cast<std::uintptr_t>(&dtorBeg));
    std::uint64_t sentinelBefore = 0;
    std::memcpy(&sentinelBefore, page, sizeof(sentinelBefore));
    Require(sentinelBefore == kStackPageSentinel);

    state->inDtor.store(true, std::memory_order_release);
    while (!state->allowDtorExit.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    std::uint64_t sentinelAfter = 0;
    std::memcpy(&sentinelAfter, page, sizeof(sentinelAfter));
    Require(sentinelAfter == kStackPageSentinel);

    __asan_stack_free_1(frame, 100);
    __asan_destroy_fake_stack();
    state->completed.store(true, std::memory_order_release);
}

void* APS5_VABI KeyDtorOwnerWorker(void* arg) {
    auto* state = static_cast<KeyDtorStackState*>(arg);
    PthreadAttr attr = nullptr;
    Require(scePthreadAttrInit(&attr) == 0);
    Require(scePthreadAttrGet(scePthreadSelf(), &attr) == 0);
    void* stackAddress = nullptr;
    std::size_t stackSize = 0;
    Require(scePthreadAttrGetstack(&attr, &stackAddress, &stackSize) == 0);
    Require(scePthreadAttrDestroy(&attr) == 0);
    const auto alignedPage = (reinterpret_cast<std::uintptr_t>(stackAddress) + 0x3FFF) & ~std::uintptr_t{0x3FFF};
    Require(alignedPage + 0x4000 <= reinterpret_cast<std::uintptr_t>(stackAddress) + stackSize);
    auto* const page = reinterpret_cast<void*>(alignedPage);
    const std::uint64_t sentinel = kStackPageSentinel;
    std::memcpy(page, &sentinel, sizeof(sentinel));
    state->stackPage.store(page, std::memory_order_release);
    Require(scePthreadSetspecific(state->key, state) == 0);
    return nullptr;
}

void TestGuestThreadStackOutputSlots() {
    void* hostLocal = nullptr;
    Require(GuestThreadStackSlotState_nid_no_patch(&hostLocal, sizeof(hostLocal)) == 0);

    PeerGuestStackState peerState;
    Pthread peerThread = nullptr;
    Require(scePthreadCreate(&peerThread, nullptr, PeerGuestStackWorker, &peerState, "asan-peer-stack") == 0);

    GuestStackOutputResult result;
    result.peer = &peerState;
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, GuestStackOutputWorker, &result, "asan-stack-out") == 0);
    void* retval = nullptr;
    Require(scePthreadJoin(thread, &retval) == 0);

    peerState.done.store(true, std::memory_order_release);
    Require(scePthreadJoin(peerThread, &retval) == 0);

    Require(result.completed.load(std::memory_order_acquire));
    const void* const exitedSlot = result.observedSlot.load(std::memory_order_acquire);
    Require(exitedSlot != nullptr);
    Require(GuestThreadStackSlotState_nid_no_patch(exitedSlot, sizeof(void*)) == 0);

    KeyDtorStackState dtorState;
    Require(scePthreadKeyCreate(&dtorState.key, reinterpret_cast<pthread_key_destructor_func_t>(KeyDtorStackOutput)) == 0);
    Pthread dtorThread = nullptr;
    Require(scePthreadCreate(&dtorThread, nullptr, KeyDtorOwnerWorker, &dtorState, "asan-dtor-stack") == 0);

    while (!dtorState.inDtor.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    auto* const isStackOut = static_cast<void**>(GuestHeap::GuestHeapAllocate_nid_postfix(2 * sizeof(void*)));
    Require(isStackOut != nullptr);
    isStackOut[0] = reinterpret_cast<void*>(0x1234);
    isStackOut[1] = reinterpret_cast<void*>(0x5678);
    void* const dtorSlot = const_cast<void*>(dtorState.observedSlot.load(std::memory_order_acquire));
    Require(dtorSlot != nullptr);
    const int isStackRc = sceKernelIsStack(dtorSlot, &isStackOut[0], &isStackOut[1]);
    Require(isStackRc != 0 || (isStackOut[0] == nullptr && isStackOut[1] == nullptr));
    GuestHeap::GuestHeapFree_nid_postfix(isStackOut);

#ifdef _WIN32
    void* const dtorStackPage = dtorState.stackPage.load(std::memory_order_acquire);
    Require(dtorStackPage != nullptr);
    *__error_nid_postfix() = 0;
    void* const replaced = mmap_nid_postfix(dtorStackPage, 0x4000, 3, 0x1012, -1, 0);
    Require(replaced == reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1)));
    Require(*__error_nid_postfix() == 22);
#endif

    dtorState.allowDtorExit.store(true, std::memory_order_release);
    Require(scePthreadJoin(dtorThread, &retval) == 0);
    Require(scePthreadKeyDelete(dtorState.key) == 0);
    Require(dtorState.completed.load(std::memory_order_acquire));
    const void* const exitedDtorSlot = dtorState.observedSlot.load(std::memory_order_acquire);
    Require(exitedDtorSlot != nullptr);
    Require(GuestThreadStackSlotState_nid_no_patch(exitedDtorSlot, sizeof(void*)) == 0);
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

    GuestPtrPair out;
    std::unordered_set<std::uintptr_t> distinctSameClass;
    for (std::size_t iter = 0; iter < 200; ++iter) {
        const std::uintptr_t frame = allocators[0](64);
        Require(frame != 0);
        Require(frame != liveFrame);
        distinctSameClass.insert(frame);

        out.Reset();
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(frame + 8), out.First(), out.Second())
            == reinterpret_cast<void*>(frame));
        Require(out.ReadFirst() == reinterpret_cast<void*>(frame));
        Require(out.ReadSecond() == reinterpret_cast<void*>(frame + 64));

        std::uintptr_t flagAddr = 0;
        std::memcpy(&flagAddr, reinterpret_cast<const void*>(frame + 64 - sizeof(std::uintptr_t)), sizeof(flagAddr));
        Require(flagAddr != 0);
        auto* flagPtr = reinterpret_cast<std::uint8_t*>(flagAddr);
        Require(*flagPtr == 1);
        *flagPtr = 0;

        out.Reset(reinterpret_cast<void*>(0x1357), reinterpret_cast<void*>(0x2468));
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(frame + 8), out.First(), out.Second())
            == nullptr);
        Require(out.ReadFirst() == reinterpret_cast<void*>(0x1357));
        Require(out.ReadSecond() == reinterpret_cast<void*>(0x2468));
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

bool gExerciseFakeStackInCallback = false;
bool gCallbackExercised = false;
bool gDestroyOnHostWrite = false;
bool gHostWriteDestroyed = false;
std::uintptr_t gLastHostWriteAddr = 0;

void DestroyStackOnHostWrite(std::uintptr_t address, std::size_t) {
    if (!gDestroyOnHostWrite) return;
    gDestroyOnHostWrite = false;
    gHostWriteDestroyed = true;
    gLastHostWriteAddr = address;
    __asan_destroy_fake_stack();
}

void* APS5_VABI CustomAllocate(std::size_t bytes) {
    if (gExerciseFakeStackInCallback) {
        gExerciseFakeStackInCallback = false;
        gCallbackExercised = true;

        const std::uintptr_t frame = __asan_stack_malloc_0(32);
        Require(frame != 0);
        void* const fakeStack = __asan_get_current_fake_stack();
        Require(fakeStack != nullptr);

        GuestPtrPair out;
        Require(__asan_addr_is_in_fake_stack(fakeStack, reinterpret_cast<void*>(frame + 8), out.First(), out.Second())
            == reinterpret_cast<void*>(frame));
        Require(out.ReadFirst() == reinterpret_cast<void*>(frame));
        Require(out.ReadSecond() == reinterpret_cast<void*>(frame + 64));

        __asan_stack_free_0(frame, 32);
        __asan_destroy_fake_stack();
        Require(__asan_get_current_fake_stack() == nullptr);
    }
    return GuestHeap::GuestHeapAllocate_nid_postfix(bytes);
}

void APS5_VABI CustomFree(void* pointer) {
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
}

void* APS5_VABI CustomCalloc(std::size_t count, std::size_t bytes) {
    const std::size_t total = count * bytes;
    void* pointer = GuestHeap::GuestHeapAllocate_nid_postfix(total);
    if (pointer != nullptr && total != 0) std::memset(pointer, 0, total);
    return pointer;
}

void* APS5_VABI CustomReallocate(void* pointer, std::size_t bytes) {
    return GuestHeap::GuestHeapReallocate_nid_postfix(pointer, bytes);
}

void* APS5_VABI CustomAlign(std::size_t alignment, std::size_t bytes) {
    return GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
}

void* APS5_VABI CustomRealign(void* pointer, std::size_t bytes, std::size_t alignment) {
    return GuestHeap::GuestHeapRealign_nid_postfix(pointer, bytes, alignment);
}

int APS5_VABI CustomPosixAlign(void** pointer, std::size_t alignment, std::size_t bytes) {
    *pointer = GuestHeap::GuestHeapAlign_nid_postfix(alignment, bytes);
    return *pointer == nullptr ? 12 : 0;
}

int RunReentryTests() {
    alignas(16) std::array<std::byte, 0x40> processParams{};
    alignas(16) std::array<std::byte, 0x38> libcParams{};
    alignas(16) std::array<std::byte, 0x78> replacement{};

    const std::uint64_t processSize = 0x40;
    const std::uint32_t processMagic = 0x4942524f;
    const void* libcPtr = libcParams.data();
    std::memcpy(processParams.data(), &processSize, sizeof(processSize));
    std::memcpy(processParams.data() + 8, &processMagic, sizeof(processMagic));
    std::memcpy(processParams.data() + 0x38, &libcPtr, sizeof(libcPtr));

    const std::uint64_t libcSize = 0x38;
    const void* replacementPtr = replacement.data();
    std::memcpy(libcParams.data(), &libcSize, sizeof(libcSize));
    std::memcpy(libcParams.data() + 0x30, &replacementPtr, sizeof(replacementPtr));

    const std::uint64_t replSize = 0x78;
    const std::uint64_t replVersion = 2;
    const std::array<void*, 10> api = {
        reinterpret_cast<void*>(CustomAllocate),
        reinterpret_cast<void*>(CustomFree),
        reinterpret_cast<void*>(CustomCalloc),
        reinterpret_cast<void*>(CustomReallocate),
        reinterpret_cast<void*>(CustomAlign),
        reinterpret_cast<void*>(CustomRealign),
        reinterpret_cast<void*>(CustomPosixAlign),
        nullptr,
        nullptr,
        nullptr,
    };
    std::memcpy(replacement.data(), &replSize, sizeof(replSize));
    std::memcpy(replacement.data() + 8, &replVersion, sizeof(replVersion));
    std::memcpy(replacement.data() + 0x20, api.data(), sizeof(api));

    ApplicationHeapInitialize_nid_no_patch(processParams.data());
    Require(!ApplicationHeapDefault_nid_no_patch());

    gExerciseFakeStackInCallback = true;
    void* const appAlloc = malloc_nid_postfix(32);
    Require(appAlloc != nullptr);
    Require(gCallbackExercised);
    free_nid_postfix(appAlloc);

    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(DestroyStackOnHostWrite);
    gDestroyOnHostWrite = true;
    const std::uintptr_t abortedFrame = __asan_stack_malloc_0(32);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(gHostWriteDestroyed);
    Require(abortedFrame == 0);
    Require(__asan_get_current_fake_stack() == nullptr);

    const std::uintptr_t reuseCandidate = __asan_stack_malloc_0(32);
    Require(reuseCandidate != 0);
    std::uintptr_t reuseFlagAddr = 0;
    std::memcpy(&reuseFlagAddr, reinterpret_cast<const void*>(reuseCandidate + 64 - sizeof(std::uintptr_t)), sizeof(reuseFlagAddr));
    Require(reuseFlagAddr != 0);
    auto* reuseFlagPtr = reinterpret_cast<std::uint8_t*>(reuseFlagAddr);
    Require(*reuseFlagPtr == 1);
    *reuseFlagPtr = 0;

    gHostWriteDestroyed = false;
    gLastHostWriteAddr = 0;
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(DestroyStackOnHostWrite);
    gDestroyOnHostWrite = true;
    const std::uintptr_t abortedReuse = __asan_stack_malloc_0(32);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    Require(gHostWriteDestroyed);
    Require(gLastHostWriteAddr == reuseCandidate + 64 - sizeof(std::uintptr_t));
    Require(abortedReuse == 0);
    Require(__asan_get_current_fake_stack() == nullptr);

    const std::uintptr_t recoveredFrame = __asan_stack_malloc_0(32);
    Require(recoveredFrame != 0);
    __asan_stack_free_0(recoveredFrame, 32);
    __asan_destroy_fake_stack();
    return 0;
}

struct NestedCallbackContext {
    unsigned char* outerBuf = nullptr;
    std::size_t bytes = 0;
    std::atomic<bool> completed{false};
};

void APS5_VABI NestedOuterStackCallback(void* arg) {
    auto* ctx = static_cast<NestedCallbackContext*>(arg);
    std::array<unsigned char, 64> innerBuf{};
    Require(GuestThreadStackSlotState_nid_no_patch(ctx->outerBuf, ctx->bytes) == 1);
    Require(GuestThreadStackSlotState_nid_no_patch(innerBuf.data(), innerBuf.size()) == 1);

    Require(__asan_memcpy(innerBuf.data(), ctx->outerBuf, ctx->bytes) == innerBuf.data());
    for (std::size_t i = 0; i < ctx->bytes; ++i) {
        Require(innerBuf[i] == 0xA5);
    }
    Require(__asan_memset(ctx->outerBuf, 0x5A, ctx->bytes) == ctx->outerBuf);

    const auto cbFrameBase = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    auto* const returnAddrSlot = reinterpret_cast<void*>(cbFrameBase + sizeof(void*));
    auto* const hostGapSlot = reinterpret_cast<void*>(cbFrameBase + 2 * sizeof(void*));
    auto* const straddleSlot = reinterpret_cast<void*>(cbFrameBase + sizeof(void*) / 2);
    Require(GuestThreadStackSlotState_nid_no_patch(returnAddrSlot, sizeof(void*)) == 2);
    Require(GuestThreadStackSlotState_nid_no_patch(hostGapSlot, sizeof(void*)) == 2);
    Require(GuestThreadStackSlotState_nid_no_patch(straddleSlot, sizeof(void*)) == 2);
    Require(ThrowsGuestFault([&] { (void)__asan_memcpy(innerBuf.data(), hostGapSlot, sizeof(void*)); }));
    Require(ThrowsGuestFault([&] { (void)__asan_memset(hostGapSlot, 0xEE, sizeof(void*)); }));
    ctx->completed.store(true, std::memory_order_release);
}

void* APS5_VABI NestedOuterStackWorker(void* arg) {
    auto* completed = static_cast<std::atomic<bool>*>(arg);
    std::array<unsigned char, 64> outerBuf{};
    outerBuf.fill(0xA5);
    NestedCallbackContext ctx{outerBuf.data(), outerBuf.size()};
    CallGuestCallback(&NestedOuterStackCallback, &ctx);
    Require(ctx.completed.load(std::memory_order_acquire));
    for (std::size_t i = 0; i < outerBuf.size(); ++i) {
        Require(outerBuf[i] == 0x5A);
    }
    completed->store(true, std::memory_order_release);
    return nullptr;
}

void TestNestedGuestCallbackOuterStackAccess() {
    std::atomic<bool> completed{false};
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, NestedOuterStackWorker, &completed, "asan-nested-cb") == 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(completed.load(std::memory_order_acquire));
}

struct ExitTsdContext {
    unsigned char* outerBuf = nullptr;
    std::size_t bytes = 0;
    std::atomic<bool>* completed = nullptr;
};

void APS5_VABI ExitTsdDestructor(void* arg) {
    auto* ctx = static_cast<ExitTsdContext*>(arg);
    std::array<unsigned char, 64> innerBuf{};
    Require(GuestThreadStackSlotState_nid_no_patch(ctx->outerBuf, ctx->bytes) == 1);
    Require(GuestThreadStackSlotState_nid_no_patch(innerBuf.data(), innerBuf.size()) == 1);

    Require(__asan_memcpy(innerBuf.data(), ctx->outerBuf, ctx->bytes) == innerBuf.data());
    for (std::size_t i = 0; i < ctx->bytes; ++i) {
        Require(innerBuf[i] == 0xA5);
    }
    Require(__asan_memset(ctx->outerBuf, 0x3C, ctx->bytes) == ctx->outerBuf);

    const auto cbFrameBase = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    const auto outerAddr = reinterpret_cast<std::uintptr_t>(ctx->outerBuf);
    auto* const hostGapSlot = reinterpret_cast<void*>(cbFrameBase + 2 * sizeof(void*));
    Require(GuestThreadStackSlotState_nid_no_patch(hostGapSlot, sizeof(void*)) == 2);
    Require(ThrowsGuestFault([&] { (void)__asan_memcpy(innerBuf.data(), hostGapSlot, sizeof(void*)); }));

    Require(outerAddr > cbFrameBase + 256);
    auto* const midHostChainSlot = reinterpret_cast<void*>(cbFrameBase + 160);
    Require(GuestThreadStackSlotState_nid_no_patch(midHostChainSlot, sizeof(void*)) == 2);
    Require(ThrowsGuestFault([&] { (void)__asan_memcpy(innerBuf.data(), midHostChainSlot, sizeof(void*)); }));
    Require(ThrowsGuestFault([&] { (void)__asan_memset(midHostChainSlot, 0xEE, sizeof(void*)); }));
    ctx->completed->store(true, std::memory_order_release);
}

struct ExitWorkerArg {
    PthreadKey key = 0;
    std::atomic<bool> completed{false};
};

void* APS5_VABI PthreadExitTsdWorker(void* arg) {
    auto* workerArg = static_cast<ExitWorkerArg*>(arg);
    std::array<unsigned char, 64> outerBuf{};
    outerBuf.fill(0xA5);
    ExitTsdContext ctx{outerBuf.data(), outerBuf.size(), &workerArg->completed};
    Require(scePthreadSetspecific(workerArg->key, &ctx) == 0);
    scePthreadExit(nullptr);
    return nullptr;
}

void TestPthreadExitTsdDestructorHostChainIsolation() {
    ExitWorkerArg arg{};
    Require(scePthreadKeyCreate(&arg.key, reinterpret_cast<pthread_key_destructor_func_t>(ExitTsdDestructor)) == 0);
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, PthreadExitTsdWorker, &arg, "asan-exit-tsd") == 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(arg.completed.load(std::memory_order_acquire));
    Require(scePthreadKeyDelete(arg.key) == 0);
}

void APS5_VABI CleanupHandlerCallback(void* arg) {
    auto* ctx = static_cast<NestedCallbackContext*>(arg);
    std::array<unsigned char, 64> innerBuf{};
    Require(GuestThreadStackSlotState_nid_no_patch(ctx->outerBuf, ctx->bytes) == 1);
    Require(GuestThreadStackSlotState_nid_no_patch(innerBuf.data(), innerBuf.size()) == 1);
    Require(__asan_memcpy(innerBuf.data(), ctx->outerBuf, ctx->bytes) == innerBuf.data());
    for (std::size_t i = 0; i < ctx->bytes; ++i) {
        Require(innerBuf[i] == 0x6B);
    }
    Require(__asan_memset(ctx->outerBuf, 0x94, ctx->bytes) == ctx->outerBuf);

    const auto cbFrameBase = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    auto* const hostGapSlot = reinterpret_cast<void*>(cbFrameBase + 2 * sizeof(void*));
    Require(GuestThreadStackSlotState_nid_no_patch(hostGapSlot, sizeof(void*)) == 2);
    Require(ThrowsGuestFault([&] { (void)__asan_memcpy(innerBuf.data(), hostGapSlot, sizeof(void*)); }));
    Require(ThrowsGuestFault([&] { (void)__asan_memset(hostGapSlot, 0xEE, sizeof(void*)); }));
    ctx->completed.store(true, std::memory_order_release);
}

void* APS5_VABI PthreadCleanupHandlerWorker(void* arg) {
    auto* completed = static_cast<std::atomic<bool>*>(arg);
    std::array<unsigned char, 64> outerBuf{};
    outerBuf.fill(0x6B);
    NestedCallbackContext ctx{outerBuf.data(), outerBuf.size()};
    CleanupHandler cleanup{};
    __pthread_cleanup_push_imp_nid_postfix(&CleanupHandlerCallback, &ctx, &cleanup);
    __pthread_cleanup_pop_imp_nid_postfix(1);
    Require(ctx.completed.load(std::memory_order_acquire));
    for (std::size_t i = 0; i < outerBuf.size(); ++i) {
        Require(outerBuf[i] == 0x94);
    }
    completed->store(true, std::memory_order_release);
    return nullptr;
}

void TestPthreadCleanupHandlerGuestSegmentIsolation() {
    std::atomic<bool> completed{false};
    Pthread thread = nullptr;
    Require(scePthreadCreate(&thread, nullptr, PthreadCleanupHandlerWorker, &completed, "asan-cleanup-cb") == 0);
    Require(scePthreadJoin(thread, nullptr) == 0);
    Require(completed.load(std::memory_order_acquire));
}

}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--reentry") return RunReentryTests();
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
    TestGuestThreadStackOutputSlots();
    TestNestedGuestCallbackOuterStackAccess();
    TestPthreadExitTsdDestructorHostChainIsolation();
    TestPthreadCleanupHandlerGuestSegmentIsolation();

    Require(ThrowsNotImplemented([] { (void)__asan_handle_no_return(); }));

    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    return 0;
}
