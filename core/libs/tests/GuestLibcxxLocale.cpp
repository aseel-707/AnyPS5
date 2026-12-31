#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/LibcxxStreambufTransfer.hpp"

#include "prx/libc/include/LibcxxIosInit.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>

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
    &_ZNSt3__17codecvtIDic11__mbstate_tE2idE_nid_postfix,
    &_ZNSt3__17collateIcE2idE_nid_postfix,
    &_ZNSt3__18messagesIcE2idE_nid_postfix,
    &_ZNSt3__18numpunctIcE2idE_nid_postfix,
    &_ZNSt3__18numpunctIwE2idE_nid_postfix,
    &_ZNSt3__15ctypeIwE2idE_nid_postfix,
    &_ZNSt3__17collateIwE2idE_nid_postfix,
    &_ZNSt3__17num_putIwNS_19ostreambuf_iteratorIwNS_11char_traitsIwEEEEE2idE_nid_postfix,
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

struct TimeOutput {
    const void* methods;
    std::byte prefix[0x28];
    char* current;
    char* end;
};

int APS5_VABI RejectOverflow(void*, int) { return -1; }

char APS5_VABI NarrowMarker(const GuestLocale::LibcxxFacet*, char value, char) {
    return value == '@' ? '%' : value;
}

struct RecordingTimePut {
    GuestLocale::LibcxxFacet base;
    char calls[4]{};
    std::size_t count{};
};

void* APS5_VABI RecordTimePut(const GuestLocale::LibcxxFacet* self, void* output, void*, char,
                             const GuestTm*, char conversion, char modifier) {
    auto& recording = *const_cast<RecordingTimePut*>(reinterpret_cast<const RecordingTimePut*>(self));
    REQUIRE(recording.count + 2 <= sizeof(recording.calls));
    recording.calls[recording.count++] = modifier;
    recording.calls[recording.count++] = conversion;
    return output;
}

