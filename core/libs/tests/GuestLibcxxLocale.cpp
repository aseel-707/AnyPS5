#include "prx/libc/include/CodecvtUtf.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/LibcxxStreambufTransfer.hpp"
#include <array>
#include <bit>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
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

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

extern "C" {
extern const void* const _ZTVSt8bad_cast_nid_postfix[5];
}

namespace {

using GuestLibcxxLocale = GuestLocale::LibcxxLocale;
using GuestLibcxxFacet = GuestLocale::LibcxxFacet;

struct GuestLibcxxString { std::array<unsigned char, 24> bytes; };

struct GuestNarrowCtype {
    GuestLibcxxFacet facet;
    const std::uint64_t* classes;
    bool ownsTable;
};

struct GuestNarrowCtypeVtable {
    GuestLocale::LibcxxFacetVtable facet;
    char (APS5_VABI *upper)(const GuestLibcxxFacet*, char);
    const char* (APS5_VABI *upperRange)(const GuestLibcxxFacet*, char*, const char*);
    char (APS5_VABI *lower)(const GuestLibcxxFacet*, char);
    const char* (APS5_VABI *lowerRange)(const GuestLibcxxFacet*, char*, const char*);
    char (APS5_VABI *widen)(const GuestLibcxxFacet*, char);
    const char* (APS5_VABI *widenRange)(const GuestLibcxxFacet*, const char*, const char*, char*);
    char (APS5_VABI *narrow)(const GuestLibcxxFacet*, char, char);
    const char* (APS5_VABI *narrowRange)(const GuestLibcxxFacet*, const char*, const char*, char, char*);
};

static_assert(sizeof(GuestNarrowCtype) == 0x20);
static_assert(offsetof(GuestNarrowCtype, classes) == 0x10);
static_assert(offsetof(GuestNarrowCtype, ownsTable) == 0x18);
static_assert(offsetof(GuestNarrowCtypeVtable, upper) == 0x18);
static_assert(offsetof(GuestNarrowCtypeVtable, narrowRange) == 0x50);

void Require(bool condition, int line) {
    if (condition) return;
    std::fprintf(stderr, "guest libc++ locale check failed at line %d\n", line);
    std::exit(1);
}
#define REQUIRE(value) Require((value), __LINE__)

int zeroSharedCalls = 0;
GuestLocale::LibcxxFacet* zeroSharedFacet = nullptr;
const GuestLocale::LibcxxLocale* observedLocale = nullptr;
GuestLocale::LibcxxLocaleImp* observedImp = nullptr;

void APS5_VABI FailFacetCall(GuestLocale::LibcxxFacet*) { std::abort(); }

void APS5_VABI CountZeroShared(GuestLocale::LibcxxFacet* self) {
    ++zeroSharedCalls;
    zeroSharedFacet = self;
    if (observedLocale != nullptr) observedImp = observedLocale->imp;
}

const GuestLocale::LibcxxFacetVtable guestFacetVtable {FailFacetCall, FailFacetCall, CountZeroShared};
const GuestLocale::LibcxxFacetVtable noZeroSharedVtable {FailFacetCall, FailFacetCall, nullptr};

GuestLibcxxLocale Default() {
    GuestLibcxxLocale locale {};
    _ZNSt3__16localeC1Ev_nid_postfix(&locale);
    return locale;
}

GuestLibcxxLocale Copy(const GuestLibcxxLocale& source) {
    GuestLibcxxLocale locale {};
    _ZNSt3__16localeC1ERKS0__nid_postfix(&locale, &source);
    return locale;
}

GuestLibcxxLocale Install(const GuestLibcxxLocale& source, GuestLocale::LibcxxFacet* facet, std::int64_t id) {
    GuestLibcxxLocale locale {};
    _ZNSt3__16locale14__install_ctorERKS0_PNS0_5facetEl_nid_postfix(&locale, &source, facet, id);
    return locale;
}

void Destroy(GuestLibcxxLocale& locale) {
    _ZNSt3__16localeD1Ev_nid_postfix(&locale);
}

const GuestLibcxxLocale& Classic() {
    return *_ZNSt3__16locale7classicEv_nid_postfix();
}

bool Equal(const GuestLibcxxLocale& left, const GuestLibcxxLocale& right) {
    return _ZNKSt3__16localeeqERKS0__nid_postfix(&left, &right);
}

bool HasFacet(const GuestLibcxxLocale& locale, GuestLocale::LibcxxLocaleId& id) {
    return _ZNKSt3__16locale9has_facetERNS0_2idE_nid_postfix(&locale, &id);
}

GuestLocale::LibcxxFacet* UseFacet(const GuestLibcxxLocale& locale, GuestLocale::LibcxxLocaleId& id) {
    return _ZNKSt3__16locale9use_facetERNS0_2idE_nid_postfix(&locale, &id);
}

void RequireName(const GuestLibcxxLocale& locale, std::string_view expected) {
    GuestLibcxxString name {};
    name.bytes.fill(0xa5);
    REQUIRE(_ZNKSt3__16locale4nameEv_nid_postfix(&name, &locale) == &name);
    REQUIRE((name.bytes[0] & 1u) == 0);
    REQUIRE(name.bytes[0] >> 1u == expected.size());
    REQUIRE(std::memcmp(name.bytes.data() + 1, expected.data(), expected.size()) == 0);
    REQUIRE(name.bytes[1 + expected.size()] == 0);
}

const char* TypeName(const void* object) {
    const void* vtable = *static_cast<const void* const*>(object);
    return static_cast<const LibcException::TypeRecord*>(static_cast<const void* const*>(vtable)[-1])->name;
}

void RequireBadCast(const GuestLibcxxLocale& locale, GuestLocale::LibcxxLocaleId& id) {
    bool caught = false;
    try { UseFacet(locale, id); }
    catch (const std::runtime_error&) { std::abort(); }
    catch (const std::invalid_argument&) { std::abort(); }
    catch (const std::exception& error) {
        caught = true;
        REQUIRE(*reinterpret_cast<const void* const*>(&error) == &_ZTVSt8bad_cast_nid_postfix[2]);
        REQUIRE(std::strcmp(TypeName(&error), "St8bad_cast") == 0);
    }
    REQUIRE(caught);
}

std::string ReadGuestString(const GuestLibcxxString& value, bool freeLong) {
    if ((value.bytes[0] & 1u) == 0) {
        const std::size_t size = value.bytes[0] >> 1u;
        REQUIRE(size <= 22);
        REQUIRE(value.bytes[1 + size] == 0);
        return std::string(reinterpret_cast<const char*>(value.bytes.data() + 1), size);
    }
    std::uint64_t flags = 0;
    std::uint64_t size = 0;
    char* data = nullptr;
    std::memcpy(&flags, value.bytes.data(), sizeof(flags));
    std::memcpy(&size, value.bytes.data() + 8, sizeof(size));
    std::memcpy(&data, value.bytes.data() + 16, sizeof(data));
    REQUIRE(data != nullptr && data[size] == '\0');
    std::string result(data, size);
    if (freeLong) _ZdlPv_nid_postfix(data);
    return result;
}

std::u16string ReadGuestWideString(const GuestLibcxxString& value, bool freeLong) {
    std::uint16_t header = 0;
    std::memcpy(&header, value.bytes.data(), sizeof(header));
    if ((header & 1u) == 0) {
        const std::size_t size = header >> 1u;
        REQUIRE(size <= 10);
        std::u16string result(size, u'\0');
        std::memcpy(result.data(), value.bytes.data() + 2, size * sizeof(std::uint16_t));
        std::uint16_t terminator = 1;
        std::memcpy(&terminator, value.bytes.data() + 2 + size * sizeof(std::uint16_t), sizeof(terminator));
        REQUIRE(terminator == 0);
        return result;
    }
    std::uint64_t flags = 0;
    std::uint64_t size = 0;
    std::uint16_t* data = nullptr;
    std::memcpy(&flags, value.bytes.data(), sizeof(flags));
    std::memcpy(&size, value.bytes.data() + 8, sizeof(size));
    std::memcpy(&data, value.bytes.data() + 16, sizeof(data));
    REQUIRE(data != nullptr && data[size] == 0);
    std::u16string result(reinterpret_cast<const char16_t*>(data), size);
    if (freeLong) _ZdlPv_nid_postfix(data);
    return result;
}

GuestLibcxxString MakeShortGuestString(std::string_view text) {
    REQUIRE(text.size() <= 22);
    GuestLibcxxString result{};
    result.bytes[0] = static_cast<unsigned char>(text.size() << 1u);
    std::memcpy(result.bytes.data() + 1, text.data(), text.size());
    return result;
}

template<typename TCall>
void RequireInvalid(TCall call) {
    bool caught = false;
    try { call(); }
    catch (const std::invalid_argument&) { caught = true; }
    REQUIRE(caught);
}

GuestLocale::LibcxxLocaleId* const classicIds[] {
    &_ZNSt3__17codecvtIcc11__mbstate_tE2idE_nid_postfix,
    &_ZNSt3__17collateIcE2idE_nid_postfix,
    &_ZNSt3__18messagesIcE2idE_nid_postfix,
    &_ZNSt3__18numpunctIcE2idE_nid_postfix,
    &_ZNSt3__18numpunctIwE2idE_nid_postfix,
    &_ZNSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix,
};

GuestLocale::LibcxxLocaleId guestFacetId {};
GuestLocale::LibcxxLocaleId unusedFacetId {};

GuestLocale::LibcxxFacet MakeGuestFacet() {
    return GuestLocale::LibcxxFacet {&guestFacetVtable, -1};
}

void CheckClassic() {
    const GuestLibcxxLocale& classic = Classic();
    REQUIRE(&Classic() == &classic);
    REQUIRE(classic.imp != nullptr);
    RequireName(classic, "C");
    REQUIRE(Equal(classic, classic));
    for (GuestLocale::LibcxxLocaleId* id : classicIds) {
        REQUIRE(HasFacet(classic, *id));
        const auto* const facet = UseFacet(classic, *id);
        REQUIRE(facet != nullptr && facet->vtable != nullptr);
        if (id == &_ZNSt3__17codecvtIcc11__mbstate_tE2idE_nid_postfix) {
            const auto* const type = reinterpret_cast<const void* const*>(facet->vtable)[-1];
            REQUIRE(type == &_ZTINSt3__17codecvtIcc11__mbstate_tEE_nid_postfix);
        }
    }
    REQUIRE(!HasFacet(classic, guestFacetId));
    RequireBadCast(classic, guestFacetId);
}

void CheckClassicCtype() {
    constexpr std::uint64_t Alpha = 0x0100, Control = 0x0200, Digit = 0x0400, Lower = 0x1000,
        Space = 0x4000, Upper = 0x8000, Hex = 0x10000, Blank = 0x20000, Print = 0x40000;
    auto& id = _ZNSt3__15ctypeIcE2idE_nid_postfix;
    REQUIRE(HasFacet(Classic(), id));
    const auto* facet = UseFacet(Classic(), id);
    REQUIRE(facet != nullptr && facet->vtable != nullptr);
    REQUIRE(std::strcmp(TypeName(facet), "NSt3__15ctypeIcEE") == 0);
    const auto* type = static_cast<const LibcException::MultipleTypeRecord<2>*>(
        reinterpret_cast<const void* const*>(facet->vtable)[-1]);
    REQUIRE(type->flags == 0 && type->baseCount == 2);
    REQUIRE(type->bases[0].type == &_ZTINSt3__16locale5facetE_nid_postfix);
    REQUIRE(std::strcmp(type->bases[1].type->name, "NSt3__110ctype_baseE") == 0);
    REQUIRE(type->bases[0].offsetFlags == 2 && type->bases[1].offsetFlags == 2);

    GuestNarrowCtype layout{};
    std::memcpy(&layout, facet, sizeof(layout));
    REQUIRE(layout.classes != nullptr && !layout.ownsTable);
    const auto* classes = layout.classes;
    REQUIRE((classes['A'] & (Alpha | Upper | Lower | Hex | Print)) == (Alpha | Upper | Hex | Print));
    REQUIRE((classes['z'] & (Alpha | Upper | Lower | Hex | Print)) == (Alpha | Lower | Print));
    REQUIRE((classes['5'] & (Digit | Alpha | Hex | Print)) == (Digit | Hex | Print));
    REQUIRE((classes[' '] & (Space | Blank | Print | Control)) == (Space | Blank | Print));
    REQUIRE((classes['\t'] & (Space | Blank | Print | Control)) == (Space | Blank | Control));
    REQUIRE((classes['\n'] & (Space | Blank | Print | Control)) == (Space | Control));
    REQUIRE((classes[0x7f] & (Print | Control)) == Control);
    REQUIRE(classes[0x80] == 0 && classes[0xff] == 0);

    GuestNarrowCtypeVtable methods{};
    std::memcpy(&methods, facet->vtable, sizeof(methods));
    const char highByte = static_cast<char>(0xff);
    REQUIRE(methods.upper(facet, 'a') == 'A' && methods.upper(facet, highByte) == highByte);
    REQUIRE(methods.lower(facet, 'Z') == 'z' && methods.lower(facet, highByte) == highByte);
    REQUIRE(methods.widen(facet, 'a') == 'a' && methods.widen(facet, highByte) == highByte);
    REQUIRE(methods.narrow(facet, '\0', '?') == '\0' && methods.narrow(facet, highByte, '?') == '?');

    std::array<char, 5> text{'!', 'a', 'Z', highByte, '!'};
    auto* const first = text.data() + 1;
    const auto* const last = text.data() + 4;
    REQUIRE(methods.upperRange(facet, first, last) == last);
    REQUIRE((text == std::array<char, 5>{'!', 'A', 'Z', highByte, '!'}));
    REQUIRE(methods.lowerRange(facet, first, last) == last);
    REQUIRE((text == std::array<char, 5>{'!', 'a', 'z', highByte, '!'}));
    std::array<char, 5> converted{'#', '#', '#', '#', '#'};
    REQUIRE(methods.widenRange(facet, first, last, converted.data() + 1) == last);
    REQUIRE((converted == std::array<char, 5>{'#', 'a', 'z', highByte, '#'}));
    REQUIRE(methods.narrowRange(facet, first, last, '*', converted.data() + 1) == last);
    REQUIRE((converted == std::array<char, 5>{'#', 'a', 'z', '*', '#'}));
    REQUIRE(methods.narrowRange(facet, first, first, '?', converted.data()) == first && converted[0] == '#');
}

void CheckDefaultCopyAssign() {
    GuestLibcxxLocale first = Default();
    REQUIRE(first.imp == Classic().imp);
    REQUIRE(Equal(first, Classic()));
    RequireName(first, "C");
    GuestLibcxxLocale second = Copy(first);
    REQUIRE(second.imp == first.imp);
    REQUIRE(Equal(second, first));
    REQUIRE(_ZNSt3__16localeaSERKS0__nid_postfix(&second, &second) == &second);
    REQUIRE(second.imp == first.imp);
    Destroy(first);
    Destroy(second);
    GuestLibcxxLocale third = Default();
    REQUIRE(third.imp == Classic().imp);
    auto& ctypeId = _ZNSt3__15ctypeIcE2idE_nid_postfix;
    REQUIRE(HasFacet(third, ctypeId));
    REQUIRE(UseFacet(third, ctypeId) == UseFacet(Classic(), ctypeId));
    Destroy(third);
}

void CheckInstalledFacet() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    const std::int64_t id = _ZNSt3__16locale2id5__getEv_nid_postfix(&guestFacetId);
    GuestLibcxxLocale installed = Install(Classic(), &facet, id);
    REQUIRE(installed.imp != nullptr && installed.imp != Classic().imp);
    REQUIRE(facet.sharedOwners == 0);
    RequireName(installed, "*");
    REQUIRE(Equal(installed, installed));
    REQUIRE(!Equal(installed, Classic()));
    REQUIRE(!Equal(Classic(), installed));
    REQUIRE(HasFacet(installed, guestFacetId));
    REQUIRE(UseFacet(installed, guestFacetId) == &facet);
    REQUIRE(HasFacet(installed, _ZNSt3__15ctypeIcE2idE_nid_postfix));
    auto& ctypeId = _ZNSt3__15ctypeIcE2idE_nid_postfix;
    REQUIRE(UseFacet(installed, ctypeId) == UseFacet(Classic(), ctypeId));
    REQUIRE(!HasFacet(installed, unusedFacetId));
    RequireBadCast(installed, unusedFacetId);
    REQUIRE(!HasFacet(Classic(), guestFacetId));

