#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/libSceNKWebKit.hpp"

#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "Path check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

static bool Near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

template <typename Action>
static bool ExpectFault(Action action) {
    errno = EEXIST;
    try {
        action();
    } catch (const std::runtime_error&) {
        Require(errno == EEXIST);
        return true;
    }
    return false;
}

struct ElementCollector {
    WebCore::PathApplierCallableWrapper base;
    std::vector<WebCore::PathElement> elements;
};

static void APS5_VABI CollectorDestroy(WebCore::PathApplierCallableWrapper*) {}

static void APS5_VABI CollectorCall(WebCore::PathApplierCallableWrapper* self, const WebCore::PathElement& element) {
    auto* collector = reinterpret_cast<ElementCollector*>(self);
    collector->elements.push_back(element);
}

static const WebCore::PathApplierCallableWrapperVtable CollectorVtable{
    CollectorDestroy,
    CollectorDestroy,
    CollectorCall,
};

static std::vector<WebCore::PathElement> CollectElements(const WebCore::Path& path) {
    ElementCollector collector{{&CollectorVtable}, {}};
    WebCore::PathApplierFunction fn{&collector.base};
    _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(&path, &fn);
    return collector.elements;
}

struct GuardedPages {
    unsigned char* base{nullptr};
    std::size_t pageSize{0};

    GuardedPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 3, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
        DWORD oldProtect = 0;
        Require(VirtualProtect(base, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
        Require(VirtualProtect(base + pageSize, pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        Require(size > 0);
        pageSize = static_cast<std::size_t>(size);
        void* mapped = mmap(nullptr, pageSize * 3, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
        Require(mprotect(base, pageSize, PROT_NONE) == 0);
        Require(mprotect(base + pageSize, pageSize, PROT_READ) == 0);
#endif
    }

    ~GuardedPages() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 3);
#endif
    }

    void* NoAccess() const { return base; }
    void* ReadOnly() const { return base + pageSize; }
    void* Writable() const { return base + pageSize * 2; }

    void SetWritablePageProtection(bool writable) {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(Writable(), pageSize, writable ? PAGE_READWRITE : PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(Writable(), pageSize, writable ? (PROT_READ | PROT_WRITE) : PROT_READ) == 0);
#endif
    }
};

struct RawPathElementRecord {
    float coords[6]{};
    std::uint8_t type{0};
};

struct RawElementCollector {
    WebCore::PathApplierCallableWrapper base;
    std::vector<RawPathElementRecord> records;
};

static void APS5_VABI RawCollectorCall(WebCore::PathApplierCallableWrapper* self, const WebCore::PathElement& element) {
    auto* collector = reinterpret_cast<RawElementCollector*>(self);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&element);
    RawPathElementRecord record{};
    std::memcpy(record.coords, bytes, sizeof(record.coords));
    std::memcpy(&record.type, bytes + 24, sizeof(record.type));
    collector->records.push_back(record);
}

static const WebCore::PathApplierCallableWrapperVtable RawCollectorVtable{
    CollectorDestroy,
    CollectorDestroy,
    RawCollectorCall,
};

static void TestPathElementRawAbiLayout() {
    WebCore::Path path{};
    _ZN7WebCore4PathC1Ev(&path);
    const WebCore::FloatPoint p0{10.0f, 2.0f};
    const WebCore::FloatPoint p1{20.0f, 30.0f};
    const WebCore::FloatPoint c1{1.0f, 2.0f};
    const WebCore::FloatPoint c2{3.0f, 4.0f};
    const WebCore::FloatPoint c3{5.0f, 6.0f};
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&path, &p0);
    _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&path, &p1);
    _ZN7WebCore4Path16addBezierCurveToERKNS_10FloatPointES3_S3_(&path, &c1, &c2, &c3);
    _ZN7WebCore4Path12closeSubpathEv(&path);

    RawElementCollector collector{{&RawCollectorVtable}, {}};
    WebCore::PathApplierFunction fn{&collector.base};
    _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(&path, &fn);

    Require(collector.records.size() >= 4);
    Require(collector.records[0].type == 0);
    Require(Near(collector.records[0].coords[0], 10.0f) && Near(collector.records[0].coords[1], 2.0f));
    Require(collector.records[1].type == 1);
    Require(Near(collector.records[1].coords[0], 20.0f) && Near(collector.records[1].coords[1], 30.0f));
    Require(collector.records[2].type == 3);
    Require(Near(collector.records[2].coords[0], 1.0f) && Near(collector.records[2].coords[1], 2.0f));
    Require(Near(collector.records[2].coords[2], 3.0f) && Near(collector.records[2].coords[3], 4.0f));
    Require(Near(collector.records[2].coords[4], 5.0f) && Near(collector.records[2].coords[5], 6.0f));
    Require(collector.records[3].type == 4);

    _ZN7WebCore4PathD1Ev(&path);
}

