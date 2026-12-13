#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "ScrollView check failed at line %u\n", location.line());
        std::abort();
    }
}

template <typename Function>
void RequireGuestFault(Function&& function, const char* symbol, std::source_location location = std::source_location::current()) {
    const std::string expectedPrefix = std::string(symbol) + " called with an input the console module faults on";
    try {
        static_cast<void>(function());
    } catch (const std::runtime_error& error) {
        const std::string message(error.what());
        if (message == expectedPrefix || message.rfind(expectedPrefix + " at ", 0) == 0) {
            return;
        }
        std::fprintf(stderr, "ScrollView unexpected diagnostic at line %u: got '%s', expected prefix '%s'\n",
            location.line(), message.c_str(), expectedPrefix.c_str());
        std::abort();
    }
    std::fprintf(stderr, "ScrollView expected GuestFault for %s at line %u\n", symbol, location.line());
    std::abort();
}

template <typename Function>
void RequireNotImplemented(Function&& function, const char* symbol, std::source_location location = std::source_location::current()) {
    const std::string expected = std::string(symbol) + " not implemented";
    try {
        static_cast<void>(function());
    } catch (const std::runtime_error& error) {
        const std::string message(error.what());
        if (message == expected) {
            return;
        }
        std::fprintf(stderr, "ScrollView unexpected NotImplemented diagnostic at line %u: got '%s', expected '%s'\n",
            location.line(), message.c_str(), expected.c_str());
        std::abort();
    }
    std::fprintf(stderr, "ScrollView expected NotImplemented for %s at line %u\n", symbol, location.line());
    std::abort();
}

unsigned char* MapPage() {
#ifdef _WIN32
    void* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    Require(page != nullptr);
#else
    void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    Require(page != MAP_FAILED);
#endif
    return static_cast<unsigned char*>(page);
}

void ProtectReadOnly(void* page) {
#ifdef _WIN32
    DWORD previous = 0;
    Require(VirtualProtect(page, 4096, PAGE_READONLY, &previous) != 0);
#else
    Require(mprotect(page, 4096, PROT_READ) == 0);
#endif
}