    GuestLibcxxLocale copy = Copy(installed);
    REQUIRE(copy.imp == installed.imp && Equal(copy, installed));
    REQUIRE(facet.sharedOwners == 0);

    GuestLibcxxLocale sibling = Install(Classic(), &facet, id);
    REQUIRE(sibling.imp != installed.imp);
    REQUIRE(facet.sharedOwners == 1);
    REQUIRE(!Equal(sibling, installed));

    GuestLibcxxLocale assigned = Default();
    REQUIRE(_ZNSt3__16localeaSERKS0__nid_postfix(&assigned, &installed) == &assigned);
    REQUIRE(assigned.imp == installed.imp && Equal(assigned, installed));
    REQUIRE(UseFacet(assigned, guestFacetId) == &facet);

    GuestLocale::LibcxxFacet replacement = MakeGuestFacet();
    GuestLibcxxLocale replaced = Install(installed, &replacement, id);
    REQUIRE(UseFacet(replaced, guestFacetId) == &replacement);
    REQUIRE(UseFacet(installed, guestFacetId) == &facet);
    REQUIRE(replacement.sharedOwners == 0);
    REQUIRE(facet.sharedOwners == 1);

    GuestLibcxxLocale same = Install(installed, &facet, id);
    REQUIRE(facet.sharedOwners == 2);
    REQUIRE(UseFacet(same, guestFacetId) == &facet);
    Destroy(same);
    REQUIRE(facet.sharedOwners == 1);