static void TestDefaultAndNullBehavior() {
    for (auto ctor : {&_ZN7WebCore4PathC1Ev, &_ZN7WebCore4PathC2Ev}) {
        WebCore::Path path{reinterpret_cast<WebCore::CairoPath*>(0x1234)};
        ctor(&path);
        Require(_ZNK7WebCore4Path6isNullEv(&path));
        Require(_ZNK7WebCore4Path12elementCountEv(&path) == 0);
        const auto bounds = _ZNK7WebCore4Path16fastBoundingRectEv(&path);
        Require(bounds.m_location.m_x == 0.0f && bounds.m_location.m_y == 0.0f);
        Require(bounds.m_size.m_width == 0.0f && bounds.m_size.m_height == 0.0f);
        _ZN7WebCore4Path5clearEv(&path);
        Require(_ZNK7WebCore4Path6isNullEv(&path));
        _ZN7WebCore4Path12closeSubpathEv(&path);
        Require(_ZNK7WebCore4Path6isNullEv(&path));
        Require(CollectElements(path).empty());
        _ZN7WebCore4PathD1Ev(&path);
    }
}

static void TestLinesCloseAndClear() {
    WebCore::Path path{};
    _ZN7WebCore4PathC1Ev(&path);

    const WebCore::FloatPoint p0{10.0f, 20.0f};
    const WebCore::FloatPoint p1{50.0f, 20.0f};
    const WebCore::FloatPoint p2{30.0f, 60.0f};
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&path, &p0);
    _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&path, &p1);
    _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&path, &p2);
    _ZN7WebCore4Path12closeSubpathEv(&path);

    Require(!_ZNK7WebCore4Path6isNullEv(&path));
    const auto elements = CollectElements(path);
    Require(elements.size() >= 4);
    Require(_ZNK7WebCore4Path12elementCountEv(&path) == elements.size());
    Require(elements[0].type == WebCore::PathElementType::MoveToPoint);
    Require(Near(elements[0].points[0].m_x, 10.0f) && Near(elements[0].points[0].m_y, 20.0f));
    Require(elements[1].type == WebCore::PathElementType::AddLineToPoint);
    Require(Near(elements[1].points[0].m_x, 50.0f) && Near(elements[1].points[0].m_y, 20.0f));
    Require(elements[2].type == WebCore::PathElementType::AddLineToPoint);
    Require(Near(elements[2].points[0].m_x, 30.0f) && Near(elements[2].points[0].m_y, 60.0f));
    Require(elements[3].type == WebCore::PathElementType::CloseSubpath);

    const auto bounds = _ZNK7WebCore4Path16fastBoundingRectEv(&path);
    Require(Near(bounds.m_location.m_x, 10.0f));
    Require(Near(bounds.m_location.m_y, 20.0f));
    Require(Near(bounds.m_size.m_width, 40.0f));
    Require(Near(bounds.m_size.m_height, 40.0f));

    _ZN7WebCore4Path5clearEv(&path);
    Require(!_ZNK7WebCore4Path6isNullEv(&path));
    Require(_ZNK7WebCore4Path12elementCountEv(&path) == 0);
    Require(CollectElements(path).empty());
    const auto emptyBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&path);
    Require(emptyBounds.m_size.m_width == 0.0f && emptyBounds.m_size.m_height == 0.0f);

    _ZN7WebCore4PathD2Ev(&path);
}