void UnmapPage(void* page) {
#ifdef _WIN32
    Require(VirtualFree(page, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(page, 4096) == 0);
#endif
}

void TestDefaultsAndFixedLayout() {
    alignas(16) static unsigned char view[0x100] = {};

    Require(!_ZNK7WebCore10ScrollView14useFixedLayoutEv(view));
    const WebCore::IntSize initialLayout = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(initialLayout.m_width == 0 && initialLayout.m_height == 0);

    const WebCore::FloatSize initialUnobscured = _ZNK7WebCore10ScrollView21unobscuredContentSizeEv(view);
    Require(initialUnobscured.m_width == 0.0f && initialUnobscured.m_height == 0.0f);

    const WebCore::FloatRect initialExposed = _ZNK7WebCore10ScrollView18exposedContentRectEv(view);
    Require(initialExposed.m_location.m_x == 0.0f && initialExposed.m_location.m_y == 0.0f &&
        initialExposed.m_size.m_width == 0.0f && initialExposed.m_size.m_height == 0.0f);

    const WebCore::IntPoint initialPos = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(view);
    Require(initialPos.m_x == 0 && initialPos.m_y == 0);

    const WebCore::IntPoint initialDocPos = _ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv(view);
    Require(initialDocPos.m_x == 0 && initialDocPos.m_y == 0);

    const WebCore::FloatSize viewportSize{1280.75f, 720.25f};
    _ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE(view, &viewportSize);
    const WebCore::FloatSize readViewportSize = _ZNK7WebCore10ScrollView21unobscuredContentSizeEv(view);
    Require(readViewportSize.m_width == 1280.75f && readViewportSize.m_height == 720.25f);

    const WebCore::IntSize layoutFromViewport = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(layoutFromViewport.m_width == 1280 && layoutFromViewport.m_height == 720);

    _ZN7WebCore10ScrollView17setUseFixedLayoutEb(view, true);
    Require(_ZNK7WebCore10ScrollView14useFixedLayoutEv(view));

    const WebCore::IntSize emptyFixedFallback = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(emptyFixedFallback.m_width == 1280 && emptyFixedFallback.m_height == 720);

    const WebCore::IntSize fixedSize{1920, 1080};
    _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(view, &fixedSize);
    const WebCore::IntSize fixedLayout = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(fixedLayout.m_width == 1920 && fixedLayout.m_height == 1080);

    const WebCore::IntSize zeroWidthFixed{0, 1080};
    _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(view, &zeroWidthFixed);
    const WebCore::IntSize fallbackAgain = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(fallbackAgain.m_width == 1280 && fallbackAgain.m_height == 720);

    _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(view, &fixedSize);
    _ZN7WebCore10ScrollView17setUseFixedLayoutEb(view, false);
    Require(!_ZNK7WebCore10ScrollView14useFixedLayoutEv(view));
    const WebCore::IntSize disabledFixedLayout = _ZNK7WebCore10ScrollView10layoutSizeEv(view);
    Require(disabledFixedLayout.m_width == 1280 && disabledFixedLayout.m_height == 720);
}

void TestScrollbarModesAndFlags() {
    alignas(16) static unsigned char view[0x100] = {};
    WebCore::ScrollbarMode h = WebCore::ScrollbarMode::AlwaysOn;
    WebCore::ScrollbarMode v = WebCore::ScrollbarMode::AlwaysOn;

    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::Auto && v == WebCore::ScrollbarMode::Auto);

    _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(view, false);
    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::AlwaysOff && v == WebCore::ScrollbarMode::AlwaysOff);

    _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(view, true);
    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::Auto && v == WebCore::ScrollbarMode::Auto);

    _ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb(
        view, WebCore::ScrollbarMode::AlwaysOn, WebCore::ScrollbarMode::AlwaysOff, true, false);
    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::AlwaysOn && v == WebCore::ScrollbarMode::AlwaysOff);

    _ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb(
        view, WebCore::ScrollbarMode::Auto, WebCore::ScrollbarMode::AlwaysOn, false, true);
    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::AlwaysOn && v == WebCore::ScrollbarMode::AlwaysOn);

    _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(view, false);
    _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, &v);
    Require(h == WebCore::ScrollbarMode::AlwaysOn && v == WebCore::ScrollbarMode::AlwaysOn);

    _ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb(view, true, false);
    _ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb(view, false, true);
    _ZN7WebCore10ScrollView23setPaintsEntireContentsEb(view, true);
    _ZN7WebCore10ScrollView23setPaintsEntireContentsEb(view, false);
}

