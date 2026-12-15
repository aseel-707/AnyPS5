#include "prx/libSceComposite/libSceComposite.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>

namespace {

constexpr int CompositorOk = 0;
constexpr int CompositorErrorInvalidArgument = static_cast<int>(0x80d40001);
constexpr int CompositorErrorInvalidState = static_cast<int>(0x80d40002);
constexpr int CompositorErrorOutOfMemory = static_cast<int>(0x80d40003);

constexpr std::size_t GuestBlockBytes = 65536u;
constexpr std::uint32_t ProtectionReadOnly = 0x02u;
constexpr std::uint32_t ProtectionReadWrite = 0x04u;

void Require(bool value) { if (!value) std::abort(); }

template <typename Fn>
void RequireNotImplemented(Fn&& fn) {
    const std::uint64_t before = NotImplementedCalls_nid_no_patch();
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    Require(threw);
    Require(NotImplementedCalls_nid_no_patch() == before + 1);
}

class GuestU32Page {
public:
    explicit GuestU32Page(bool readOnly, std::uint32_t firstValue = 0, std::uint32_t secondValue = 0) {
        Require(GuestArena::GuestArenaAvailable_nid_postfix());
        ptr_ = GuestArena::GuestArenaAllocate_nid_postfix(GuestBlockBytes, GuestBlockBytes);
        Require(ptr_ != nullptr);
        GuestArena::GuestArenaCommit_nid_postfix(ptr_, GuestBlockBytes, ProtectionReadWrite, GuestBlockBytes);
        auto* words = static_cast<std::uint32_t*>(ptr_);
        words[0] = firstValue;
        words[1] = secondValue;
        if (readOnly) {
            GuestArena::GuestArenaSetProtection_nid_postfix(reinterpret_cast<std::uintptr_t>(ptr_), GuestBlockBytes, ProtectionReadOnly);
        }
    }

    ~GuestU32Page() {
        if (ptr_ != nullptr) {
            GuestArena::GuestArenaReset_nid_postfix(ptr_, GuestBlockBytes);
            GuestArena::GuestArenaRelease_nid_postfix(ptr_, GuestBlockBytes);
        }
    }

    GuestU32Page(const GuestU32Page&) = delete;
    GuestU32Page& operator=(const GuestU32Page&) = delete;

    std::uint32_t* Word(std::size_t index = 0) const {
        return static_cast<std::uint32_t*>(ptr_) + index;
    }

private:
    void* ptr_ = nullptr;
};

void CheckUninitializedState(const GuestU32Page& writablePage) {
    Require(sceCompositorQuit() == CompositorErrorInvalidState);
    RequireNotImplemented([] { sceCompositorCheckCrash(); });
    RequireNotImplemented([] { sceCompositorInitWithProcessOrder(); });
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetSystemSize() == 0);
    Require(sceCompositorGetVideoAddress() == nullptr);
    Require(sceCompositorGetVideoSize() == 0);
    Require(sceCompositorGetDummyAddress() == nullptr);
    Require(sceCompositorGetDmemOffset() == 0);
    Require(sceCompositorGetMemoryPoolAddress() == 0);
    Require(sceCompositorGetMemoryPoolSize() == 0);
    Require(sceCompositorGetSecondaryMemoryAddress() == 0);
    Require(sceCompositorGetSecondaryMemorySize() == 0);
    Require(sceCompositorGetCanvasHandle(0) == 0);
    Require(sceCompositorGetVirtualCanvasHandle(0) == 0);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorIsReady4K() == 0);
    RequireNotImplemented([] { sceCompositorMemoryPoolCreate(); });
    RequireNotImplemented([] { sceCompositorMemoryPoolCommit(); });
    RequireNotImplemented([] { sceCompositorMemoryPoolDecommit(); });
    RequireNotImplemented([] { sceCompositorPermanentMemoryCreate(); });
    RequireNotImplemented([] { sceCompositorSecondaryMemoryCreate(); });
    RequireNotImplemented([] { sceCompositorSecondaryMemoryRelease(); });
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorInvalidState);
    Require(sceCompositorReleaseCommandBuffer() == CompositorErrorInvalidState);
    RequireNotImplemented([] { sceCompositorReserveCommandBuffer(); });
    RequireNotImplemented([] { sceCompositorFlush(); });
    RequireNotImplemented([] { sceCompositorFlushWithRepeat(); });
    RequireNotImplemented([] { sceCompositorWaitEndOfRendering(); });
    RequireNotImplemented([] { sceCompositorWaitEndOfRenderingIfGpuWorking(); });
    RequireNotImplemented([] { sceCompositorSetResolutionCommand(); });

    *writablePage.Word(0) = 111;
    *writablePage.Word(1) = 222;
    Require(sceCompositorGetRenderTargetResolution(writablePage.Word(0), writablePage.Word(1)) == CompositorErrorInvalidState);
    Require(*writablePage.Word(0) == 111 && *writablePage.Word(1) == 222);
}