static void TestQuadAndCubicCurves() {
    WebCore::Path quad{};
    _ZN7WebCore4PathC1Ev(&quad);
    const WebCore::FloatPoint start{0.0f, 0.0f};
    const WebCore::FloatPoint control{30.0f, 60.0f};
    const WebCore::FloatPoint end{60.0f, 0.0f};
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&quad, &start);
    _ZN7WebCore4Path14addQuadCurveToERKNS_10FloatPointES3_(&quad, &control, &end);

    const auto quadElements = CollectElements(quad);
    Require(quadElements.size() == 2);
    Require(quadElements[0].type == WebCore::PathElementType::MoveToPoint);
    Require(quadElements[1].type == WebCore::PathElementType::AddCurveToPoint);
    Require(Near(quadElements[1].points[0].m_x, 20.0f) && Near(quadElements[1].points[0].m_y, 40.0f));
    Require(Near(quadElements[1].points[1].m_x, 40.0f) && Near(quadElements[1].points[1].m_y, 40.0f));
    Require(Near(quadElements[1].points[2].m_x, 60.0f) && Near(quadElements[1].points[2].m_y, 0.0f));
    const auto quadBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&quad);
    Require(Near(quadBounds.m_location.m_x, 0.0f) && Near(quadBounds.m_location.m_y, 0.0f));
    Require(Near(quadBounds.m_size.m_width, 60.0f) && Near(quadBounds.m_size.m_height, 30.0f));
    _ZN7WebCore4PathD1Ev(&quad);

    WebCore::Path cubic{};
    _ZN7WebCore4PathC2Ev(&cubic);
    const WebCore::FloatPoint c0{10.0f, 10.0f};
    const WebCore::FloatPoint c1{10.0f, 50.0f};
    const WebCore::FloatPoint c2{90.0f, 50.0f};
    const WebCore::FloatPoint c3{90.0f, 10.0f};
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&cubic, &c0);
    _ZN7WebCore4Path16addBezierCurveToERKNS_10FloatPointES3_S3_(&cubic, &c1, &c2, &c3);
    const auto cubicElements = CollectElements(cubic);
    Require(cubicElements.size() == 2);
    Require(cubicElements[1].type == WebCore::PathElementType::AddCurveToPoint);
    Require(Near(cubicElements[1].points[0].m_x, 10.0f) && Near(cubicElements[1].points[0].m_y, 50.0f));
    Require(Near(cubicElements[1].points[1].m_x, 90.0f) && Near(cubicElements[1].points[1].m_y, 50.0f));
    Require(Near(cubicElements[1].points[2].m_x, 90.0f) && Near(cubicElements[1].points[2].m_y, 10.0f));
    const auto cubicBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&cubic);
    Require(Near(cubicBounds.m_location.m_x, 10.0f) && Near(cubicBounds.m_location.m_y, 10.0f));
    Require(Near(cubicBounds.m_size.m_width, 80.0f) && Near(cubicBounds.m_size.m_height, 30.0f));
    _ZN7WebCore4PathD2Ev(&cubic);
}