    Destroy(installed);
    Destroy(copy);
    REQUIRE(facet.sharedOwners == 1);
    REQUIRE(UseFacet(assigned, guestFacetId) == &facet);
    Destroy(assigned);
    REQUIRE(facet.sharedOwners == 0);
    REQUIRE(zeroSharedCalls == 0);
    Destroy(replaced);
    REQUIRE(replacement.sharedOwners == -1);
    REQUIRE(zeroSharedCalls == 1 && zeroSharedFacet == &replacement);
    Destroy(sibling);
    REQUIRE(facet.sharedOwners == -1);
    REQUIRE(zeroSharedCalls == 2 && zeroSharedFacet == &facet);
}

void CheckStandardSlotReplacement() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    auto& ctypeId = _ZNSt3__15ctypeIcE2idE_nid_postfix;
    const auto* classicFacet = UseFacet(Classic(), ctypeId);
    GuestLibcxxLocale installed = Install(Classic(), &facet, _ZNSt3__16locale2id5__getEv_nid_postfix(&ctypeId));
    REQUIRE(UseFacet(installed, ctypeId) == &facet);
    REQUIRE(UseFacet(Classic(), ctypeId) == classicFacet);
    REQUIRE(UseFacet(installed, _ZNSt3__18numpunctIcE2idE_nid_postfix) == UseFacet(Classic(), _ZNSt3__18numpunctIcE2idE_nid_postfix));
    const int before = zeroSharedCalls;
    Destroy(installed);
    REQUIRE(zeroSharedCalls == before + 1 && zeroSharedFacet == &facet);
    REQUIRE(UseFacet(Classic(), ctypeId) == classicFacet);
}

void CheckNullFacetShares() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    GuestLibcxxLocale installed = Install(Classic(), &facet, _ZNSt3__16locale2id5__getEv_nid_postfix(&guestFacetId));
    GuestLibcxxLocale shared = Install(installed, nullptr, 0);
    REQUIRE(shared.imp == installed.imp && Equal(shared, installed));
    RequireName(shared, "*");
    Destroy(installed);
    REQUIRE(UseFacet(shared, guestFacetId) == &facet);
    const int before = zeroSharedCalls;
    Destroy(shared);
    REQUIRE(zeroSharedCalls == before + 1);

    GuestLibcxxLocale classicShare = Install(Classic(), nullptr, 0);
    REQUIRE(classicShare.imp == Classic().imp);
    RequireName(classicShare, "C");
    Destroy(classicShare);
}

void CheckLargeId() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    const std::int64_t id = _ZNSt3__16locale2id5__getEv_nid_postfix(&unusedFacetId) + 64;
    GuestLibcxxLocale installed = Install(Classic(), &facet, id);
    REQUIRE(!HasFacet(installed, unusedFacetId));
    REQUIRE(facet.sharedOwners == 0);
    Destroy(installed);
    REQUIRE(facet.sharedOwners == -1);
}

void Assign(GuestLibcxxLocale& target, const GuestLibcxxLocale& source) {
    REQUIRE(_ZNSt3__16localeaSERKS0__nid_postfix(&target, &source) == &target);
}

void CheckAssignReleasesLastOwner() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    GuestLibcxxLocale installed = Install(Classic(), &facet, _ZNSt3__16locale2id5__getEv_nid_postfix(&guestFacetId));
    const int before = zeroSharedCalls;
    observedLocale = &installed;
    Assign(installed, Classic());
    observedLocale = nullptr;
    REQUIRE(observedImp == Classic().imp);
    REQUIRE(installed.imp == Classic().imp);
    REQUIRE(facet.sharedOwners == -1);
    REQUIRE(zeroSharedCalls == before + 1 && zeroSharedFacet == &facet);
    REQUIRE(!HasFacet(installed, guestFacetId));
    Destroy(installed);
}

void CheckInstallFailureReleasesFacet() {
    GuestLocale::LibcxxFacet fresh = MakeGuestFacet();
    const int before = zeroSharedCalls;
    bool caught = false;
    try { Install(Classic(), &fresh, INT64_MAX); }
    catch (const std::length_error&) { caught = true; }
    REQUIRE(caught);
    REQUIRE(fresh.sharedOwners == -1);
    REQUIRE(zeroSharedCalls == before + 1 && zeroSharedFacet == &fresh);

    GuestLocale::LibcxxFacet held = MakeGuestFacet();
    GuestLibcxxLocale installed = Install(Classic(), &held, _ZNSt3__16locale2id5__getEv_nid_postfix(&guestFacetId));
    caught = false;
    try { Install(installed, &held, INT64_MAX); }
    catch (const std::length_error&) { caught = true; }
    REQUIRE(caught);
    REQUIRE(held.sharedOwners == 0);
    REQUIRE(zeroSharedCalls == before + 1);
    Destroy(installed);
    REQUIRE(zeroSharedCalls == before + 2 && zeroSharedFacet == &held);
}

struct GuardedTestPages {
    unsigned char* base = nullptr;
    std::size_t pageSize = 4096;

    GuardedTestPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize ? static_cast<std::size_t>(info.dwPageSize) : 4096;
        base = static_cast<unsigned char*>(VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        REQUIRE(base != nullptr);
        DWORD previous = 0;
        REQUIRE(VirtualProtect(base + pageSize, pageSize, PAGE_NOACCESS, &previous) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        pageSize = size > 0 ? static_cast<std::size_t>(size) : 4096;
        void* mapped = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        REQUIRE(mapped != MAP_FAILED);
        base = static_cast<unsigned char*>(mapped);
        REQUIRE(mprotect(base + pageSize, pageSize, PROT_NONE) == 0);
#endif
    }

    ~GuardedTestPages() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 2);
#endif
    }

    GuardedTestPages(const GuardedTestPages&) = delete;
    GuardedTestPages& operator=(const GuardedTestPages&) = delete;

    unsigned char* End() const { return base + pageSize; }

    void MakeReadOnly() {
#ifdef _WIN32
        DWORD previous = 0;
        REQUIRE(VirtualProtect(base, pageSize, PAGE_READONLY, &previous) != 0);
#else
        REQUIRE(mprotect(base, pageSize, PROT_READ) == 0);
#endif
    }
};