void TestScrollOffsetContentRectsAndCoords() {
    alignas(16) static unsigned char view[0x100] = {};
    const WebCore::FloatSize size{800.0f, 600.0f};
    _ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE(view, &size);

    const WebCore::IntPoint offset{120, 340};
    _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(view, &offset);
    const WebCore::IntPoint pos = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(view);
    Require(pos.m_x == 120 && pos.m_y == 340);
    const WebCore::IntPoint docPos = _ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv(view);
    Require(docPos.m_x == 120 && docPos.m_y == 340);

    const WebCore::IntRect unobscured = _ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(
        view, WebCore::ExcludeScrollbars);
    Require(unobscured.m_location.m_x == 120 && unobscured.m_location.m_y == 340 &&
        unobscured.m_size.m_width == 800 && unobscured.m_size.m_height == 600);

    const WebCore::IntRect unobscuredInternal = _ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(
        view, WebCore::IncludeScrollbars);
    Require(unobscuredInternal.m_location.m_x == 120 && unobscuredInternal.m_location.m_y == 340 &&
        unobscuredInternal.m_size.m_width == 800 && unobscuredInternal.m_size.m_height == 600);

    const WebCore::FloatRect derivedExposed = _ZNK7WebCore10ScrollView18exposedContentRectEv(view);
    Require(derivedExposed.m_location.m_x == 120.0f && derivedExposed.m_location.m_y == 340.0f &&
        derivedExposed.m_size.m_width == 800.0f && derivedExposed.m_size.m_height == 600.0f);

    const WebCore::FloatRect explicitExposed{{10.5f, 20.5f}, {300.25f, 400.75f}};
    _ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE(view, &explicitExposed);
    const WebCore::FloatRect readExposed = _ZNK7WebCore10ScrollView18exposedContentRectEv(view);
    Require(readExposed.m_location.m_x == 10.5f && readExposed.m_location.m_y == 20.5f &&
        readExposed.m_size.m_width == 300.25f && readExposed.m_size.m_height == 400.75f);

    const WebCore::IntPoint thunkOffset{50, -25};
    _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(view + 64, &thunkOffset);
    const WebCore::IntPoint afterThunk = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(view);
    Require(afterThunk.m_x == 50 && afterThunk.m_y == -25);

    const WebCore::IntPoint platformNew{200, 100};
    _ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_(view, &thunkOffset, &platformNew);
    const WebCore::IntPoint afterPlatform = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(view);
    Require(afterPlatform.m_x == 200 && afterPlatform.m_y == 100);

    const WebCore::IntPoint intPt{250, 175};
    const WebCore::IntPoint toRootInt = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(view, &intPt);
    Require(toRootInt.m_x == 50 && toRootInt.m_y == 75);
    const WebCore::IntPoint backInt = _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE(view, &toRootInt);
    Require(backInt.m_x == 250 && backInt.m_y == 175);

    const WebCore::IntPoint totalInt = _ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE(view, &toRootInt);
    Require(totalInt.m_x == 250 && totalInt.m_y == 175);

    const WebCore::FloatPoint floatPt{250.5f, 175.25f};
    const WebCore::FloatPoint toRootFloat = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE(view, &floatPt);
    Require(toRootFloat.m_x == 50.5f && toRootFloat.m_y == 75.25f);
    const WebCore::FloatPoint backFloat = _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE(view, &toRootFloat);
    Require(backFloat.m_x == 250.5f && backFloat.m_y == 175.25f);

    const WebCore::IntRect intRect{{250, 175}, {40, 60}};
    const WebCore::IntRect toRootIntRect = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE(view, &intRect);
    Require(toRootIntRect.m_location.m_x == 50 && toRootIntRect.m_location.m_y == 75 &&
        toRootIntRect.m_size.m_width == 40 && toRootIntRect.m_size.m_height == 60);
    const WebCore::IntRect backIntRect = _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE(view, &toRootIntRect);
    Require(backIntRect.m_location.m_x == 250 && backIntRect.m_location.m_y == 175 &&
        backIntRect.m_size.m_width == 40 && backIntRect.m_size.m_height == 60);

    const WebCore::FloatRect floatRect{{250.5f, 175.25f}, {40.5f, 60.75f}};
    const WebCore::FloatRect toRootFloatRect = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE(view, &floatRect);
    Require(toRootFloatRect.m_location.m_x == 50.5f && toRootFloatRect.m_location.m_y == 75.25f &&
        toRootFloatRect.m_size.m_width == 40.5f && toRootFloatRect.m_size.m_height == 60.75f);
    const WebCore::FloatRect backFloatRect = _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE(view, &toRootFloatRect);
    Require(backFloatRect.m_location.m_x == 250.5f && backFloatRect.m_location.m_y == 175.25f &&
        backFloatRect.m_size.m_width == 40.5f && backFloatRect.m_size.m_height == 60.75f);

    const WebCore::IntPoint toWinPt = _ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE(view, &intPt);
    Require(toWinPt.m_x == 50 && toWinPt.m_y == 75);
    const WebCore::IntPoint fromWinPt = _ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE(view, &toWinPt);
    Require(fromWinPt.m_x == 250 && fromWinPt.m_y == 175);

    const WebCore::IntRect toWinRect = _ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE(view, &intRect);
    Require(toWinRect.m_location.m_x == 50 && toWinRect.m_location.m_y == 75 &&
        toWinRect.m_size.m_width == 40 && toWinRect.m_size.m_height == 60);
    const WebCore::IntRect fromWinRect = _ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE(view, &toWinRect);
    Require(fromWinRect.m_location.m_x == 250 && fromWinRect.m_location.m_y == 175 &&
        fromWinRect.m_size.m_width == 40 && fromWinRect.m_size.m_height == 60);

    _ZN7WebCore10ScrollView21setDelegatesScrollingEb(view, true);
    const WebCore::IntPoint delegatedToRoot = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(view, &intPt);
    Require(delegatedToRoot.m_x == 250 && delegatedToRoot.m_y == 175);
    const WebCore::IntPoint delegatedFromRoot = _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE(view, &intPt);
    Require(delegatedFromRoot.m_x == 250 && delegatedFromRoot.m_y == 175);
    const WebCore::IntPoint delegatedTotal = _ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE(view, &intPt);
    Require(delegatedTotal.m_x == 250 && delegatedTotal.m_y == 175);
    const WebCore::FloatPoint delegatedFloat = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE(view, &floatPt);
    Require(delegatedFloat.m_x == 250.5f && delegatedFloat.m_y == 175.25f);
    const WebCore::IntRect delegatedWin = _ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE(view, &intRect);
    Require(delegatedWin.m_location.m_x == 250 && delegatedWin.m_location.m_y == 175);
}

