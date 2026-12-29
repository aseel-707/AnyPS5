#include "VulkanTestDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/Presentation.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "Recompiler.hpp"
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace AgcDriver::DriverDetail {

struct DriverTestAccess {
    static std::shared_ptr<VulkanDevice> Device() { return Driver::Get().device.Load(); }
};

}

namespace {

using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Threads = 32;
constexpr std::size_t CopiedWords = 64;
constexpr std::uint32_t InitialPattern = 0x5a5a5a5au;
constexpr int InitialWidth = 128;
constexpr int InitialHeight = 128;

alignas(256) constexpr std::array<std::uint32_t, 7> CopyCode{
    0x34020083, 0xe0341000, 0x80000201, 0xbf8c3f70, 0xe0741000, 0x80010201, 0xbf810000,
};

struct alignas(4096) GuestPage {
    std::array<std::uint32_t, 1024> words{};
};

GuestPage Source;
GuestPage Destination;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::uint64_t AddressOf(const void* data) {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
}

class RegisteredPages {
public:
    RegisteredPages() {
        GuestAllocations::Mutation().Add(&Source, sizeof(Source), true, true, true);
        GuestAllocations::Mutation().Add(&Destination, sizeof(Destination), true, true, true);
    }
    ~RegisteredPages() {
        GuestAllocations::Mutation().Remove(&Destination);
        GuestAllocations::Mutation().Remove(&Source);
    }
    RegisteredPages(const RegisteredPages&) = delete;
    RegisteredPages& operator=(const RegisteredPages&) = delete;
};

void AppendDescriptor(std::vector<std::uint32_t>& userData, const GuestPage& page) {
    const auto address = AddressOf(&page);
    userData.insert(userData.end(), {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(CopiedWords * sizeof(std::uint32_t)), 0x31016facu});
}

ShaderRecompiler::RecompileResult CompileCopy(AgcDriver::VulkanDevice& device) {
    std::vector<std::uint32_t> userData;
    AppendDescriptor(userData, Source);
    AppendDescriptor(userData, Destination);
    userData.resize(16, 0u);
    const std::span<const std::uint32_t> code = CopyCode;
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0u, {false, false, false}, false, 1};
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0, 0, 0, 128}
    };
    request.useCache = false;
    return ShaderRecompiler::Recompile(request);
}

struct Completion {
    int calls = 0;
    bool written = false;
    std::uint32_t expected = 0;
};

std::atomic<int> FailedDiscardSubmitCalls{0};