void CheckClassicUtf32Codecvt() {
    auto& id = _ZNSt3__17codecvtIDic11__mbstate_tE2idE_nid_postfix;
    REQUIRE(HasFacet(Classic(), id));
    const GuestLibcxxFacet* const facet = UseFacet(Classic(), id);
    REQUIRE(facet != nullptr && facet->vtable != nullptr);

    GuestLibcxxLocale def = Default();
    REQUIRE(UseFacet(def, id) == facet);
    Destroy(def);

    const auto* const vtable = reinterpret_cast<const GuestLocale::LibcxxUtf32CodecvtVtable*>(
        reinterpret_cast<const std::uintptr_t*>(facet->vtable) - 2);
    REQUIRE(vtable->offsetToTop == 0);
    REQUIRE(vtable->type != nullptr);
    REQUIRE(std::strcmp(vtable->type->name, "NSt3__17codecvtIDic11__mbstate_tEE") == 0);
    REQUIRE(vtable->type->flags == 0 && vtable->type->baseCount == 2);
    REQUIRE(vtable->type->bases[0].type == &_ZTINSt3__16locale5facetE_nid_postfix && vtable->type->bases[0].offsetFlags == 2);
    REQUIRE(std::strcmp(vtable->type->bases[1].type->name, "NSt3__112codecvt_baseE") == 0 && vtable->type->bases[1].offsetFlags == 2);

    REQUIRE(vtable->encoding(facet) == 0);
    REQUIRE(!vtable->alwaysNoconv(facet));
    REQUIRE(vtable->maxLength(facet) == 4);

    std::array<std::uint64_t, 16> state{};
    state.fill(0x5a3c96e17284bd0fULL);
    const auto untouchedState = state;

    std::array<char, 4> unshiftBuf{'#', '#', '#', '#'};
    char* unshiftNext = nullptr;
    REQUIRE(vtable->unshift(facet, state.data(), unshiftBuf.data(), unshiftBuf.data() + unshiftBuf.size(), &unshiftNext) == 3);
    REQUIRE(unshiftNext == unshiftBuf.data() && (unshiftBuf == std::array<char, 4>{'#', '#', '#', '#'}));
    REQUIRE(vtable->unshift(facet, state.data(), nullptr, nullptr, &unshiftNext) == 3 && unshiftNext == nullptr);
    REQUIRE(state == untouchedState);

    const std::array<char32_t, 15> scalars{
        0x0000u, 0x0041u, 0x007Fu, 0x0080u, 0x00E9u, 0x07FFu, 0x0800u, 0x20ACu,
        0xD7FFu, 0xE000u, 0xFEFFu, 0xFFFFu, 0x10000u, 0x1F600u, 0x10FFFFu,
    };
    const std::array<unsigned char, 39> expectedUtf8{
        0x00, 0x41, 0x7F,
        0xC2, 0x80, 0xC3, 0xA9, 0xDF, 0xBF,
        0xE0, 0xA0, 0x80, 0xE2, 0x82, 0xAC, 0xED, 0x9F, 0xBF, 0xEE, 0x80, 0x80, 0xEF, 0xBB, 0xBF, 0xEF, 0xBF, 0xBF,
        0xF0, 0x90, 0x80, 0x80, 0xF0, 0x9F, 0x98, 0x80, 0xF4, 0x8F, 0xBF, 0xBF,
    };
    std::array<char, 40> utf8Out{};
    utf8Out.fill('\x77');
    const char32_t* outFromNext = nullptr;
    char* outToNext = nullptr;
    REQUIRE(vtable->out(
        facet, state.data(), scalars.data(), scalars.data() + scalars.size(), &outFromNext,
        utf8Out.data(), utf8Out.data() + expectedUtf8.size(), &outToNext) == 0);
    REQUIRE(outFromNext == scalars.data() + scalars.size() && outToNext == utf8Out.data() + expectedUtf8.size());
    REQUIRE(std::memcmp(utf8Out.data(), expectedUtf8.data(), expectedUtf8.size()) == 0);
    REQUIRE(utf8Out[expectedUtf8.size()] == '\x77' && state == untouchedState);

    std::array<char32_t, 16> wideOut{};
    wideOut.fill(0x7777u);
    const char* inFromNext = nullptr;
    char32_t* inToNext = nullptr;
    REQUIRE(vtable->in(
        facet, state.data(), utf8Out.data(), utf8Out.data() + expectedUtf8.size(), &inFromNext,
        wideOut.data(), wideOut.data() + scalars.size(), &inToNext) == 0);
    REQUIRE(inFromNext == utf8Out.data() + expectedUtf8.size() && inToNext == wideOut.data() + scalars.size());
    REQUIRE(std::memcmp(wideOut.data(), scalars.data(), sizeof(scalars)) == 0);
    REQUIRE(wideOut[scalars.size()] == 0x7777u && state == untouchedState);

    REQUIRE(vtable->out(facet, state.data(), scalars.data(), scalars.data(), &outFromNext, utf8Out.data(), utf8Out.data(), &outToNext) == 0);
    REQUIRE(outFromNext == scalars.data() && outToNext == utf8Out.data());
    REQUIRE(vtable->in(facet, state.data(), utf8Out.data(), utf8Out.data(), &inFromNext, wideOut.data(), wideOut.data(), &inToNext) == 0);
    REQUIRE(inFromNext == utf8Out.data() && inToNext == wideOut.data());
    REQUIRE(vtable->out(facet, state.data(), nullptr, nullptr, &outFromNext, nullptr, nullptr, &outToNext) == 0);
    REQUIRE(outFromNext == nullptr && outToNext == nullptr);
    REQUIRE(vtable->in(facet, state.data(), nullptr, nullptr, &inFromNext, nullptr, nullptr, &inToNext) == 0);
    REQUIRE(inFromNext == nullptr && inToNext == nullptr);

    const char singleAscii[] = "A";
    REQUIRE(vtable->in(facet, state.data(), singleAscii, singleAscii + 1, &inFromNext, wideOut.data(), wideOut.data(), &inToNext) == 1);
    REQUIRE(inFromNext == singleAscii && inToNext == wideOut.data());

    const unsigned char trunc2[] = {0x41, 0xC3};
    wideOut.fill(0x7777u);
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(trunc2), reinterpret_cast<const char*>(trunc2 + 2), &inFromNext,
        wideOut.data(), wideOut.data() + 4, &inToNext) == 1);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(trunc2 + 1) && inToNext == wideOut.data() + 1 && wideOut[0] == 0x41u);

    const unsigned char trunc3[] = {0xE2, 0x82};
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(trunc3), reinterpret_cast<const char*>(trunc3 + 2), &inFromNext,
        wideOut.data(), wideOut.data() + 4, &inToNext) == 1);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(trunc3) && inToNext == wideOut.data());

    const unsigned char trunc4[] = {0xF0, 0x9F, 0x98};
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(trunc4), reinterpret_cast<const char*>(trunc4 + 3), &inFromNext,
        wideOut.data(), wideOut.data() + 4, &inToNext) == 1);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(trunc4) && inToNext == wideOut.data());
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(trunc4), reinterpret_cast<const char*>(trunc4 + 1), &inFromNext,
        wideOut.data(), wideOut.data() + 4, &inToNext) == 1);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(trunc4) && inToNext == wideOut.data());

    const unsigned char exhaustIn[] = {0x41, 0xC3, 0xA9, 0xF0, 0x9F, 0x98, 0x80};
    wideOut.fill(0x7777u);
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(exhaustIn), reinterpret_cast<const char*>(exhaustIn + sizeof(exhaustIn)), &inFromNext,
        wideOut.data(), wideOut.data() + 2, &inToNext) == 1);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(exhaustIn + 3) && inToNext == wideOut.data() + 2);
    REQUIRE(wideOut[0] == 0x41u && wideOut[1] == 0xE9u && wideOut[2] == 0x7777u);

    const unsigned char midInvalid[] = {0x41, 0x80, 0x42};
    wideOut.fill(0x7777u);
    REQUIRE(vtable->in(
        facet, state.data(), reinterpret_cast<const char*>(midInvalid), reinterpret_cast<const char*>(midInvalid + 3), &inFromNext,
        wideOut.data(), wideOut.data() + 4, &inToNext) == 2);
    REQUIRE(inFromNext == reinterpret_cast<const char*>(midInvalid + 1) && inToNext == wideOut.data() + 1 && wideOut[0] == 0x41u);

    const std::array<std::string_view, 14> invalidUtf8{
        std::string_view("\xC0\xAF", 2),
        std::string_view("\xE0\x9F\xBF", 3),
        std::string_view("\xE0\x80", 2),
        std::string_view("\xED\xA0\x80", 3),
        std::string_view("\xED\xBF\xBF", 3),
        std::string_view("\xF0\x8F\xBF\xBF", 4),
        std::string_view("\xF4\x90\x80\x80", 4),
        std::string_view("\xF5\x80\x80\x80", 4),
        std::string_view("\xC3\x41", 2),
        std::string_view("\xC1\x81", 2),
        std::string_view("\xE2\x28\xAC", 3),
        std::string_view("\xE2\x82\x28", 3),
        std::string_view("\xF0\x9F\x28", 3),
        std::string_view("\xF0\x9F\x98\x28", 4),
    };
    for (std::string_view bad : invalidUtf8) {
        REQUIRE(vtable->in(facet, state.data(), bad.data(), bad.data() + bad.size(), &inFromNext, wideOut.data(), wideOut.data() + 4, &inToNext) == 2);
        REQUIRE(inFromNext == bad.data() && inToNext == wideOut.data());
    }

    const std::array<char32_t, 2> outPair{0x41u, 0x20ACu};
    utf8Out.fill('\x77');
    REQUIRE(vtable->out(facet, state.data(), outPair.data() + 1, outPair.data() + 2, &outFromNext, utf8Out.data(), utf8Out.data() + 2, &outToNext) == 1);
    REQUIRE(outFromNext == outPair.data() + 1 && outToNext == utf8Out.data() && utf8Out[0] == '\x77');
    REQUIRE(vtable->out(facet, state.data(), outPair.data(), outPair.data() + 2, &outFromNext, utf8Out.data(), utf8Out.data() + 3, &outToNext) == 1);
    REQUIRE(outFromNext == outPair.data() + 1 && outToNext == utf8Out.data() + 1 && utf8Out[0] == 'A' && utf8Out[1] == '\x77');
    const std::array<char32_t, 2> suppPair{0x41u, 0x1F600u};
    REQUIRE(vtable->out(facet, state.data(), suppPair.data(), suppPair.data() + 2, &outFromNext, utf8Out.data(), utf8Out.data() + 4, &outToNext) == 1);
    REQUIRE(outFromNext == suppPair.data() + 1 && outToNext == utf8Out.data() + 1);
    REQUIRE(vtable->out(facet, state.data(), suppPair.data(), suppPair.data() + 1, &outFromNext, utf8Out.data(), utf8Out.data(), &outToNext) == 1);
    REQUIRE(outFromNext == suppPair.data() && outToNext == utf8Out.data());

    const std::array<char32_t, 3> outSurrogate{0x41u, 0xD800u, 0x42u};
    utf8Out.fill('\x77');
    REQUIRE(vtable->out(facet, state.data(), outSurrogate.data(), outSurrogate.data() + 3, &outFromNext, utf8Out.data(), utf8Out.data() + 8, &outToNext) == 2);
    REQUIRE(outFromNext == outSurrogate.data() + 1 && outToNext == utf8Out.data() + 1 && utf8Out[0] == 'A');
    const char32_t highSurrogateEnd = 0xDFFFu;
    const char32_t pastMax = 0x110000u;
    REQUIRE(vtable->out(facet, state.data(), &highSurrogateEnd, &highSurrogateEnd + 1, &outFromNext, utf8Out.data(), utf8Out.data(), &outToNext) == 2);
    REQUIRE(outFromNext == &highSurrogateEnd && outToNext == utf8Out.data());
    REQUIRE(vtable->out(facet, state.data(), &pastMax, &pastMax + 1, &outFromNext, utf8Out.data(), utf8Out.data(), &outToNext) == 2);
    REQUIRE(outFromNext == &pastMax && outToNext == utf8Out.data());

    const unsigned char lenBytes[] = {0x41, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80, 0x5A};
    const char* lenBegin = reinterpret_cast<const char*>(lenBytes);
    const char* lenEnd = lenBegin + sizeof(lenBytes);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 0) == 0);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 1) == 1);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 2) == 3);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 3) == 6);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 4) == 10);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 5) == 11);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenEnd, 99) == 11);
    REQUIRE(vtable->length(facet, state.data(), lenBegin, lenBegin, 10) == 0);
    REQUIRE(vtable->length(facet, state.data(), nullptr, nullptr, 10) == 0);
    const unsigned char lenTrunc[] = {0x41, 0xF0, 0x9F, 0x98};
    REQUIRE(vtable->length(facet, state.data(), reinterpret_cast<const char*>(lenTrunc), reinterpret_cast<const char*>(lenTrunc + 4), 4) == 1);
    const unsigned char lenBadSurrogate[] = {0x41, 0xED, 0xA0, 0x80};
    REQUIRE(vtable->length(facet, state.data(), reinterpret_cast<const char*>(lenBadSurrogate), reinterpret_cast<const char*>(lenBadSurrogate + 4), 4) == 1);
    const unsigned char lenBadRange[] = {0x41, 0xF4, 0x90, 0x80, 0x80};
    REQUIRE(vtable->length(facet, state.data(), reinterpret_cast<const char*>(lenBadRange), reinterpret_cast<const char*>(lenBadRange + 5), 4) == 1);
    const char bomBytes[] = "\xEF\xBB\xBF" "A";
    REQUIRE(vtable->length(facet, state.data(), bomBytes, bomBytes + 4, 1) == 3);
    REQUIRE(state == untouchedState);

    const std::int64_t initialOwners = facet->sharedOwners;
    GuestLibcxxLocale copied = Copy(Classic());
    Destroy(copied);
    GuestLocale::LibcxxFacet replacement = MakeGuestFacet();
    GuestLibcxxLocale replaced = Install(Classic(), &replacement, _ZNSt3__16locale2id5__getEv_nid_postfix(&id));
    REQUIRE(UseFacet(replaced, id) == &replacement);
    Destroy(replaced);
    GuestLibcxxLocale shared = Install(Classic(), &replacement, _ZNSt3__16locale2id5__getEv_nid_postfix(&guestFacetId));
    REQUIRE(UseFacet(shared, id) == facet);
    Destroy(shared);
    REQUIRE(UseFacet(Classic(), id) == facet && facet->sharedOwners == initialOwners);
    vtable->facet.destroy(const_cast<GuestLibcxxFacet*>(facet));
    RequireInvalid([&] { vtable->facet.deleteObject(const_cast<GuestLibcxxFacet*>(facet)); });
    RequireInvalid([&] { vtable->facet.onZeroShared(const_cast<GuestLibcxxFacet*>(facet)); });
    REQUIRE(UseFacet(Classic(), id) == facet && facet->sharedOwners == initialOwners);

    GuardedTestPages sourcePages;
    char* const guardedBytes = reinterpret_cast<char*>(sourcePages.End() - 5);
    std::memcpy(guardedBytes, "\xF0\x9F\x98\x80" "A", 5);
    errno = EAGAIN;
    REQUIRE(vtable->in(facet, state.data(), guardedBytes, guardedBytes + 5, &inFromNext, wideOut.data(), wideOut.data() + 2, &inToNext) == 0);
    REQUIRE(inFromNext == guardedBytes + 5 && inToNext == wideOut.data() + 2 && wideOut[0] == 0x1F600u && wideOut[1] == 0x41u && errno == EAGAIN);
    REQUIRE(vtable->length(facet, state.data(), guardedBytes, guardedBytes + 5, 2) == 5 && errno == EAGAIN);
    REQUIRE(vtable->length(facet, state.data(), guardedBytes + 4, guardedBytes + 6, 1) == 1 && errno == EAGAIN);
    guardedBytes[4] = static_cast<char>(0xE2);
    REQUIRE(vtable->length(facet, state.data(), guardedBytes + 4, guardedBytes + 6, 1) == 0 && errno == EAGAIN);
    guardedBytes[4] = 'A';
    RequireInvalid([&] {
        vtable->in(facet, state.data(), guardedBytes, guardedBytes + 6, &inFromNext, wideOut.data(), wideOut.data() + 4, &inToNext);
    });
    REQUIRE(errno == EAGAIN);
    RequireInvalid([&] {
        vtable->length(facet, state.data(), guardedBytes, guardedBytes + 6, 4);
    });
    REQUIRE(errno == EAGAIN);

    GuardedTestPages scalarSourcePages;
    auto* const guardedScalars = reinterpret_cast<char32_t*>(scalarSourcePages.End() - sizeof(char32_t));
    *guardedScalars = 0x1F600u;
    REQUIRE(vtable->out(facet, state.data(), guardedScalars, guardedScalars + 1, &outFromNext, utf8Out.data(), utf8Out.data() + 4, &outToNext) == 0);
    REQUIRE(outFromNext == guardedScalars + 1 && outToNext == utf8Out.data() + 4 && errno == EAGAIN);
    RequireInvalid([&] {
        vtable->out(facet, state.data(), guardedScalars, guardedScalars + 2, &outFromNext, utf8Out.data(), utf8Out.data() + 8, &outToNext);
    });
    REQUIRE(errno == EAGAIN);

    GuardedTestPages destPages;
    auto* const guardedWideDest = reinterpret_cast<char32_t*>(destPages.End() - sizeof(char32_t));
    REQUIRE(vtable->in(facet, state.data(), singleAscii, singleAscii + 1, &inFromNext, guardedWideDest, guardedWideDest + 100, &inToNext) == 0);
    REQUIRE(inToNext == guardedWideDest + 1 && guardedWideDest[0] == 0x41u && errno == EAGAIN);
    RequireInvalid([&] {
        vtable->in(facet, state.data(), reinterpret_cast<const char*>(exhaustIn), reinterpret_cast<const char*>(exhaustIn + 3),
            &inFromNext, guardedWideDest, guardedWideDest + 2, &inToNext);
    });
    REQUIRE(errno == EAGAIN);
    char* const guardedNarrowDest = reinterpret_cast<char*>(destPages.End() - 4);
    const char32_t emoji = 0x1F600u;
    REQUIRE(vtable->out(facet, state.data(), &emoji, &emoji + 1, &outFromNext, guardedNarrowDest, guardedNarrowDest + 100, &outToNext) == 0);
    REQUIRE(outToNext == guardedNarrowDest + 4 && errno == EAGAIN);
    RequireInvalid([&] {
        vtable->out(facet, state.data(), &emoji, &emoji + 1, &outFromNext, guardedNarrowDest + 1, guardedNarrowDest + 5, &outToNext);
    });
    REQUIRE(errno == EAGAIN);

    GuardedTestPages readOnlyPages;
    auto* const readOnlyNextWide = reinterpret_cast<char32_t**>(readOnlyPages.End() - sizeof(char32_t*));
    auto* const readOnlyNextChar = reinterpret_cast<char**>(readOnlyPages.End() - sizeof(char*));
    auto* const readOnlyWideBuf = reinterpret_cast<char32_t*>(readOnlyPages.base);
    auto* const readOnlyNarrowBuf = reinterpret_cast<char*>(readOnlyPages.base);
    readOnlyPages.MakeReadOnly();
    RequireInvalid([&] { vtable->in(facet, state.data(), singleAscii, singleAscii + 1, &inFromNext, readOnlyWideBuf, readOnlyWideBuf + 1, &inToNext); });
    RequireInvalid([&] { vtable->out(facet, state.data(), &emoji, &emoji + 1, &outFromNext, readOnlyNarrowBuf, readOnlyNarrowBuf + 4, &outToNext); });
    RequireInvalid([&] { vtable->in(facet, state.data(), singleAscii, singleAscii + 1, &inFromNext, wideOut.data(), wideOut.data() + 1, readOnlyNextWide); });
    RequireInvalid([&] { vtable->in(facet, state.data(), singleAscii, singleAscii + 1, nullptr, wideOut.data(), wideOut.data() + 1, &inToNext); });
    RequireInvalid([&] { vtable->out(facet, state.data(), &emoji, &emoji + 1, &outFromNext, utf8Out.data(), utf8Out.data() + 4, readOnlyNextChar); });
    RequireInvalid([&] { vtable->out(facet, state.data(), &emoji, &emoji + 1, nullptr, utf8Out.data(), utf8Out.data() + 4, &outToNext); });
    RequireInvalid([&] { vtable->unshift(facet, state.data(), utf8Out.data(), utf8Out.data() + 1, readOnlyNextChar); });
    RequireInvalid([&] { vtable->unshift(facet, state.data(), utf8Out.data(), utf8Out.data() + 1, nullptr); });
    REQUIRE(errno == EAGAIN);

    RequireInvalid([&] { vtable->in(facet, state.data(), singleAscii + 1, singleAscii, &inFromNext, wideOut.data(), wideOut.data() + 1, &inToNext); });
    RequireInvalid([&] { vtable->in(facet, state.data(), nullptr, singleAscii + 1, &inFromNext, wideOut.data(), wideOut.data() + 1, &inToNext); });
    RequireInvalid([&] {
        vtable->in(facet, state.data(), singleAscii, singleAscii + 1, &inFromNext,
            wideOut.data(), reinterpret_cast<char32_t*>(reinterpret_cast<std::uintptr_t>(wideOut.data()) + 2), &inToNext);
    });
    RequireInvalid([&] { vtable->out(facet, state.data(), scalars.data() + 1, scalars.data(), &outFromNext, utf8Out.data(), utf8Out.data() + 4, &outToNext); });
    RequireInvalid([&] {
        vtable->out(facet, state.data(), scalars.data(),
            reinterpret_cast<const char32_t*>(reinterpret_cast<std::uintptr_t>(scalars.data()) + 2),
            &outFromNext, utf8Out.data(), utf8Out.data() + 4, &outToNext);
    });
    RequireInvalid([&] { vtable->length(facet, state.data(), singleAscii + 1, singleAscii, 1); });
    RequireInvalid([&] { vtable->length(facet, state.data(), nullptr, singleAscii + 1, 1); });
    RequireInvalid([&] { vtable->facet.destroy(nullptr); });
    RequireInvalid([&] { vtable->facet.destroy(reinterpret_cast<GuestLibcxxFacet*>(sourcePages.End())); });
    REQUIRE(errno == EAGAIN);

    alignas(256) std::array<char32_t, 2> overlappingOutput{};
    char32_t* overlappingNext = overlappingOutput.data();
    constexpr std::size_t lowByte = std::endian::native == std::endian::little ? 0 : sizeof(overlappingNext) - 1;
    const auto* const overlappingInput = reinterpret_cast<const char*>(&overlappingNext) + lowByte;
    const auto expected = static_cast<unsigned char>(*overlappingInput);
    REQUIRE(vtable->in(
        facet, state.data(), overlappingInput, overlappingInput + 1, &inFromNext,
        overlappingOutput.data() + 1, overlappingOutput.data() + 2, &overlappingNext) == 0);
    REQUIRE(overlappingOutput.back() == expected);
    REQUIRE(inFromNext == overlappingInput + 1 && overlappingNext == overlappingOutput.data() + 2);
}

