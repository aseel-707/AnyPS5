#include "prx/libSceAmpr/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/GuestLocale.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "SceTypes.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace {

constexpr std::int32_t GoodBit = 0;
constexpr std::int32_t EofBit = 1;
constexpr std::int32_t FailBit = 2;

long liveAllocations = 0;

void* APS5_VABI TestAllocate(std::size_t size) {
    ++liveAllocations;
    return std::malloc(size);
}

void APS5_VABI TestFree(void* pointer) {
    if (pointer != nullptr) --liveAllocations;
    std::free(pointer);
}

void* APS5_VABI TestCalloc(std::size_t count, std::size_t size) {
    ++liveAllocations;
    return std::calloc(count, size);
}

void* APS5_VABI TestReallocate(void* pointer, std::size_t size) {
    if (pointer == nullptr) ++liveAllocations;
    return std::realloc(pointer, size);
}

void* APS5_VABI TestAlign(std::size_t, std::size_t size) {
    ++liveAllocations;
    return std::malloc(size);
}

void* APS5_VABI TestRealign(void* pointer, std::size_t size, std::size_t) {
    if (pointer == nullptr) ++liveAllocations;
    return std::realloc(pointer, size);
}

int APS5_VABI TestPosixAlign(void** pointer, std::size_t, std::size_t size) {
    ++liveAllocations;
    *pointer = std::malloc(size);
    return *pointer ? 0 : 12;
}

void RequireAt(bool value, int line) {
    if (value) return;
    std::fprintf(stderr, "GuestAmprTimeGet.cpp:%d: requirement failed\n", line);
    std::abort();
}

#define Require(value) RequireAt((value), __LINE__)

struct TestStreambuf {
    GuestLocale::Streambuf base{};
    char* current = nullptr;
    char* end = nullptr;
    std::string storage;

    explicit TestStreambuf(const std::string& input) : storage(input) {
        current = storage.data();
        end = storage.data() + storage.size();
        base.reserved[6] = &current;
        base.reservedCounts[2] = &end;
    }

    GuestLocale::InputIterator Begin() {
        GuestLocale::InputIterator it{};
        it.words[0] = reinterpret_cast<std::uint64_t>(&base);
        it.words[1] = 0;
        return it;
    }

    static GuestLocale::InputIterator End() {
        GuestLocale::InputIterator it{};
        return it;
    }

    std::size_t Consumed() const {
        return static_cast<std::size_t>(current - storage.data());
    }
};

struct TestLocaleHolder {
    GuestLocale::Implementation impl{};
    GuestLocale::Implementation* pointer = nullptr;

    explicit TestLocaleHolder(const char* name) {
        impl.name = name;
        pointer = &impl;
    }

    const GuestLocale::Implementation* const* Address() const {
        return &pointer;
    }
};

template<typename TCall>
bool ExpectThrowsPreservingErrno(TCall call) {
    errno = EILSEQ;
    bool threw = false;
    try {
        call();
    } catch (const std::exception&) {
        threw = true;
    }
    Require(errno == EILSEQ);
    return threw;
}