void TestInstanceIsolationAndConcurrency() {
    constexpr int kThreads = 4;
    constexpr int kIterations = 200;
    alignas(16) static unsigned char views[kThreads][0x100] = {};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            unsigned char* const view = views[t];
            for (int i = 0; i < kIterations; ++i) {
                const WebCore::IntPoint offset{t * 1000 + i, i * 2};
                _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(view, &offset);
                const WebCore::IntPoint pos = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(view);
                Require(pos.m_x == offset.m_x && pos.m_y == offset.m_y);
                const WebCore::IntPoint query{offset.m_x + 10, offset.m_y + 20};
                const WebCore::IntPoint mapped = _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(view, &query);
                Require(mapped.m_x == 10 && mapped.m_y == 20);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }

    for (int t = 0; t < kThreads; ++t) {
        const WebCore::IntPoint pos = _ZNK7WebCore10ScrollView22contentsScrollPositionEv(views[t]);
        Require(pos.m_x == t * 1000 + (kIterations - 1) && pos.m_y == (kIterations - 1) * 2);
    }
}

void TestGuestPointerFaults() {
    alignas(16) static unsigned char view[0x100] = {};
    unsigned char* const readOnlyPage = MapPage();
    ProtectReadOnly(readOnlyPage);

    unsigned char* const unmappedPage = MapPage();
    UnmapPage(unmappedPage);

    const WebCore::IntPoint goodPt{1, 2};
    const WebCore::IntSize goodSize{3, 4};
    const WebCore::IntRect goodRect{{1, 2}, {3, 4}};
    const WebCore::FloatPoint goodFloatPt{1.0f, 2.0f};
    const WebCore::FloatSize goodFloatSize{3.0f, 4.0f};
    const WebCore::FloatRect goodFloatRect{{1.0f, 2.0f}, {3.0f, 4.0f}};
    WebCore::ScrollbarMode h = WebCore::ScrollbarMode::Auto;
    WebCore::ScrollbarMode v = WebCore::ScrollbarMode::Auto;

    RequireGuestFault([&] { _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(nullptr, &goodPt); },
        "_ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(readOnlyPage, &goodPt); },
        "_ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(view, nullptr); },
        "_ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(view, reinterpret_cast<const WebCore::IntPoint*>(unmappedPage)); },
        "_ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");

    RequireGuestFault([&] { _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(nullptr, &goodPt); },
        "_ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");
    RequireGuestFault([&] { _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(reinterpret_cast<void*>(static_cast<std::uintptr_t>(32)), &goodPt); },
        "_ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");
    RequireGuestFault([&] { _ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE(readOnlyPage + 64, &goodPt); },
        "_ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE");

    RequireGuestFault([&] { _ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb(nullptr, h, v, false, false); },
        "_ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView17setUseFixedLayoutEb(readOnlyPage, true); },
        "_ZN7WebCore10ScrollView17setUseFixedLayoutEb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(view, nullptr); },
        "_ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE(readOnlyPage, &goodSize); },
        "_ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView20setCanHaveScrollbarsEb(unmappedPage, true); },
        "_ZN7WebCore10ScrollView20setCanHaveScrollbarsEb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView21setDelegatesScrollingEb(nullptr, true); },
        "_ZN7WebCore10ScrollView21setDelegatesScrollingEb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE(view, nullptr); },
        "_ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView23setPaintsEntireContentsEb(readOnlyPage, true); },
        "_ZN7WebCore10ScrollView23setPaintsEntireContentsEb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb(nullptr, true, false); },
        "_ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE(view, reinterpret_cast<const WebCore::FloatSize*>(unmappedPage)); },
        "_ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_(view, nullptr, &goodPt); },
        "_ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_");
    RequireGuestFault([&] { _ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_(view, &goodPt, nullptr); },
        "_ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_");

    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView10layoutSizeEv(unmappedPage); },
        "_ZNK7WebCore10ScrollView10layoutSizeEv");
    RequireGuestFault([&] { _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(nullptr, &h, &v); },
        "_ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_");
    RequireGuestFault([&] { _ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_(view, &h, reinterpret_cast<WebCore::ScrollbarMode*>(readOnlyPage)); },
        "_ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView14useFixedLayoutEv(nullptr); },
        "_ZNK7WebCore10ScrollView14useFixedLayoutEv");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE(view, nullptr); },
        "_ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE(unmappedPage, &goodPt); },
        "_ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE(nullptr, &goodRect); },
        "_ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE(view, reinterpret_cast<const WebCore::IntPoint*>(unmappedPage)); },
        "_ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE(view, nullptr); },
        "_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE(view, reinterpret_cast<const WebCore::IntRect*>(unmappedPage)); },
        "_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE(nullptr, &goodPt); },
        "_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE(view, nullptr); },
        "_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18exposedContentRectEv(unmappedPage); },
        "_ZNK7WebCore10ScrollView18exposedContentRectEv");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE(nullptr, &goodFloatPt); },
        "_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE(view, nullptr); },
        "_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE(view, nullptr); },
        "_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE(nullptr, &goodFloatRect); },
        "_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(nullptr, WebCore::ExcludeScrollbars); },
        "_ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView21unobscuredContentSizeEv(unmappedPage); },
        "_ZNK7WebCore10ScrollView21unobscuredContentSizeEv");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView22contentsScrollPositionEv(nullptr); },
        "_ZNK7WebCore10ScrollView22contentsScrollPositionEv");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE(view, nullptr); },
        "_ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE(unmappedPage, WebCore::IncludeScrollbars); },
        "_ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE");
    RequireGuestFault([&] { return _ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv(nullptr); },
        "_ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv");

    static_cast<void>(goodFloatSize);
    UnmapPage(readOnlyPage);
}