void CheckInvalid() {
    GuestLocale::LibcxxFacet facet = MakeGuestFacet();
    GuestLibcxxLocale empty {};
    GuestLibcxxLocale target {};
    RequireInvalid([&] { _ZNSt3__16localeC1Ev_nid_postfix(nullptr); });
    RequireInvalid([&] { _ZNSt3__16localeC1ERKS0__nid_postfix(&target, nullptr); });
    RequireInvalid([&] { _ZNSt3__16localeC1ERKS0__nid_postfix(&target, &empty); });
    RequireInvalid([&] { Destroy(empty); });
    RequireInvalid([&] { Install(Classic(), &facet, -1); });
    RequireInvalid([&] { Install(empty, &facet, 0); });
    RequireInvalid([&] {
        Install(Classic(), reinterpret_cast<GuestLocale::LibcxxFacet*>(reinterpret_cast<std::uintptr_t>(&facet) + 1), 0);
    });
    RequireInvalid([&] { Equal(empty, Classic()); });
    RequireInvalid([&] { Equal(Classic(), empty); });
    RequireInvalid([&] { _ZNSt3__16localeC1ERKS0__nid_postfix(nullptr, &Classic()); });
    RequireInvalid([&] { _ZNSt3__16localeaSERKS0__nid_postfix(nullptr, &Classic()); });
    RequireInvalid([&] { _ZNSt3__16localeaSERKS0__nid_postfix(&target, nullptr); });
    RequireInvalid([&] {
        _ZNSt3__16locale14__install_ctorERKS0_PNS0_5facetEl_nid_postfix(nullptr, &Classic(), &facet, 0);
    });
    RequireInvalid([&] { Install(empty, nullptr, 0); });
    RequireInvalid([&] { UseFacet(empty, guestFacetId); });
    RequireInvalid([&] { RequireName(empty, ""); });
    RequireInvalid([&] { _ZNKSt3__16locale4nameEv_nid_postfix(nullptr, &Classic()); });
    GuestLocale::LibcxxFacet noVtable {nullptr, -1};
    GuestLocale::LibcxxFacet noZeroShared {&noZeroSharedVtable, -1};
    RequireInvalid([&] { Install(Classic(), &noVtable, 0); });
    RequireInvalid([&] { Install(Classic(), &noZeroShared, 0); });
    REQUIRE(noVtable.sharedOwners == -1 && noZeroShared.sharedOwners == -1);
    RequireInvalid([&] { HasFacet(empty, guestFacetId); });
    RequireInvalid([&] { _ZNKSt3__16locale9has_facetERNS0_2idE_nid_postfix(&Classic(), nullptr); });
    REQUIRE(facet.sharedOwners == -1);
}