void TestGetcat() {
    errno = EILSEQ;
    Require(_ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(nullptr, nullptr) == 5u);
    Require(errno == EILSEQ);

    GuestLocale::Facet existing{};
    GuestLocale::Facet* facet = &existing;
    Require(_ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, nullptr) == 5u);
    Require(facet == &existing);
    Require(errno == EILSEQ);

    facet = nullptr;
    TestLocaleHolder classic("C");
    Require(_ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, classic.Address()) == 5u);
    Require(facet != nullptr);
    Require(facet->vtable != nullptr);
    Require(facet->references == 0u);
    Require(errno == EILSEQ);

    auto* mutableFacet = facet;
    const auto* vtable = reinterpret_cast<const GuestLocale::TimeGetVtable*>(facet->vtable);
    Require(vtable->dateOrder(facet) == 2);
    vtable->facet.retain(mutableFacet);
    Require(facet->references == 1u);
    vtable->facet.retain(mutableFacet);
    Require(facet->references == 2u);
    Require(vtable->facet.release(mutableFacet) == nullptr);
    Require(facet->references == 1u);
    GuestLocale::Facet* toDelete = vtable->facet.release(mutableFacet);
    Require(toDelete == mutableFacet);
    Require(facet->references == 0u);
    vtable->facet.deleteObject(toDelete);

    facet = nullptr;
    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, nullptr);
    }));
    Require(facet == nullptr);

    const GuestLocale::Implementation* nullImpl = nullptr;
    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, &nullImpl);
    }));
    Require(facet == nullptr);

    TestLocaleHolder emptyName("");
    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, emptyName.Address());
    }));
    Require(facet == nullptr);

    TestLocaleHolder unsupported("en_US.UTF-8");
    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, unsupported.Address());
    }));
    Require(facet == nullptr);

    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(
            reinterpret_cast<GuestLocale::Facet**>(0x1000), classic.Address());
    }));

    facet = nullptr;
    Require(ExpectThrowsPreservingErrno([&] {
        _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(
            &facet, reinterpret_cast<const GuestLocale::Implementation* const*>(0x1000));
    }));
    Require(facet == nullptr);
}

GuestLocale::InputIterator RunGet(const GuestLocale::Facet* facet, TestStreambuf& stream, GuestLocale::IosBase& ios, std::int32_t& state, GuestTm& tm, const char* format) {
    errno = EILSEQ;
    const auto result = _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
        facet, stream.Begin(), TestStreambuf::End(), &ios, &state, &tm, format, format + std::strlen(format));
    Require(errno == EILSEQ);
    return result;
}