void TestUnimplementedExportsThrow() {
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView5paintERNS_15GraphicsContextERKNS_7IntRectENS_6Widget25SecurityOriginPaintPolicyEPNS_18EventRegionContextE(); },
        "_ZN7WebCore10ScrollView5paintERNS_15GraphicsContextERKNS_7IntRectENS_6Widget25SecurityOriginPaintPolicyEPNS_18EventRegionContextE");
    RequireNotImplemented([&] { return _ZNK7WebCore10ScrollView16contentsToScreenERKNS_7IntRectE(); },
        "_ZNK7WebCore10ScrollView16contentsToScreenERKNS_7IntRectE");
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView8addChildERNS_6WidgetE(); },
        "_ZN7WebCore10ScrollView8addChildERNS_6WidgetE");
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView11removeChildERNS_6WidgetE(); },
        "_ZN7WebCore10ScrollView11removeChildERNS_6WidgetE");
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView4showEv(); },
        "_ZN7WebCore10ScrollView4showEv");
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView4hideEv(); },
        "_ZN7WebCore10ScrollView4hideEv");
    RequireNotImplemented([&] { return _ZN7WebCore10ScrollView16setParentVisibleEb(); },
        "_ZN7WebCore10ScrollView16setParentVisibleEb");
}

}  // namespace

int main() {
    TestDefaultsAndFixedLayout();
    TestScrollbarModesAndFlags();
    TestScrollOffsetContentRectsAndCoords();
    TestInstanceIsolationAndConcurrency();
    TestGuestPointerFaults();
    TestUnimplementedExportsThrow();
    return 0;
}