struct GuestUtf32CodecvtVtable {
    GuestLocale::LibcxxFacetVtable facet;
    int (APS5_VABI *out)(const GuestLibcxxFacet*, void*, const char32_t*, const char32_t*, const char32_t**, char*, char*, char**);
    int (APS5_VABI *in)(const GuestLibcxxFacet*, void*, const char*, const char*, const char**, char32_t*, char32_t*, char32_t**);
    int (APS5_VABI *unshift)(const GuestLibcxxFacet*, void*, char*, char*, char**);
    int (APS5_VABI *encoding)(const GuestLibcxxFacet*);
    bool (APS5_VABI *alwaysNoconv)(const GuestLibcxxFacet*);
    int (APS5_VABI *length)(const GuestLibcxxFacet*, void*, const char*, const char*, std::size_t);
    int (APS5_VABI *maxLength)(const GuestLibcxxFacet*);
};

struct GuestCollateCharVtable {
    GuestLocale::LibcxxFacetVtable facet;
    int (APS5_VABI *compare)(const GuestLibcxxFacet*, const char*, const char*, const char*, const char*);
    void* (APS5_VABI *transform)(void*, const GuestLibcxxFacet*, const char*, const char*);
    std::int64_t (APS5_VABI *hash)(const GuestLibcxxFacet*, const char*, const char*);
};