void TestGetParsing() {
    GuestLocale::Facet* facet = nullptr;
    TestLocaleHolder classic("C");
    Require(_ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(&facet, classic.Address()) == 5u);
    Require(facet != nullptr);

    GuestLocale::IosBase ios{};
    ios.locale = &classic.pointer;

    {
        TestStreambuf stream("2026-12-11 15:45:58!");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Y-%m-%d %H:%M:%S");
        Require(state == GoodBit);
        Require(tm.tm_year == 126);
        Require(tm.tm_mon == 11);
        Require(tm.tm_mday == 11);
        Require(tm.tm_hour == 15);
        Require(tm.tm_min == 45);
        Require(tm.tm_sec == 58);
        Require(stream.Consumed() == 19u);
    }

    {
        TestStreambuf stream("Fri Dec  5 09:08:07 2025");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%a %b %e %T %Y");
        Require((state & FailBit) == 0);
        Require(tm.tm_wday == 5);
        Require(tm.tm_mon == 11);
        Require(tm.tm_mday == 5);
        Require(tm.tm_hour == 9);
        Require(tm.tm_min == 8);
        Require(tm.tm_sec == 7);
        Require(tm.tm_year == 125);
    }

    {
        TestStreambuf stream("wednesday, february 14, 2024");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%A, %B %d, %Y");
        Require((state & FailBit) == 0);
        Require(tm.tm_wday == 3);
        Require(tm.tm_mon == 1);
        Require(tm.tm_mday == 14);
        Require(tm.tm_year == 124);
    }

    {
        TestStreambuf stream("12:30:00 am");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%I:%M:%S %p");
        Require((state & FailBit) == 0);
        Require(tm.tm_hour == 0);
        Require(tm.tm_min == 30);
        Require(tm.tm_sec == 0);
    }

    {
        TestStreambuf stream("12:30:00 pm");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%I:%M:%S %p");
        Require((state & FailBit) == 0);
        Require(tm.tm_hour == 12);
        Require(tm.tm_min == 30);
        Require(tm.tm_sec == 0);
    }

    {
        TestStreambuf stream("03:15:45 PM");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%r");
        Require((state & FailBit) == 0);
        Require(tm.tm_hour == 15);
        Require(tm.tm_min == 15);
        Require(tm.tm_sec == 45);
    }

    {
        TestStreambuf stream("07/04/76 23:59 % 199 6");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%D %R %% %j %w");
        Require((state & FailBit) == 0);
        Require(tm.tm_mon == 6);
        Require(tm.tm_mday == 4);
        Require(tm.tm_year == 76);
        Require(tm.tm_hour == 23);
        Require(tm.tm_min == 59);
        Require(tm.tm_yday == 198);
        Require(tm.tm_wday == 6);
    }

    {
        TestStreambuf stream("001");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_yday = 42;
        RunGet(facet, stream, ios, state, tm, "%j");
        Require((state & FailBit) == 0);
        Require(tm.tm_yday == 0);
    }

    {
        TestStreambuf stream("366");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_yday = 42;
        RunGet(facet, stream, ios, state, tm, "%j");
        Require((state & FailBit) == 0);
        Require(tm.tm_yday == 365);
    }

    {
        TestStreambuf stream("367");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_yday = 42;
        RunGet(facet, stream, ios, state, tm, "%j");
        Require((state & FailBit) != 0);
        Require(tm.tm_yday == 42);
    }

    {
        TestStreambuf stream("13/01/2026");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_mon = 0;
        const auto* vtable = reinterpret_cast<const GuestLocale::TimeGetVtable*>(facet->vtable);
        vtable->getDate(facet, stream.Begin(), TestStreambuf::End(), &ios, &state, &tm);
        Require((state & FailBit) != 0);
        Require(tm.tm_mon == 0);
    }

    {
        TestStreambuf stream("05\t  09");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Ey%t%Om");
        Require((state & FailBit) == 0);
        Require(tm.tm_year == 105);
        Require(tm.tm_mon == 8);
    }

    {
        TestStreambuf stream("2026-01-01");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Y/%m/%d");
        Require((state & FailBit) != 0);
    }

    {
        TestStreambuf stream("2026!");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Y%");
        Require((state & FailBit) != 0);
    }

    {
        TestStreambuf stream("2026!");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Y%E");
        Require((state & FailBit) != 0);
    }

    {
        TestStreambuf stream("2026");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%q");
        Require((state & FailBit) != 0);
    }

    {
        TestStreambuf stream("2026-");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        RunGet(facet, stream, ios, state, tm, "%Y-%m");
        Require((state & FailBit) != 0);
        Require((state & EofBit) != 0);
    }

    {
        TestStreambuf stream("99:12:34");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_hour = 7;
        tm.tm_min = 8;
        tm.tm_sec = 9;
        RunGet(facet, stream, ios, state, tm, "%T");
        Require((state & FailBit) != 0);
        Require(tm.tm_hour == 7);
    }

    {
        TestStreambuf stream("99/04/26");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        tm.tm_mon = 3;
        tm.tm_mday = 11;
        RunGet(facet, stream, ios, state, tm, "%D");
        Require((state & FailBit) != 0);
        Require(tm.tm_mon == 3);
    }

    {
        constexpr std::size_t pageBytes = 4096;
#ifdef _WIN32
        void* page = VirtualAlloc(nullptr, pageBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Require(page != nullptr);
#else
        void* page = mmap(nullptr, pageBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(page != MAP_FAILED);
#endif
        std::string digits = "7";
        auto* roCursor = static_cast<char**>(page);
        *roCursor = digits.data();
        auto* roFacet = reinterpret_cast<GuestLocale::Facet*>(static_cast<std::uint8_t*>(page) + 64);
        std::memcpy(roFacet, facet, 0x30);
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(page, pageBytes, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(page, pageBytes, PROT_READ) == 0);
#endif
        GuestLocale::Streambuf roBuf{};
        char* endPtr = digits.data() + digits.size();
        roBuf.reserved[6] = roCursor;
        roBuf.reservedCounts[2] = &endPtr;
        GuestLocale::InputIterator begin{};
        begin.words[0] = reinterpret_cast<std::uint64_t>(&roBuf);
        std::int32_t state = GoodBit;
        GuestTm tm{};
        const char* format = "%H";
        bool cursorWriteThrew = false;
        try {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                facet, begin, TestStreambuf::End(), &ios, &state, &tm, format, format + 2);
        } catch (const std::invalid_argument&) {
            cursorWriteThrew = true;
        }
        Require(cursorWriteThrew);

        bool retainFaulted = false;
        try {
            facet->vtable->retain(roFacet);
        } catch (const std::exception& error) {
            retainFaulted = std::string(error.what()).find("fault") != std::string::npos || std::string(error.what()).find("TimeGetRetain") != std::string::npos;
        }
        Require(retainFaulted);

        bool releaseFaulted = false;
        try {
            facet->vtable->release(roFacet);
        } catch (const std::exception& error) {
            releaseFaulted = std::string(error.what()).find("fault") != std::string::npos || std::string(error.what()).find("TimeGetRelease") != std::string::npos;
        }
        Require(releaseFaulted);
#ifdef _WIN32
        Require(VirtualFree(page, 0, MEM_RELEASE) != 0);
#else
        Require(munmap(page, pageBytes) == 0);
#endif
    }

    {
        TestStreambuf stream("2026");
        std::int32_t state = GoodBit;
        GuestTm tm{};
        const char* format = "%Y";
        Require(ExpectThrowsPreservingErrno([&] {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                nullptr, stream.Begin(), TestStreambuf::End(), &ios, &state, &tm, format, format + 2);
        }));
        Require(ExpectThrowsPreservingErrno([&] {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                facet, stream.Begin(), TestStreambuf::End(), &ios, &state, &tm, nullptr, format + 2);
        }));
        Require(ExpectThrowsPreservingErrno([&] {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                facet, stream.Begin(), TestStreambuf::End(), &ios, nullptr, &tm, format, format + 2);
        }));
        Require(ExpectThrowsPreservingErrno([&] {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                facet, stream.Begin(), TestStreambuf::End(), &ios, &state, nullptr, format, format + 2);
        }));
        Require(ExpectThrowsPreservingErrno([&] {
            _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
                facet, stream.Begin(), TestStreambuf::End(), &ios, &state, &tm, format + 2, format);
        }));
    }

    facet->vtable->deleteObject(const_cast<GuestLocale::Facet*>(facet));
}