void CheckLifecycleAndMemoryRegions() {
    std::array<std::uint8_t, 256> systemBuf{};
    std::array<std::uint8_t, 512> videoBuf{};

    Require(sceCompositorInit(nullptr, 16, nullptr, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(systemBuf.data(), 0, nullptr, 0) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(nullptr, 0, nullptr, 16) == CompositorErrorInvalidArgument);
    Require(sceCompositorInit(nullptr, 0, videoBuf.data(), 0) == CompositorErrorInvalidArgument);

    Require(sceCompositorInit(systemBuf.data(), systemBuf.size(), videoBuf.data(), videoBuf.size()) == CompositorOk);
    Require(sceCompositorInit(systemBuf.data(), systemBuf.size(), videoBuf.data(), videoBuf.size()) == CompositorErrorInvalidState);
    RequireNotImplemented([] { sceCompositorCheckCrash(); });

    Require(sceCompositorGetSystemAddress() == systemBuf.data());
    Require(sceCompositorGetSystemSize() == systemBuf.size());
    Require(sceCompositorGetVideoAddress() == videoBuf.data());
    Require(sceCompositorGetVideoSize() == videoBuf.size());
    Require(sceCompositorGetDmemOffset() == static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(videoBuf.data())));

    void* dummy = sceCompositorGetDummyAddress();
    Require(dummy != nullptr);
    const int dummySize = sceCompositorGetDummySize();
    Require(dummySize == 0x400);
    std::memset(dummy, 0x5a, static_cast<std::size_t>(dummySize));

    Require(sceCompositorQuit() == CompositorOk);
    Require(sceCompositorQuit() == CompositorErrorInvalidState);
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetDummyAddress() == nullptr);
    Require(static_cast<const std::uint8_t*>(dummy)[0] == 0x5a);

    RequireNotImplemented([] { sceCompositorInitWithProcessOrder(); });
    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);
    Require(sceCompositorGetSystemAddress() == nullptr);
    Require(sceCompositorGetSystemSize() == 0);
    Require(sceCompositorGetVideoAddress() == nullptr);
    Require(sceCompositorGetVideoSize() == 0);
    Require(sceCompositorGetDmemOffset() == 0);
    void* dummyAgain = sceCompositorGetDummyAddress();
    Require(dummyAgain == dummy);
    Require(static_cast<const std::uint8_t*>(dummyAgain)[0] == 0);

    Require(sceCompositorGetMemoryPoolAddress() == 0);
    Require(sceCompositorGetMemoryPoolSize() == 0);
    Require(sceCompositorGetSecondaryMemoryAddress() == 0);
    Require(sceCompositorGetSecondaryMemorySize() == 0);
    RequireNotImplemented([] { sceCompositorMemoryPoolCreate(); });
    RequireNotImplemented([] { sceCompositorMemoryPoolCommit(); });
    RequireNotImplemented([] { sceCompositorMemoryPoolDecommit(); });
    RequireNotImplemented([] { sceCompositorPermanentMemoryCreate(); });
    RequireNotImplemented([] { sceCompositorSecondaryMemoryCreate(); });
    RequireNotImplemented([] { sceCompositorSecondaryMemoryRelease(); });

    Require(sceCompositorQuit() == CompositorOk);
}