struct GuestMessagesCharVtable {
    GuestLocale::LibcxxFacetVtable facet;
    std::int64_t (APS5_VABI *open)(const GuestLibcxxFacet*, const void*, const GuestLibcxxLocale*);
    void* (APS5_VABI *get)(void*, const GuestLibcxxFacet*, std::int64_t, int, int, const void*);
    void (APS5_VABI *close)(const GuestLibcxxFacet*, std::int64_t);
};

struct GuestNumpunctCharVtable {
    GuestLocale::LibcxxFacetVtable facet;
    char (APS5_VABI *decimalPoint)(const GuestLibcxxFacet*);
    char (APS5_VABI *thousandsSep)(const GuestLibcxxFacet*);
    void* (APS5_VABI *grouping)(void*, const GuestLibcxxFacet*);
    void* (APS5_VABI *truename)(void*, const GuestLibcxxFacet*);
    void* (APS5_VABI *falsename)(void*, const GuestLibcxxFacet*);
};

struct GuestNumpunctWideVtable {
    GuestLocale::LibcxxFacetVtable facet;
    std::uint16_t (APS5_VABI *decimalPoint)(const GuestLibcxxFacet*);
    std::uint16_t (APS5_VABI *thousandsSep)(const GuestLibcxxFacet*);
    void* (APS5_VABI *grouping)(void*, const GuestLibcxxFacet*);
    void* (APS5_VABI *truename)(void*, const GuestLibcxxFacet*);
    void* (APS5_VABI *falsename)(void*, const GuestLibcxxFacet*);
};

struct GuestTimePutCharVtable {
    GuestLocale::LibcxxFacetVtable facet;
    LibcxxStreambuf* (APS5_VABI *doPut)(const GuestLibcxxFacet*, LibcxxStreambuf*, void*, char, const GuestTm*, char, char);
};

void CheckClassicUtf32CodecvtBehavior() {
    auto* facet = UseFacet(Classic(), _ZNSt3__17codecvtIDic11__mbstate_tE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(facet), "NSt3__17codecvtIDic11__mbstate_tEE") == 0);
    GuestUtf32CodecvtVtable methods{};
    std::memcpy(&methods, facet->vtable, sizeof(methods));
    REQUIRE(methods.encoding(facet) == 0);
    REQUIRE(!methods.alwaysNoconv(facet));
    REQUIRE(methods.maxLength(facet) == 4);

    std::uint64_t state = 0;
    const std::array<char32_t, 4> codepoints{U'A', U'\u00E9', U'\u2603', U'\U0001F600'};
    std::array<char, 16> utf8{};
    const char32_t* fromNext = nullptr;
    char* toNext = nullptr;
    REQUIRE(methods.out(facet, &state, codepoints.data(), codepoints.data() + codepoints.size(), &fromNext,
                        utf8.data(), utf8.data() + utf8.size(), &toNext) == 0);
    REQUIRE(fromNext == codepoints.data() + codepoints.size());
    const std::size_t utf8Len = static_cast<std::size_t>(toNext - utf8.data());
    REQUIRE(utf8Len == 10);
    REQUIRE(std::memcmp(utf8.data(), "A\xC3\xA9\xE2\x98\x83\xF0\x9F\x98\x80", 10) == 0);

    std::array<char32_t, 4> decoded{};
    const char* inNext = nullptr;
    char32_t* outNext = nullptr;
    REQUIRE(methods.in(facet, &state, utf8.data(), utf8.data() + utf8Len, &inNext,
                       decoded.data(), decoded.data() + decoded.size(), &outNext) == 0);
    REQUIRE(inNext == utf8.data() + utf8Len && outNext == decoded.data() + decoded.size());
    REQUIRE(decoded == codepoints);

    REQUIRE(methods.length(facet, &state, utf8.data(), utf8.data() + utf8Len, 2) == 3);
    REQUIRE(methods.length(facet, &state, utf8.data(), utf8.data() + utf8Len, 10) == 10);

    REQUIRE(methods.in(facet, &state, utf8.data(), utf8.data() + 9, &inNext,
                       decoded.data(), decoded.data() + decoded.size(), &outNext) == 1);
    REQUIRE(inNext == utf8.data() + 6 && outNext == decoded.data() + 3);

    const std::array<char, 2> badUtf8{static_cast<char>(0xC0), static_cast<char>(0xAF)};
    REQUIRE(methods.in(facet, &state, badUtf8.data(), badUtf8.data() + badUtf8.size(), &inNext,
                       decoded.data(), decoded.data() + decoded.size(), &outNext) == 2);
    REQUIRE(inNext == badUtf8.data() && outNext == decoded.data());

    const std::array<char32_t, 1> surrogate{static_cast<char32_t>(0xD800u)};
    REQUIRE(methods.out(facet, &state, surrogate.data(), surrogate.data() + 1, &fromNext,
                        utf8.data(), utf8.data() + utf8.size(), &toNext) == 2);
    REQUIRE(fromNext == surrogate.data() && toNext == utf8.data());

    REQUIRE(methods.out(facet, &state, codepoints.data(), codepoints.data() + codepoints.size(), &fromNext,
                        utf8.data(), utf8.data() + 2, &toNext) == 1);
    REQUIRE(fromNext == codepoints.data() + 1 && toNext == utf8.data() + 1);

    char* unshiftNext = nullptr;
    REQUIRE(methods.unshift(facet, &state, utf8.data(), utf8.data() + utf8.size(), &unshiftNext) == 3);
    REQUIRE(unshiftNext == utf8.data());
}