struct CustomTimeGetFacet {
    GuestLocale::Facet base{};
    int calls = 0;
    char lastFormat = '\0';
    char lastModifier = '\0';
};

GuestLocale::InputIterator APS5_VABI CustomDoGet(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator, GuestLocale::IosBase*, std::int32_t*, GuestTm* tm, char format, char modifier) {
    auto* custom = const_cast<CustomTimeGetFacet*>(reinterpret_cast<const CustomTimeGetFacet*>(self));
    ++custom->calls;
    custom->lastFormat = format;
    custom->lastModifier = modifier;
    tm->tm_year = 200;
    return first;
}

void TestCustomDoGetDispatch() {
    GuestLocale::TimeGetVtable vtable{};
    vtable.get = &CustomDoGet;

    CustomTimeGetFacet custom{};
    custom.base.vtable = reinterpret_cast<const GuestLocale::FacetVtable*>(&vtable);

    TestLocaleHolder classic("C");
    GuestLocale::IosBase ios{};
    ios.locale = &classic.pointer;

    TestStreambuf stream("abc");
    std::int32_t state = GoodBit;
    GuestTm tm{};
    RunGet(&custom.base, stream, ios, state, tm, "%EY");
    Require(state == GoodBit);
    Require(custom.calls == 1);
    Require(custom.lastFormat == 'Y');
    Require(custom.lastModifier == 'E');
    Require(tm.tm_year == 200);
}

}

int main() try {
    const std::array<void*, 10> api{
        reinterpret_cast<void*>(&TestAllocate), reinterpret_cast<void*>(&TestFree),
        reinterpret_cast<void*>(&TestCalloc), reinterpret_cast<void*>(&TestReallocate),
        reinterpret_cast<void*>(&TestAlign), reinterpret_cast<void*>(&TestRealign),
        reinterpret_cast<void*>(&TestPosixAlign), nullptr, nullptr, nullptr};
    ApplicationHeapRegister_nid_no_patch(api.data());
    const long before = liveAllocations;
    TestGetcat();
    TestGetParsing();
    TestCustomDoGetDispatch();
    Require(liveAllocations == before);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "GuestAmprTimeGet: %s\n", error.what());
    return 1;
}