void CheckCanvasHandlesAndGuestPointers(const GuestU32Page& writablePage, const GuestU32Page& readOnlyPage) {
    Require(sceCompositorMakeCanvasHandle(1, 0x100) == 0);
    const std::uint32_t built = sceCompositorMakeCanvasHandle(42, 7);
    Require(built != 0);
    Require(!sceCompositorIsVirtualCanvasHandle(built));
    Require((built & 0xffu) == 7u);

    std::uint32_t* guestHandle = writablePage.Word(0);
    *guestHandle = built;
    errno = ENOENT;
    Require(sceCompositorSetCanvasIdToCanvasHandle(guestHandle, 0x55) == CompositorOk);
    Require(errno == ENOENT);
    Require((*guestHandle & 0xffu) == 0x55u);
    Require((*guestHandle & ~0xffu) == (built & ~0xffu));

    Require(sceCompositorSetMetaIdToCanvasHandle(guestHandle, 0x1234) == CompositorOk);
    Require(errno == ENOENT);
    Require((*guestHandle >> 16) == 0x1234u);
    Require(((*guestHandle >> 8) & 0xffu) == ((built >> 8) & 0xffu));
    Require((*guestHandle & 0xffu) == 0x55u);

    *guestHandle = 0xabcd5e12u;
    Require(sceCompositorSetCanvasIdToCanvasHandle(guestHandle, 0x99) == CompositorOk);
    Require(*guestHandle == 0xabcd5e99u);
    Require(sceCompositorSetMetaIdToCanvasHandle(guestHandle, 0x7654) == CompositorOk);
    Require(*guestHandle == 0x76545e99u);

    Require(sceCompositorSetCanvasIdToCanvasHandle(nullptr, 1) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetCanvasIdToCanvasHandle(guestHandle, 0x100) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetMetaIdToCanvasHandle(nullptr, 1) == CompositorErrorInvalidArgument);
    Require(sceCompositorSetMetaIdToCanvasHandle(guestHandle, 0x10000) == CompositorErrorInvalidArgument);

    auto* unmappedLow = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(0x10));
    auto* unmappedHigh = reinterpret_cast<std::uint32_t*>(~std::uintptr_t{0});
    errno = EINVAL;
    Require(sceCompositorSetCanvasIdToCanvasHandle(unmappedLow, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);
    Require(sceCompositorSetCanvasIdToCanvasHandle(unmappedHigh, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(unmappedLow, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(unmappedHigh, 3) == CompositorErrorInvalidArgument);
    Require(errno == EINVAL);

    std::uint32_t hostStackHandle = 0x11223344u;
    Require(sceCompositorSetCanvasIdToCanvasHandle(&hostStackHandle, 0x55) == CompositorErrorInvalidArgument);
    Require(hostStackHandle == 0x11223344u);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(&hostStackHandle, 0x9988) == CompositorErrorInvalidArgument);
    Require(hostStackHandle == 0x11223344u);
    Require(errno == EINVAL);

    auto hostHeapHandle = std::make_unique<std::uint32_t>(0x55667788u);
    Require(sceCompositorSetCanvasIdToCanvasHandle(hostHeapHandle.get(), 0x11) == CompositorErrorInvalidArgument);
    Require(*hostHeapHandle == 0x55667788u);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(hostHeapHandle.get(), 0x2233) == CompositorErrorInvalidArgument);
    Require(*hostHeapHandle == 0x55667788u);
    Require(errno == EINVAL);

    Require(sceCompositorSetCanvasIdToCanvasHandle(readOnlyPage.Word(0), 0x11) == CompositorErrorInvalidArgument);
    Require(*readOnlyPage.Word(0) == 0xdeadbeefu);
    Require(errno == EINVAL);
    Require(sceCompositorSetMetaIdToCanvasHandle(readOnlyPage.Word(0), 0x2233) == CompositorErrorInvalidArgument);
    Require(*readOnlyPage.Word(0) == 0xdeadbeefu);
    Require(errno == EINVAL);

    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);
    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint32_t regular = sceCompositorGetCanvasHandle(i);
        Require(regular != 0);
        Require(!sceCompositorIsVirtualCanvasHandle(regular));
        Require((regular & 0xffu) == i);
    }
    Require(sceCompositorGetCanvasHandle(16) == 0);

    for (std::uint32_t i = 0; i < 16; ++i) {
        const std::uint32_t virt = sceCompositorGetVirtualCanvasHandle(i);
        Require(virt != 0);
        Require(sceCompositorIsVirtualCanvasHandle(virt));
        Require((virt & 0xffu) == i);
    }
    Require(sceCompositorGetVirtualCanvasHandle(256) == 0);
    Require(sceCompositorQuit() == CompositorOk);
}