static void TestRoundedRects() {
    WebCore::Path emptyPath{};
    _ZN7WebCore4PathC1Ev(&emptyPath);
    const WebCore::FloatRect emptyRect{{5.0f, 5.0f}, {0.0f, 20.0f}};
    const WebCore::FloatSize radii{4.0f, 4.0f};
    _ZN7WebCore4Path14addRoundedRectERKNS_9FloatRectERKNS_9FloatSizeENS0_19RoundedRectStrategyE(
        &emptyPath, &emptyRect, &radii, WebCore::PreferNativeRoundedRect);
    Require(_ZNK7WebCore4Path6isNullEv(&emptyPath));
    _ZN7WebCore4PathD1Ev(&emptyPath);

    WebCore::Path rounded{};
    _ZN7WebCore4PathC1Ev(&rounded);
    const WebCore::FloatRect rect{{10.0f, 20.0f}, {100.0f, 50.0f}};
    const WebCore::FloatSize negXRadius{-5.0f, 10.0f};
    _ZN7WebCore4Path14addRoundedRectERKNS_9FloatRectERKNS_9FloatSizeENS0_19RoundedRectStrategyE(
        &rounded, &rect, &negXRadius, WebCore::PreferBezierRoundedRect);
    Require(!_ZNK7WebCore4Path6isNullEv(&rounded));
    const auto elements = CollectElements(rounded);
    std::size_t curveCount = 0;
    bool hasClose = false;
    for (const auto& element : elements) {
        if (element.type == WebCore::PathElementType::AddCurveToPoint) ++curveCount;
        if (element.type == WebCore::PathElementType::CloseSubpath) hasClose = true;
    }
    Require(curveCount == 4);
    Require(hasClose);
    const auto bounds = _ZNK7WebCore4Path16fastBoundingRectEv(&rounded);
    Require(Near(bounds.m_location.m_x, 10.0f) && Near(bounds.m_location.m_y, 20.0f));
    Require(Near(bounds.m_size.m_width, 100.0f) && Near(bounds.m_size.m_height, 50.0f));
    _ZN7WebCore4PathD1Ev(&rounded);

    WebCore::Path unrenderable{};
    _ZN7WebCore4PathC1Ev(&unrenderable);
    WebCore::FloatRoundedRect badRounded{};
    badRounded.m_rect = WebCore::FloatRect{{0.0f, 0.0f}, {20.0f, 20.0f}};
    badRounded.m_radii.m_topLeft = WebCore::FloatSize{15.0f, 5.0f};
    badRounded.m_radii.m_topRight = WebCore::FloatSize{15.0f, 5.0f};
    _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(
        &unrenderable, &badRounded, WebCore::PreferNativeRoundedRect);
    const auto fallbackElements = CollectElements(unrenderable);
    for (const auto& element : fallbackElements) {
        Require(element.type != WebCore::PathElementType::AddCurveToPoint);
    }
    const auto fallbackBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&unrenderable);
    Require(Near(fallbackBounds.m_location.m_x, 0.0f) && Near(fallbackBounds.m_location.m_y, 0.0f));
    Require(Near(fallbackBounds.m_size.m_width, 20.0f) && Near(fallbackBounds.m_size.m_height, 20.0f));
    _ZN7WebCore4PathD1Ev(&unrenderable);

    WebCore::Path partialRounded{};
    _ZN7WebCore4PathC1Ev(&partialRounded);
    WebCore::FloatRoundedRect partial{};
    partial.m_rect = WebCore::FloatRect{{5.0f, 10.0f}, {40.0f, 30.0f}};
    partial.m_radii.m_topLeft = WebCore::FloatSize{6.0f, 6.0f};
    partial.m_radii.m_bottomRight = WebCore::FloatSize{8.0f, 4.0f};
    _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(
        &partialRounded, &partial, WebCore::PreferBezierRoundedRect);
    std::size_t partialCurves = 0;
    for (const auto& element : CollectElements(partialRounded)) {
        if (element.type == WebCore::PathElementType::AddCurveToPoint) ++partialCurves;
    }
    Require(partialCurves == 2);
    const auto partialBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&partialRounded);
    Require(Near(partialBounds.m_location.m_x, 5.0f) && Near(partialBounds.m_location.m_y, 10.0f));
    Require(Near(partialBounds.m_size.m_width, 40.0f) && Near(partialBounds.m_size.m_height, 30.0f));
    _ZN7WebCore4PathD1Ev(&partialRounded);

    WebCore::Path negativeCorner{};
    _ZN7WebCore4PathC1Ev(&negativeCorner);
    WebCore::FloatRoundedRect negRounded{};
    negRounded.m_rect = WebCore::FloatRect{{0.0f, 0.0f}, {20.0f, 10.0f}};
    negRounded.m_radii.m_topLeft = WebCore::FloatSize{-1.0f, 4.0f};
    _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(
        &negativeCorner, &negRounded, WebCore::PreferBezierRoundedRect);
    for (const auto& element : CollectElements(negativeCorner)) {
        Require(element.type != WebCore::PathElementType::AddCurveToPoint);
    }
    const auto negBounds = _ZNK7WebCore4Path16fastBoundingRectEv(&negativeCorner);
    Require(Near(negBounds.m_location.m_x, 0.0f) && Near(negBounds.m_location.m_y, 0.0f));
    Require(Near(negBounds.m_size.m_width, 20.0f) && Near(negBounds.m_size.m_height, 10.0f));
    _ZN7WebCore4PathD1Ev(&negativeCorner);
}