VkResult FailDiscardSubmit(VkQueue, std::uint32_t, const VkSubmitInfo*, VkFence) {
    FailedDiscardSubmitCalls.fetch_add(1, std::memory_order_relaxed);
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

void NoteCompletion(void* context) {
    auto& completion = *static_cast<Completion*>(context);
    ++completion.calls;
    completion.written = std::all_of(Destination.words.begin(), Destination.words.begin() + CopiedWords, [&](std::uint32_t word) { return word == completion.expected; });
}

int Run() {
    SDL_SetMainReady();
    const auto noDisplay = [] {
        Require(std::getenv("ANYPS5_REQUIRE_DISPLAY") == nullptr, SDL_GetError());
        std::cout << "skipped, no display for a Vulkan window: " << SDL_GetError() << '\n';
        return VulkanTestSkipped;
    };
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return noDisplay();
    AgcDriverLockVulkanLoader_nid_postfix();
    auto* window = SDL_CreateWindow("Semaphore acquire present", 0, 0, InitialWidth, InitialHeight, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
    AgcDriverUnlockVulkanLoader_nid_postfix();
    if (window == nullptr) return noDisplay();
    unsigned count = 0;
    Require(SDL_Vulkan_GetInstanceExtensions(window, &count, nullptr) == SDL_TRUE, SDL_GetError());
    std::vector<const char*> extensions(count);
    Require(SDL_Vulkan_GetInstanceExtensions(window, &count, extensions.data()) == SDL_TRUE, SDL_GetError());
    std::uint32_t reportedWidth = InitialWidth;
    std::uint32_t reportedHeight = InitialHeight;
    struct WindowContext {
        SDL_Window* window;
        std::uint32_t* width;
        std::uint32_t* height;
    } windowContext{window, &reportedWidth, &reportedHeight};
    const AgcDriver::PresentationWindow target{&windowContext, extensions, [](void* context, VkInstance instance) {
        auto* ctx = static_cast<WindowContext*>(context);
        VkSurfaceKHR surface{};
        Require(SDL_Vulkan_CreateSurface(ctx->window, instance, &surface) == SDL_TRUE, SDL_GetError());
        return surface;
    }, [](void* context, std::uint32_t* width, std::uint32_t* height) {
        auto* ctx = static_cast<WindowContext*>(context);
        *width = *ctx->width;
        *height = *ctx->height;
    }, InitialWidth, InitialHeight, {}};
    AgcDriverAttachWindow_nid_postfix(target);
    const RegisteredPages pages;
    const auto device = AgcDriver::DriverDetail::DriverTestAccess::Device();
    Require(device != nullptr, "the window has no device");
    const auto copy = CompileCopy(*device);

    Require(device->AcquireImage(), "initial semaphore acquire failed");
    Require(device->HasAcquiredImage(), "device did not record acquired image");
    {
        std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
        device->DiscardAcquiredImage();
    }
    Require(!device->HasAcquiredImage(), "discarding an unpresented acquire did not clear acquired state");

    const VkSemaphore semaphoreBeforeFailure = device->CurrentAcquireSemaphoreForTest();
    Require(semaphoreBeforeFailure != VK_NULL_HANDLE, "current presentation slot has no acquire semaphore");
    Require(device->AcquireImage(), "acquire before forced discard submit failure failed");
    Require(device->HasAcquiredImage(), "device did not record acquired image before forced discard submit failure");
    FailedDiscardSubmitCalls.store(0, std::memory_order_relaxed);
    {
        struct DiscardSubmitHookGuard {
            DiscardSubmitHookGuard() { AgcDriver::VulkanDevice::SetDiscardAcquireSubmitHookForTest(&FailDiscardSubmit); }
            ~DiscardSubmitHookGuard() noexcept { AgcDriver::VulkanDevice::SetDiscardAcquireSubmitHookForTest(nullptr); }
        } hookGuard;
        std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
        device->DiscardAcquiredImage();
    }
    Require(FailedDiscardSubmitCalls.load(std::memory_order_relaxed) == 1, "forced discard submit hook was not invoked");
    Require(!device->HasAcquiredImage(), "failed discard submit did not clear acquired state");
    const VkSemaphore semaphoreAfterFailure = device->CurrentAcquireSemaphoreForTest();
    Require(semaphoreAfterFailure != VK_NULL_HANDLE && semaphoreAfterFailure != semaphoreBeforeFailure, "failed discard submit did not recreate the slot acquire semaphore");
    Require(device->AcquireImage(), "re-acquiring on the same slot after failed discard submit failed");
    Require(device->HasAcquiredImage(), "device did not record acquired image on recreated semaphore");
    {
        std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
        Require(device->PresentClear(reportedWidth, reportedHeight, true), "presenting with recreated acquire semaphore failed");
        if (!device->PresentsOnOwnQueue()) device->QueuePresent();
    }
    if (device->PresentsOnOwnQueue()) device->QueuePresent();
    device->RetirePresents(0);

    Require(device->AcquireImage(), "re-acquiring after discarding an unpresented acquire failed");
    Require(device->HasAcquiredImage(), "device did not record second acquired image");
    SDL_SetWindowSize(window, 160, 120);
    SDL_PumpEvents();
    int resizedWidth = 0;
    int resizedHeight = 0;
    SDL_Vulkan_GetDrawableSize(window, &resizedWidth, &resizedHeight);
    reportedWidth = static_cast<std::uint32_t>(resizedWidth);
    reportedHeight = static_cast<std::uint32_t>(resizedHeight);
    {
        std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
        device->Resize(reportedWidth, reportedHeight);
    }
    Require(!device->HasAcquiredImage(), "swapchain resize did not discard an unpresented acquire");

    const std::array<std::pair<std::uint32_t, std::uint32_t>, 3> extents{{{160, 120}, {192, 144}, {128, 128}}};
    for (std::size_t frame = 0; frame < extents.size(); ++frame) {
        const std::uint32_t pattern = InitialPattern + static_cast<std::uint32_t>(frame);
        Source.words.fill(pattern);
        Destination.words.fill(0u);
        reportedWidth = extents[frame].first;
        reportedHeight = extents[frame].second;
        SDL_SetWindowSize(window, static_cast<int>(reportedWidth), static_cast<int>(reportedHeight));
        {
            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
            device->Dispatch(copy, 1, 1, 1, {}, reinterpret_cast<std::uintptr_t>(CopyCode.data()));
        }
        Completion completion{0, false, pattern};
        AgcDriverPresentClear_nid_postfix(target, false, nullptr, &NoteCompletion, &completion);
        Require(completion.calls == 1, "presentation did not invoke completion callback once");
        Require(completion.written, "flip completed before guest GPU work finished");
        std::thread retireThread([&] { device->RetirePresents(0); });
        device->RetirePresents(0);
        retireThread.join();
    }

    AgcDriverWaitIdle_nid_postfix();
    AgcDriverReleaseWindow_nid_postfix(&windowContext);
    AgcDriverShutdown_nid_postfix();
    SDL_DestroyWindow(window);
    SDL_Quit();
    std::cout << "semaphore acquire present test passed\n";
    return 0;
}

}

int main() {
    try {
        if (!OpenVulkanTestDevice()) return VulkanTestSkipped;
        return Run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