void CheckClassicCollateAndMessages() {
    auto* collate = UseFacet(Classic(), _ZNSt3__17collateIcE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(collate), "NSt3__17collateIcEE") == 0);
    GuestCollateCharVtable collateMethods{};
    std::memcpy(&collateMethods, collate->vtable, sizeof(collateMethods));
    const char alpha[] = "alpha";
    const char beta[] = "beta";
    REQUIRE(collateMethods.compare(collate, alpha, alpha + 5, alpha, alpha + 5) == 0);
    REQUIRE(collateMethods.compare(collate, alpha, alpha + 5, beta, beta + 4) < 0);
    REQUIRE(collateMethods.compare(collate, beta, beta + 4, alpha, alpha + 5) > 0);
    REQUIRE(collateMethods.compare(collate, alpha, alpha + 3, alpha, alpha + 5) < 0);

    GuestLibcxxString transformed{};
    REQUIRE(collateMethods.transform(&transformed, collate, alpha, alpha + 5) == &transformed);
    REQUIRE(ReadGuestString(transformed, true) == "alpha");
    const std::string longText(40, 'z');
    REQUIRE(collateMethods.transform(&transformed, collate, longText.data(), longText.data() + longText.size()) == &transformed);
    REQUIRE(ReadGuestString(transformed, true) == longText);
    REQUIRE(collateMethods.hash(collate, alpha, alpha + 5) == collateMethods.hash(collate, alpha, alpha + 5));
    REQUIRE(collateMethods.hash(collate, alpha, alpha + 5) != collateMethods.hash(collate, beta, beta + 4));

    auto* messages = UseFacet(Classic(), _ZNSt3__18messagesIcE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(messages), "NSt3__18messagesIcEE") == 0);
    GuestMessagesCharVtable messagesMethods{};
    std::memcpy(&messagesMethods, messages->vtable, sizeof(messagesMethods));
    const GuestLibcxxString catalogName = MakeShortGuestString("default");
    REQUIRE(messagesMethods.open(messages, &catalogName, &Classic()) == -1);
    const GuestLibcxxString fallback = MakeShortGuestString("fallback");
    GuestLibcxxString messageResult{};
    REQUIRE(messagesMethods.get(&messageResult, messages, -1, 0, 1, &fallback) == &messageResult);
    REQUIRE(ReadGuestString(messageResult, true) == "fallback");
    messagesMethods.close(messages, -1);
}

void CheckClassicNumpunct() {
    auto* narrow = UseFacet(Classic(), _ZNSt3__18numpunctIcE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(narrow), "NSt3__18numpunctIcEE") == 0);
    GuestNumpunctCharVtable narrowMethods{};
    std::memcpy(&narrowMethods, narrow->vtable, sizeof(narrowMethods));
    REQUIRE(narrowMethods.decimalPoint(narrow) == '.');
    REQUIRE(narrowMethods.thousandsSep(narrow) == ',');
    GuestLibcxxString text{};
    REQUIRE(narrowMethods.grouping(&text, narrow) == &text && ReadGuestString(text, true).empty());
    REQUIRE(narrowMethods.truename(&text, narrow) == &text && ReadGuestString(text, true) == "true");
    REQUIRE(narrowMethods.falsename(&text, narrow) == &text && ReadGuestString(text, true) == "false");

    auto* wide = UseFacet(Classic(), _ZNSt3__18numpunctIwE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(wide), "NSt3__18numpunctIwEE") == 0);
    GuestNumpunctWideVtable wideMethods{};
    std::memcpy(&wideMethods, wide->vtable, sizeof(wideMethods));
    REQUIRE(wideMethods.decimalPoint(wide) == u'.');
    REQUIRE(wideMethods.thousandsSep(wide) == u',');
    REQUIRE(wideMethods.grouping(&text, wide) == &text && ReadGuestString(text, true).empty());
    REQUIRE(wideMethods.truename(&text, wide) == &text && ReadGuestWideString(text, true) == u"true");
    REQUIRE(wideMethods.falsename(&text, wide) == &text && ReadGuestWideString(text, true) == u"false");
}

int APS5_VABI RejectOverflow(void*, int) { return -1; }

void CheckClassicTimePut() {
    auto* timePut = UseFacet(Classic(), _ZNSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix);
    REQUIRE(std::strcmp(TypeName(timePut), "NSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEEE") == 0);
    GuestTimePutCharVtable methods{};
    std::memcpy(&methods, timePut->vtable, sizeof(methods));

    LibcxxStreambufVtable bufVtable{};
    bufVtable.overflow = RejectOverflow;
    std::array<char, 64> storage{};
    LibcxxStreambuf stream{&bufVtable, nullptr, nullptr, nullptr, nullptr, storage.data(), storage.data(), storage.data() + storage.size()};
    GuestTm tm{};
    tm.tm_year = 126;
    tm.tm_mon = 11;
    tm.tm_mday = 11;
    tm.tm_hour = 9;
    tm.tm_min = 5;
    tm.tm_sec = 7;
    REQUIRE(methods.doPut(timePut, &stream, nullptr, ' ', &tm, 'Y', '\0') == &stream);
    REQUIRE(std::string_view(storage.data(), static_cast<std::size_t>(stream.putCurrent - storage.data())) == "2026");

    LibcxxStreambuf full{&bufVtable, nullptr, nullptr, nullptr, nullptr, storage.data(), storage.data() + 2, storage.data() + 2};
    REQUIRE(methods.doPut(timePut, &full, nullptr, ' ', &tm, 'Y', '\0') == nullptr);
    REQUIRE(methods.doPut(timePut, nullptr, nullptr, ' ', &tm, 'Y', '\0') == nullptr);
    RequireInvalid([&] { methods.doPut(timePut, &stream, nullptr, ' ', nullptr, 'Y', '\0'); });
}

}

int main() {
    const std::array<void*, 10> heap{};
    ApplicationHeapRegister_nid_no_patch(heap.data());
    CheckClassic();
    CheckClassicCtype();
    CheckClassicUtf32Codecvt();
    CheckClassicCollateAndMessages();
    CheckClassicNumpunct();
    CheckClassicTimePut();
    CheckDefaultCopyAssign();
    CheckInstalledFacet();
    CheckStandardSlotReplacement();
    CheckNullFacetShares();
    CheckLargeId();
    CheckAssignReleasesLastOwner();
    CheckInstallFailureReleasesFacet();
    CheckInvalid();
    CheckClassicUtf32CodecvtBehavior();
    std::puts("guest libc++ locale tests passed");
    return 0;
}