void CheckTimePut() {
    const auto put = _ZNKSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE3putES4_RNS_8ios_baseEcPK2tmPKcSC__nid_postfix;
    const auto* const facet = UseFacet(Classic(), _ZNSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix);
    const auto* const addressPoint = reinterpret_cast<const std::byte*>(facet->vtable);
    const LibcException::TypeRecord* type;
    std::memcpy(&type, addressPoint - sizeof(void*), sizeof(type));
    REQUIRE(type != nullptr && type->base == &_ZTINSt3__16locale5facetE_nid_postfix);
    REQUIRE(std::strcmp(type->name, "NSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEEE") == 0);
    const struct {
        std::uintptr_t beforeOverflow[13];
        int (APS5_VABI* overflow)(void*, int);
    } methods{{}, RejectOverflow};
    char text[256]{};
    TimeOutput output{&methods, {}, text, text + sizeof(text)};
    alignas(void*) std::byte stream[0x98]{};
    _ZNSt3__18ios_base4initEPv_nid_postfix(stream, &output);
    const GuestTm time{.tm_mday = 7, .tm_mon = 3, .tm_year = 126};
    const auto format = [&](std::string_view pattern, void* target) {
        return put(facet, target, stream, ' ', &time, pattern.data(), pattern.data() + pattern.size());
    };
    REQUIRE(format("date %Y-%m-%Od %% %", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "date 2026-04-07 % %"));
    REQUIRE(format("%E", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "date 2026-04-07 % %%E"));

    const struct {
        GuestLocale::LibcxxFacetVtable facet;
        decltype(&RecordTimePut) put;
    } recordingMethods{guestFacetVtable, RecordTimePut};
    RecordingTimePut recording{{&recordingMethods.facet, 0}};
    constexpr std::string_view modifiers = "%Od%EY";
    REQUIRE(put(&recording.base, &output, stream, ' ', &time, modifiers.data(), modifiers.data() + modifiers.size()) == &output);
    REQUIRE((std::string_view{recording.calls, recording.count} == "OdEY"));

    output.end = output.current + 1;
    REQUIRE(format("XY%Y", &output) == nullptr);
    REQUIRE(output.current == output.end && output.end[-1] == 'X');
    REQUIRE(format("%m", nullptr) == nullptr);

    REQUIRE(setenv_nid_postfix("TZ", "UTC0", 1) == 0);
    output.current = text;
    output.end = text + sizeof(text);
    REQUIRE(format("[%Z]", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "[UTC]"));
    REQUIRE(setenv_nid_postfix("TZ", "EST5", 1) == 0);
    output.current = text;
    REQUIRE(format("%Y", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "2026"));
    REQUIRE(std::strcmp(std::getenv("TZ"), "UTC0") == 0);
    REQUIRE(format("%Z", nullptr) == nullptr);
    REQUIRE(std::strcmp(std::getenv("TZ"), "UTC0") == 0);

#ifdef __GLIBC__
    const std::string longName(128, 'A');
    REQUIRE(setenv_nid_postfix("TZ", (longName + "0").c_str(), 1) == 0);
    output.current = text;
    REQUIRE(format("[%Z]", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "[" + longName + "]"));
#endif

    const struct {
        GuestLocale::LibcxxFacetVtable facet;
        std::uintptr_t beforeNarrow[6];
        char (APS5_VABI* narrow)(const GuestLocale::LibcxxFacet*, char, char);
    } ctypeMethods{guestFacetVtable, {}, NarrowMarker};
    GuestLocale::LibcxxFacet ctype{&ctypeMethods.facet, 0};
    auto custom = Install(Classic(), &ctype, _ZNSt3__16locale2id5__getEv_nid_postfix(&_ZNSt3__15ctypeIcE2idE_nid_postfix));
    GuestLibcxxLocale previous{};
    _ZNSt3__18ios_base5imbueERKNS_6localeE_nid_postfix(&previous, stream, &custom);
    Destroy(previous);
    Destroy(custom);
    output.current = text;
    output.end = text + sizeof(text);
    REQUIRE(format("@m", &output) == &output);
    REQUIRE((std::string_view{text, output.current} == "04"));

    for (const char modifier : {'E', 'O'}) {
        char overlapping[]{'[', '%', modifier, '-', ']'};
        output.current = overlapping + 2;
        output.end = overlapping + 4;
        REQUIRE(format(std::string_view{overlapping + 1, 2}, &output) == &output);
        REQUIRE((std::string_view{overlapping, sizeof(overlapping)} == "[%%%]"));
    }
    _ZNSt3__19basic_iosIcNS_11char_traitsIcEEED2Ev_nid_postfix(stream);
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
    auto& numPutId = _ZNSt3__17num_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix;
    const auto* classicFacet = UseFacet(Classic(), ctypeId);
    const auto* classicNumPut = UseFacet(Classic(), numPutId);
    const std::int64_t numPutOwners = classicNumPut->sharedOwners;
    GuestLibcxxLocale installed = Install(Classic(), &facet, _ZNSt3__16locale2id5__getEv_nid_postfix(&ctypeId));
    REQUIRE(UseFacet(installed, ctypeId) == &facet);
    REQUIRE(UseFacet(Classic(), ctypeId) == classicFacet);
    REQUIRE(UseFacet(installed, _ZNSt3__18numpunctIcE2idE_nid_postfix) == UseFacet(Classic(), _ZNSt3__18numpunctIcE2idE_nid_postfix));
    const int before = zeroSharedCalls;
    Destroy(installed);
    REQUIRE(zeroSharedCalls == before + 1 && zeroSharedFacet == &facet);
    REQUIRE(UseFacet(Classic(), ctypeId) == classicFacet);
    REQUIRE(classicNumPut->sharedOwners == numPutOwners);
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

void CheckClassicUtf32Codecvt() {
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
    CheckTimePut();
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
    std::puts("guest libc++ locale tests passed");
    return 0;
}