static void TestCopyAndMoveSemantics() {
    WebCore::Path original{};
    _ZN7WebCore4PathC1Ev(&original);
    const WebCore::FloatPoint a{0.0f, 0.0f};
    const WebCore::FloatPoint b{10.0f, 0.0f};
    const WebCore::FloatPoint c{10.0f, 10.0f};
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&original, &a);
    _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&original, &b);

    WebCore::Path copiedC1{};
    _ZN7WebCore4PathC1ERKS0_(&copiedC1, &original);
    WebCore::Path copiedC2{};
    _ZN7WebCore4PathC2ERKS0_(&copiedC2, &original);
    Require(!_ZNK7WebCore4Path6isNullEv(&copiedC1));
    Require(!_ZNK7WebCore4Path6isNullEv(&copiedC2));
    Require(copiedC1.m_path != original.m_path);
    Require(copiedC2.m_path != original.m_path);

    _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&original, &c);
    Require(_ZNK7WebCore4Path12elementCountEv(&original) == 3);
    Require(_ZNK7WebCore4Path12elementCountEv(&copiedC1) == 2);
    Require(_ZNK7WebCore4Path12elementCountEv(&copiedC2) == 2);

    Require(_ZN7WebCore4PathaSERKS0_(&copiedC1, &copiedC1) == &copiedC1);
    Require(_ZNK7WebCore4Path12elementCountEv(&copiedC1) == 2);
    Require(_ZN7WebCore4PathaSERKS0_(&copiedC1, &original) == &copiedC1);
    Require(_ZNK7WebCore4Path12elementCountEv(&copiedC1) == 3);

    WebCore::Path nullPath{};
    _ZN7WebCore4PathC1Ev(&nullPath);
    Require(_ZN7WebCore4PathaSERKS0_(&copiedC2, &nullPath) == &copiedC2);
    Require(_ZNK7WebCore4Path6isNullEv(&copiedC2));

    WebCore::Path movedC1{};
    _ZN7WebCore4PathC1EOS0_(&movedC1, &copiedC1);
    Require(_ZNK7WebCore4Path6isNullEv(&copiedC1));
    Require(!_ZNK7WebCore4Path6isNullEv(&movedC1));
    Require(_ZNK7WebCore4Path12elementCountEv(&movedC1) == 3);

    WebCore::Path movedC2{};
    _ZN7WebCore4PathC2EOS0_(&movedC2, &movedC1);
    Require(_ZNK7WebCore4Path6isNullEv(&movedC1));
    Require(_ZNK7WebCore4Path12elementCountEv(&movedC2) == 3);

    Require(_ZN7WebCore4PathaSEOS0_(&movedC2, &movedC2) == &movedC2);
    Require(_ZNK7WebCore4Path12elementCountEv(&movedC2) == 3);
    Require(_ZN7WebCore4PathaSEOS0_(&copiedC2, &movedC2) == &copiedC2);
    Require(_ZNK7WebCore4Path6isNullEv(&movedC2));
    Require(_ZNK7WebCore4Path12elementCountEv(&copiedC2) == 3);

    _ZN7WebCore4PathD1Ev(&copiedC2);
    _ZN7WebCore4PathD1Ev(&movedC2);
    _ZN7WebCore4PathD1Ev(&movedC1);
    _ZN7WebCore4PathD1Ev(&copiedC1);
    _ZN7WebCore4PathD1Ev(&nullPath);
    _ZN7WebCore4PathD1Ev(&original);
}