void CheckCommandBufferAndResolution(const GuestU32Page& writablePage, const GuestU32Page& readOnlyPage) {
    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);

    const std::uint32_t initialCapacity = sceCompositorGetRemainedCommandNum();
    Require(initialCapacity == 256);

    RequireNotImplemented([] { sceCompositorReserveCommandBuffer(); });
    RequireNotImplemented([] { sceCompositorFlush(); });
    RequireNotImplemented([] { sceCompositorFlushWithRepeat(); });
    RequireNotImplemented([] { sceCompositorWaitEndOfRendering(); });
    RequireNotImplemented([] { sceCompositorWaitEndOfRenderingIfGpuWorking(); });
    RequireNotImplemented([] { sceCompositorSetResolutionCommand(); });

    Require(sceCompositorLockCommandBuffer(0) == CompositorErrorInvalidArgument);
    Require(sceCompositorLockCommandBuffer(initialCapacity + 1) == CompositorErrorOutOfMemory);
    Require(sceCompositorReleaseCommandBuffer() == CompositorErrorInvalidState);

    Require(sceCompositorLockCommandBuffer(10) == CompositorOk);
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorInvalidState);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity - 10);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity - 10);

    std::uint32_t* guestWidth = writablePage.Word(0);
    std::uint32_t* guestHeight = writablePage.Word(1);
    *guestWidth = 0;
    *guestHeight = 0;
    errno = EAGAIN;
    Require(sceCompositorGetRenderTargetResolution(guestWidth, guestHeight) == CompositorOk);
    Require(errno == EAGAIN);
    Require(*guestWidth == 1920 && *guestHeight == 1080);
    Require(sceCompositorIsReady4K() == 0);

    Require(sceCompositorGetRenderTargetResolution(nullptr, guestHeight) == CompositorErrorInvalidArgument);
    Require(sceCompositorGetRenderTargetResolution(guestWidth, nullptr) == CompositorErrorInvalidArgument);

    auto* unmapped = reinterpret_cast<std::uint32_t*>(static_cast<std::uintptr_t>(0x10));
    *guestWidth = 111;
    *guestHeight = 222;
    Require(sceCompositorGetRenderTargetResolution(unmapped, guestHeight) == CompositorErrorInvalidArgument);
    Require(*guestHeight == 222);
    Require(errno == EAGAIN);
    Require(sceCompositorGetRenderTargetResolution(guestWidth, unmapped) == CompositorErrorInvalidArgument);
    Require(*guestWidth == 111);
    Require(errno == EAGAIN);

    std::uint32_t hostStackWidth = 333;
    std::uint32_t hostStackHeight = 444;
    Require(sceCompositorGetRenderTargetResolution(&hostStackWidth, &hostStackHeight) == CompositorErrorInvalidArgument);
    Require(hostStackWidth == 333 && hostStackHeight == 444);
    Require(errno == EAGAIN);
    Require(sceCompositorGetRenderTargetResolution(guestWidth, &hostStackHeight) == CompositorErrorInvalidArgument);
    Require(*guestWidth == 111 && hostStackHeight == 444);
    Require(errno == EAGAIN);
    Require(sceCompositorGetRenderTargetResolution(&hostStackWidth, guestHeight) == CompositorErrorInvalidArgument);
    Require(hostStackWidth == 333 && *guestHeight == 222);
    Require(errno == EAGAIN);

    auto hostHeapWidth = std::make_unique<std::uint32_t>(555);
    auto hostHeapHeight = std::make_unique<std::uint32_t>(666);
    Require(sceCompositorGetRenderTargetResolution(hostHeapWidth.get(), hostHeapHeight.get()) == CompositorErrorInvalidArgument);
    Require(*hostHeapWidth == 555 && *hostHeapHeight == 666);
    Require(errno == EAGAIN);

    Require(sceCompositorGetRenderTargetResolution(readOnlyPage.Word(0), guestHeight) == CompositorErrorInvalidArgument);
    Require(*readOnlyPage.Word(0) == 0xdeadbeefu && *guestHeight == 222);
    Require(errno == EAGAIN);
    Require(sceCompositorGetRenderTargetResolution(guestWidth, readOnlyPage.Word(1)) == CompositorErrorInvalidArgument);
    Require(*guestWidth == 111 && *readOnlyPage.Word(1) == 0xcafebabeu);
    Require(errno == EAGAIN);

    Require(sceCompositorQuit() == CompositorOk);
    Require(sceCompositorInit(nullptr, 0, nullptr, 0) == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == initialCapacity);
    Require(sceCompositorLockCommandBuffer(initialCapacity) == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorReleaseCommandBuffer() == CompositorOk);
    Require(sceCompositorGetRemainedCommandNum() == 0);
    Require(sceCompositorLockCommandBuffer(1) == CompositorErrorOutOfMemory);
    Require(sceCompositorGetRenderTargetResolution(guestWidth, guestHeight) == CompositorOk);
    Require(*guestWidth == 1920 && *guestHeight == 1080);

    Require(sceCompositorQuit() == CompositorOk);
}

}

int main() {
    GuestU32Page writablePage(false);
    GuestU32Page readOnlyPage(true, 0xdeadbeefu, 0xcafebabeu);
    CheckUninitializedState(writablePage);
    CheckLifecycleAndMemoryRegions();
    CheckCanvasHandlesAndGuestPointers(writablePage, readOnlyPage);
    CheckCommandBufferAndResolution(writablePage, readOnlyPage);
    return 0;
}