static void TestGuestPointerSafety() {
    GuardedPages pages;
    auto* noAccessPath = static_cast<WebCore::Path*>(pages.NoAccess());
    auto* readOnlyPath = static_cast<WebCore::Path*>(pages.ReadOnly());
    const auto* noAccessPoint = static_cast<const WebCore::FloatPoint*>(pages.NoAccess());
    const auto* noAccessRect = static_cast<const WebCore::FloatRect*>(pages.NoAccess());
    const auto* noAccessSize = static_cast<const WebCore::FloatSize*>(pages.NoAccess());
    const auto* noAccessRounded = static_cast<const WebCore::FloatRoundedRect*>(pages.NoAccess());
    const auto* noAccessFn = static_cast<const WebCore::PathApplierFunction*>(pages.NoAccess());

    WebCore::Path valid{};
    _ZN7WebCore4PathC1Ev(&valid);
    const WebCore::FloatPoint pt{1.0f, 2.0f};

    Require(ExpectFault([&] { _ZN7WebCore4PathC1Ev(nullptr); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathC2Ev(readOnlyPath); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathC1ERKS0_(&valid, nullptr); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathC2ERKS0_(readOnlyPath, &valid); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathC1EOS0_(&valid, noAccessPath); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathC2EOS0_(&valid, readOnlyPath); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathD1Ev(nullptr); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathD2Ev(noAccessPath); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathaSERKS0_(readOnlyPath, &valid); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathaSEOS0_(&valid, readOnlyPath); }));

    Require(ExpectFault([&] { _ZN7WebCore4Path5clearEv(nullptr); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path6moveToERKNS_10FloatPointE(nullptr, &pt); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&valid, noAccessPoint); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path6moveToERKNS_10FloatPointE(readOnlyPath, &pt); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path9addLineToERKNS_10FloatPointE(&valid, nullptr); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path14addQuadCurveToERKNS_10FloatPointES3_(&valid, noAccessPoint, &pt); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path16addBezierCurveToERKNS_10FloatPointES3_S3_(&valid, &pt, &pt, noAccessPoint); }));
    Require(ExpectFault([&] {
        _ZN7WebCore4Path14addRoundedRectERKNS_9FloatRectERKNS_9FloatSizeENS0_19RoundedRectStrategyE(
            &valid, noAccessRect, noAccessSize, WebCore::PreferNativeRoundedRect);
    }));
    Require(ExpectFault([&] {
        _ZN7WebCore4Path14addRoundedRectERKNS_16FloatRoundedRectENS0_19RoundedRectStrategyE(
            &valid, noAccessRounded, WebCore::PreferBezierRoundedRect);
    }));
    Require(ExpectFault([&] { _ZN7WebCore4Path12closeSubpathEv(noAccessPath); }));
    Require(ExpectFault([&] { _ZNK7WebCore4Path6isNullEv(noAccessPath); }));
    Require(ExpectFault([&] { _ZNK7WebCore4Path12elementCountEv(nullptr); }));
    Require(ExpectFault([&] { _ZNK7WebCore4Path16fastBoundingRectEv(noAccessPath); }));

    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(&valid, &pt);
    Require(ExpectFault([&] { _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(&valid, noAccessFn); }));
    WebCore::PathApplierFunction nullWrapper{nullptr};
    Require(ExpectFault([&] { _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(&valid, &nullWrapper); }));
    WebCore::PathApplierCallableWrapper badVtableWrapper{nullptr};
    WebCore::PathApplierFunction badVtableFn{&badVtableWrapper};
    Require(ExpectFault([&] { _ZNK7WebCore4Path5applyERKN3WTF8FunctionIFvRKNS_11PathElementEEEE(&valid, &badVtableFn); }));

    WebCore::Path forged{reinterpret_cast<WebCore::CairoPath*>(0xDEADBEEF)};
    Require(ExpectFault([&] { _ZNK7WebCore4Path12elementCountEv(&forged); }));
    Require(ExpectFault([&] { _ZNK7WebCore4Path16fastBoundingRectEv(&forged); }));
    Require(ExpectFault([&] { _ZN7WebCore4Path5clearEv(&forged); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathD1Ev(&forged); }));
    Require(ExpectFault([&] { _ZN7WebCore4PathaSERKS0_(&forged, &valid); }));
    Require(forged.m_path == reinterpret_cast<WebCore::CairoPath*>(0xDEADBEEF));
    Require(ExpectFault([&] { _ZN7WebCore4PathaSEOS0_(&forged, &valid); }));
    Require(forged.m_path == reinterpret_cast<WebCore::CairoPath*>(0xDEADBEEF));
    Require(!_ZNK7WebCore4Path6isNullEv(&valid));

    auto* protectedPath = static_cast<WebCore::Path*>(pages.Writable());
    _ZN7WebCore4PathC1Ev(protectedPath);
    _ZN7WebCore4Path6moveToERKNS_10FloatPointE(protectedPath, &pt);
    Require(_ZNK7WebCore4Path12elementCountEv(protectedPath) == 1);
    pages.SetWritablePageProtection(false);
    Require(ExpectFault([&] { _ZN7WebCore4PathD1Ev(protectedPath); }));
    pages.SetWritablePageProtection(true);
    Require(!_ZNK7WebCore4Path6isNullEv(protectedPath));
    Require(_ZNK7WebCore4Path12elementCountEv(protectedPath) == 1);
    _ZN7WebCore4PathD1Ev(protectedPath);
    Require(_ZNK7WebCore4Path6isNullEv(protectedPath));

    _ZN7WebCore4PathD1Ev(&valid);
}

int main() {
    TestDefaultAndNullBehavior();
    TestLinesCloseAndClear();
    TestPathElementRawAbiLayout();
    TestQuadAndCubicCurves();
    TestRoundedRects();
    TestCopyAndMoveSemantics();
    TestGuestPointerSafety();
    return 0;
}
