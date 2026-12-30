#include "prx/libc/include/CodecvtUtf.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestLocale.hpp"
#include "prx/libc/include/LibcxxStreambufTransfer.hpp"

#include "prx/libc/include/GuestPtr.hpp"
#include "prx/libc/include/LibcxxIosInit.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace LibcException {
struct TypeInfoVtable;
}

extern "C" {
extern LibcException::TypeInfoVtable _ZTVN10__cxxabiv117__class_type_infoE_nid_postfix;
extern LibcException::TypeInfoVtable _ZTVN10__cxxabiv120__si_class_type_infoE_nid_postfix;
extern LibcException::TypeInfoVtable _ZTVN10__cxxabiv121__vmi_class_type_infoE_nid_postfix;
}

namespace GuestLocale {
LibcxxFacet* LibcxxClassicCtype_nid_no_patch();
std::size_t LibcxxClassicFacetIndex_nid_no_patch(LibcxxLocaleId& facet);
LibcxxFacet* LibcxxClassicFacet_nid_no_patch(LibcxxLocaleId* id);
LibcxxFacet* LibcxxNamedCollate_nid_no_patch();
}

struct GuestLocale::LibcxxLocaleImp {
    std::atomic<std::int64_t> sharedOwners;
    std::vector<GuestLocale::LibcxxFacet*> facets;
    const char* name;
};

namespace {

using GuestLocale::LibcxxFacet;
using GuestLocale::LibcxxLocale;
using GuestLocale::LibcxxLocaleId;
using GuestLocale::LibcxxLocaleImp;

constexpr std::intptr_t PublicBase = 2;
constexpr std::size_t ShortCharCapacity = 22;
constexpr std::size_t ShortWideCapacity = 10;

const void* const* TypeInfoVptr(LibcException::TypeInfoVtable& vtable) {
    return reinterpret_cast<const void* const*>(&vtable) + 2;
}

void WriteLibcxxString(void* result, std::string_view text) {
    std::array<char, 24> representation{};
    if (text.size() <= ShortCharCapacity) {
        representation[0] = static_cast<char>(text.size() << 1u);
        if (!text.empty()) std::memcpy(representation.data() + 1, text.data(), text.size());
        if (!GuestCopyOut_nid_no_patch(result, representation.data(), representation.size())) APS5_INVALID_ARG_EX;
        return;
    }
    const std::uint64_t allocation = (static_cast<std::uint64_t>(text.size()) + 16u) & ~std::uint64_t{15};
    auto* data = static_cast<char*>(_Znwm_nid_postfix(allocation));
    std::memcpy(data, text.data(), text.size());
    data[text.size()] = '\0';
    const std::uint64_t flags = allocation | 1u;
    const std::uint64_t size = text.size();
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
    std::memcpy(representation.data(), &flags, sizeof(flags));
    std::memcpy(representation.data() + 8, &size, sizeof(size));
    std::memcpy(representation.data() + 16, &address, sizeof(address));
    if (!GuestCopyOut_nid_no_patch(result, representation.data(), representation.size())) {
        _ZdlPv_nid_postfix(data);
        APS5_INVALID_ARG_EX;
    }
}

void WriteLibcxxWideString(void* result, std::u16string_view text) {
    std::array<unsigned char, 24> representation{};
    if (text.size() <= ShortWideCapacity) {
        const auto header = static_cast<std::uint16_t>(text.size() << 1u);
        std::memcpy(representation.data(), &header, sizeof(header));
        if (!text.empty()) std::memcpy(representation.data() + sizeof(std::uint16_t), text.data(), text.size() * sizeof(std::uint16_t));
        if (!GuestCopyOut_nid_no_patch(result, representation.data(), representation.size())) APS5_INVALID_ARG_EX;
        return;
    }
    const std::uint64_t allocation = ((static_cast<std::uint64_t>(text.size()) + 1u) | 3u) + 1u;
    auto* data = static_cast<std::uint16_t*>(_Znwm_nid_postfix(allocation * sizeof(std::uint16_t)));
    std::memcpy(data, text.data(), text.size() * sizeof(std::uint16_t));
    data[text.size()] = 0;
    const std::uint64_t flags = allocation | 1u;
    const std::uint64_t size = text.size();
    const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(data));
    std::memcpy(representation.data(), &flags, sizeof(flags));
    std::memcpy(representation.data() + 8, &size, sizeof(size));
    std::memcpy(representation.data() + 16, &address, sizeof(address));
    if (!GuestCopyOut_nid_no_patch(result, representation.data(), representation.size())) {
        _ZdlPv_nid_postfix(data);
        APS5_INVALID_ARG_EX;
    }
}

std::string ReadLibcxxString(const void* source) {
    std::array<char, 24> descriptor{};
    if (!GuestCopyIn_nid_no_patch(descriptor.data(), source, descriptor.size())) APS5_INVALID_ARG_EX;
    const auto flags = static_cast<unsigned char>(descriptor[0]);
    if ((flags & 1u) == 0u) {
        const std::size_t size = flags >> 1u;
        if (size > ShortCharCapacity) APS5_INVALID_ARG_EX;
        return std::string(descriptor.data() + 1, size);
    }
    std::uint64_t capacity = 0;
    std::uint64_t size = 0;
    std::uint64_t address = 0;
    std::memcpy(&capacity, descriptor.data(), sizeof(capacity));
    std::memcpy(&size, descriptor.data() + 8, sizeof(size));
    std::memcpy(&address, descriptor.data() + 16, sizeof(address));
    if (address == 0 || address > UINTPTR_MAX || size >= UINTPTR_MAX - address || size >= (capacity & ~std::uint64_t{1})) {
        APS5_INVALID_ARG_EX;
    }
    std::string text(size, '\0');
    if (size != 0 && !GuestCopyIn_nid_no_patch(text.data(), reinterpret_cast<const void*>(static_cast<std::uintptr_t>(address)), size)) {
        APS5_INVALID_ARG_EX;
    }
    return text;
}

template <typename T>
std::size_t CheckRangeCount(const T* first, const T* last) {
    if (first == last) return 0;
    if (first == nullptr || last == nullptr) APS5_INVALID_ARG_EX;
    const auto start = reinterpret_cast<std::uintptr_t>(first);
    const auto end = reinterpret_cast<std::uintptr_t>(last);
    if (end < start || (end - start) % sizeof(T) != 0) APS5_INVALID_ARG_EX;
    return (end - start) / sizeof(T);
}

bool IsInstallableFacet(const LibcxxFacet* facet) {
    if (facet == nullptr || reinterpret_cast<std::uintptr_t>(facet) % alignof(std::int64_t) != 0) return false;
    LibcxxFacet snapshot{};
    if (!GuestCopyIn_nid_no_patch(&snapshot, facet, sizeof(snapshot)) || snapshot.vtable == nullptr) return false;
    GuestLocale::LibcxxFacetVtable vtable{};
    return GuestCopyIn_nid_no_patch(&vtable, snapshot.vtable, sizeof(vtable)) && vtable.onZeroShared != nullptr;
}

void AddShared(LibcxxFacet* facet) {
    std::atomic_ref<std::int64_t>(facet->sharedOwners).fetch_add(1, std::memory_order_relaxed);
}

void ReleaseShared(LibcxxFacet* facet) {
    if (std::atomic_ref<std::int64_t>(facet->sharedOwners).fetch_sub(1, std::memory_order_acq_rel) == 0)
        facet->vtable->onZeroShared(facet);
}

void Acquire(LibcxxLocaleImp* imp) {
    imp->sharedOwners.fetch_add(1, std::memory_order_relaxed);
}

void Release(LibcxxLocaleImp* imp) {
    if (imp->sharedOwners.fetch_sub(1, std::memory_order_acq_rel) != 0) return;
    std::unique_ptr<LibcxxLocaleImp> owned(imp);
    for (LibcxxFacet* facet : owned->facets)
        if (facet != nullptr) ReleaseShared(facet);
}

void APS5_VABI DeleteStaticFacet(LibcxxFacet*) {
    throw std::invalid_argument("libc++ classic facet: cannot delete the static facet");
}

void APS5_VABI DeleteCharCodecvt(LibcxxFacet* facet) {
    _ZNSt3__17codecvtIcc11__mbstate_tED2Ev_nid_postfix(facet);
    _ZdlPv_nid_postfix(facet);
}

bool APS5_VABI CharCodecvtAlwaysNoconv(const void*) { return true; }

struct CharCodecvtVtable {
    std::intptr_t offsetToTop;
    const LibcException::MultipleTypeRecord<2>* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE6do_outERS1_PKcS5_RS5_PcS7_RS7__nid_postfix) out;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE5do_inERS1_PKcS5_RS5_PcS7_RS7__nid_postfix) in;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE10do_unshiftERS1_PcS4_RS4__nid_postfix) unshift;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE11do_encodingEv_nid_postfix) encoding;
    decltype(&CharCodecvtAlwaysNoconv) alwaysNoconv;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE9do_lengthERS1_PKcS5_m_nid_postfix) length;
    decltype(&_ZNKSt3__17codecvtIcc11__mbstate_tE13do_max_lengthEv_nid_postfix) maxLength;
};
static_assert(offsetof(CharCodecvtVtable, facet) == 0x10);
static_assert(offsetof(CharCodecvtVtable, alwaysNoconv) == 0x48);
static_assert(sizeof(CharCodecvtVtable) == 0x60);

LibcxxFacet* ClassicCharCodecvt() {
    static const CharCodecvtVtable vtable{
        0, &_ZTINSt3__17codecvtIcc11__mbstate_tEE_nid_postfix,
        {_ZNSt3__17codecvtIcc11__mbstate_tED2Ev_nid_postfix, DeleteCharCodecvt,
         _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        _ZNKSt3__17codecvtIcc11__mbstate_tE6do_outERS1_PKcS5_RS5_PcS7_RS7__nid_postfix,
        _ZNKSt3__17codecvtIcc11__mbstate_tE5do_inERS1_PKcS5_RS5_PcS7_RS7__nid_postfix,
        _ZNKSt3__17codecvtIcc11__mbstate_tE10do_unshiftERS1_PcS4_RS4__nid_postfix,
        _ZNKSt3__17codecvtIcc11__mbstate_tE11do_encodingEv_nid_postfix, CharCodecvtAlwaysNoconv,
        _ZNKSt3__17codecvtIcc11__mbstate_tE9do_lengthERS1_PKcS5_m_nid_postfix,
        _ZNKSt3__17codecvtIcc11__mbstate_tE13do_max_lengthEv_nid_postfix,
    };
    static LibcxxFacet codecvt{&vtable.facet, 1};
    return &codecvt;
}

constexpr int CodecvtOk = 0;
constexpr int CodecvtPartial = 1;
constexpr int CodecvtError = 2;
constexpr int CodecvtNoconv = 3;

int DecodeUtf8One(const unsigned char* bytes, std::size_t available, char32_t& codepoint, std::size_t& consumed) {
    const unsigned char b0 = bytes[0];
    if (b0 < 0x80u) {
        codepoint = b0;
        consumed = 1;
        return CodecvtOk;
    }
    if (b0 < 0xC2u) return CodecvtError;
    if (b0 < 0xE0u) {
        if (available < 2) return CodecvtPartial;
        const unsigned char b1 = bytes[1];
        if ((b1 & 0xC0u) != 0x80u) return CodecvtError;
        codepoint = (static_cast<char32_t>(b0 & 0x1Fu) << 6u) | static_cast<char32_t>(b1 & 0x3Fu);
        consumed = 2;
        return CodecvtOk;
    }
    if (b0 < 0xF0u) {
        if (available >= 2) {
            const unsigned char b1 = bytes[1];
            if ((b1 & 0xC0u) != 0x80u) return CodecvtError;
            if (b0 == 0xE0u && b1 < 0xA0u) return CodecvtError;
            if (b0 == 0xEDu && b1 >= 0xA0u) return CodecvtError;
        }
        if (available < 3) return CodecvtPartial;
        const unsigned char b2 = bytes[2];
        if ((b2 & 0xC0u) != 0x80u) return CodecvtError;
        codepoint = (static_cast<char32_t>(b0 & 0x0Fu) << 12u) |
                    (static_cast<char32_t>(bytes[1] & 0x3Fu) << 6u) |
                    static_cast<char32_t>(b2 & 0x3Fu);
        consumed = 3;
        return CodecvtOk;
    }
    if (b0 <= 0xF4u) {
        if (available >= 2) {
            const unsigned char b1 = bytes[1];
            if ((b1 & 0xC0u) != 0x80u) return CodecvtError;
            if (b0 == 0xF0u && b1 < 0x90u) return CodecvtError;
            if (b0 == 0xF4u && b1 >= 0x90u) return CodecvtError;
        }
        if (available >= 3 && (bytes[2] & 0xC0u) != 0x80u) return CodecvtError;
        if (available < 4) return CodecvtPartial;
        const unsigned char b3 = bytes[3];
        if ((b3 & 0xC0u) != 0x80u) return CodecvtError;
        codepoint = (static_cast<char32_t>(b0 & 0x07u) << 18u) |
                    (static_cast<char32_t>(bytes[1] & 0x3Fu) << 12u) |
                    (static_cast<char32_t>(bytes[2] & 0x3Fu) << 6u) |
                    static_cast<char32_t>(b3 & 0x3Fu);
        consumed = 4;
        return CodecvtOk;
    }
    return CodecvtError;
}

int APS5_VABI Utf32CodecvtOut(
    const LibcxxFacet*, void*, const char32_t* from, const char32_t* fromEnd, const char32_t** fromNext,
    char* to, char* toEnd, char** toNext) {
    const std::size_t inCount = CheckRangeCount(from, fromEnd);
    const std::size_t outCount = CheckRangeCount(to, toEnd);
    if (fromNext == nullptr || toNext == nullptr) APS5_INVALID_ARG_EX;
    std::vector<char32_t> input(inCount);
    if (inCount != 0 && !GuestCopyIn_nid_no_patch(input.data(), from, inCount * sizeof(char32_t))) APS5_INVALID_ARG_EX;
    std::vector<char> output;
    output.reserve(std::min<std::size_t>(outCount, inCount * 4));
    std::size_t consumed = 0;
    int status = CodecvtOk;
    for (; consumed < inCount; ++consumed) {
        const char32_t cp = input[consumed];
        if ((cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
            status = CodecvtError;
            break;
        }
        std::array<char, 4> encoded{};
        std::size_t bytes = 0;
        if (cp < 0x80u) {
            encoded[0] = static_cast<char>(cp);
            bytes = 1;
        } else if (cp < 0x800u) {
            encoded[0] = static_cast<char>(0xC0u | (cp >> 6u));
            encoded[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
            bytes = 2;
        } else if (cp < 0x10000u) {
            encoded[0] = static_cast<char>(0xE0u | (cp >> 12u));
            encoded[1] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
            encoded[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
            bytes = 3;
        } else {
            encoded[0] = static_cast<char>(0xF0u | (cp >> 18u));
            encoded[1] = static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu));
            encoded[2] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
            encoded[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
            bytes = 4;
        }
        if (output.size() + bytes > outCount) {
            status = CodecvtPartial;
            break;
        }
        output.insert(output.end(), encoded.begin(), encoded.begin() + static_cast<std::ptrdiff_t>(bytes));
    }
    if (!output.empty() && !GuestCopyOut_nid_no_patch(to, output.data(), output.size())) APS5_INVALID_ARG_EX;
    const char32_t* nextFrom = from + consumed;
    char* nextTo = to + output.size();
    if (!GuestCopyOut_nid_no_patch(fromNext, &nextFrom, sizeof(nextFrom)) ||
        !GuestCopyOut_nid_no_patch(toNext, &nextTo, sizeof(nextTo))) {
        APS5_INVALID_ARG_EX;
    }
    return status;
}

int APS5_VABI Utf32CodecvtIn(
    const LibcxxFacet*, void*, const char* from, const char* fromEnd, const char** fromNext,
    char32_t* to, char32_t* toEnd, char32_t** toNext) {
    const std::size_t inCount = CheckRangeCount(from, fromEnd);
    const std::size_t outCount = CheckRangeCount(to, toEnd);
    if (fromNext == nullptr || toNext == nullptr) APS5_INVALID_ARG_EX;
    std::vector<unsigned char> input(inCount);
    if (inCount != 0 && !GuestCopyIn_nid_no_patch(input.data(), from, inCount)) APS5_INVALID_ARG_EX;
    std::vector<char32_t> output;
    output.reserve(std::min(inCount, outCount));
    std::size_t offset = 0;
    int status = CodecvtOk;
    while (offset < inCount) {
        if (output.size() == outCount) {
            status = CodecvtPartial;
            break;
        }
        char32_t cp = 0;
        std::size_t step = 0;
        const int decoded = DecodeUtf8One(input.data() + offset, inCount - offset, cp, step);
        if (decoded != CodecvtOk) {
            status = decoded;
            break;
        }
        output.push_back(cp);
        offset += step;
    }
    if (!output.empty() && !GuestCopyOut_nid_no_patch(to, output.data(), output.size() * sizeof(char32_t))) APS5_INVALID_ARG_EX;
    const char* nextFrom = from + offset;
    char32_t* nextTo = to + output.size();
    if (!GuestCopyOut_nid_no_patch(fromNext, &nextFrom, sizeof(nextFrom)) ||
        !GuestCopyOut_nid_no_patch(toNext, &nextTo, sizeof(nextTo))) {
        APS5_INVALID_ARG_EX;
    }
    return status;
}

int APS5_VABI Utf32CodecvtUnshift(const LibcxxFacet*, void*, char* to, char*, char** toNext) {
    if (toNext == nullptr || !GuestCopyOut_nid_no_patch(toNext, &to, sizeof(to))) APS5_INVALID_ARG_EX;
    return CodecvtNoconv;
}

int APS5_VABI Utf32CodecvtEncoding(const LibcxxFacet*) { return 0; }
bool APS5_VABI Utf32CodecvtAlwaysNoconv(const LibcxxFacet*) { return false; }

int APS5_VABI Utf32CodecvtLength(const LibcxxFacet*, void*, const char* from, const char* fromEnd, std::size_t max) {
    const std::size_t inCount = CheckRangeCount(from, fromEnd);
    std::vector<unsigned char> input(inCount);
    if (inCount != 0 && !GuestCopyIn_nid_no_patch(input.data(), from, inCount)) APS5_INVALID_ARG_EX;
    std::size_t offset = 0;
    std::size_t units = 0;
    while (offset < inCount && units < max) {
        char32_t cp = 0;
        std::size_t step = 0;
        if (DecodeUtf8One(input.data() + offset, inCount - offset, cp, step) != CodecvtOk) break;
        offset += step;
        ++units;
    }
    return static_cast<int>(std::min<std::size_t>(offset, static_cast<std::size_t>(std::numeric_limits<int>::max())));
}

int APS5_VABI Utf32CodecvtMaxLength(const LibcxxFacet*) { return 4; }

struct Utf32CodecvtVtable {
    std::intptr_t offsetToTop;
    const LibcException::MultipleTypeRecord<2>* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&Utf32CodecvtOut) out;
    decltype(&Utf32CodecvtIn) in;
    decltype(&Utf32CodecvtUnshift) unshift;
    decltype(&Utf32CodecvtEncoding) encoding;
    decltype(&Utf32CodecvtAlwaysNoconv) alwaysNoconv;
    decltype(&Utf32CodecvtLength) length;
    decltype(&Utf32CodecvtMaxLength) maxLength;
};
static_assert(offsetof(Utf32CodecvtVtable, facet) == 0x10);
static_assert(offsetof(Utf32CodecvtVtable, alwaysNoconv) == 0x48);
static_assert(sizeof(Utf32CodecvtVtable) == 0x60);

LibcxxFacet* ClassicUtf32Codecvt() {
    static const LibcException::TypeRecord codecvtBaseType{
        TypeInfoVptr(_ZTVN10__cxxabiv117__class_type_infoE_nid_postfix), "NSt3__112codecvt_baseE", nullptr,
    };
    static const LibcException::MultipleTypeRecord<2> utf32CodecvtType{
        TypeInfoVptr(_ZTVN10__cxxabiv121__vmi_class_type_infoE_nid_postfix), "NSt3__17codecvtIDic11__mbstate_tEE", 0, 2,
        {{&_ZTINSt3__16locale5facetE_nid_postfix, PublicBase}, {&codecvtBaseType, PublicBase}},
    };
    static const Utf32CodecvtVtable vtable{
        0, &utf32CodecvtType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        Utf32CodecvtOut, Utf32CodecvtIn, Utf32CodecvtUnshift, Utf32CodecvtEncoding,
        Utf32CodecvtAlwaysNoconv, Utf32CodecvtLength, Utf32CodecvtMaxLength,
    };
    static LibcxxFacet facet{&vtable.facet, 1};
    return &facet;
}

int APS5_VABI CollateCharCompare(const LibcxxFacet*, const char* lo1, const char* hi1, const char* lo2, const char* hi2) {
    const std::size_t n1 = CheckRangeCount(lo1, hi1);
    const std::size_t n2 = CheckRangeCount(lo2, hi2);
    std::string left(n1, '\0');
    std::string right(n2, '\0');
    if (n1 != 0 && !GuestCopyIn_nid_no_patch(left.data(), lo1, n1)) APS5_INVALID_ARG_EX;
    if (n2 != 0 && !GuestCopyIn_nid_no_patch(right.data(), lo2, n2)) APS5_INVALID_ARG_EX;
    const std::size_t common = std::min(n1, n2);
    for (std::size_t i = 0; i < common; ++i) {
        if (left[i] < right[i]) return -1;
        if (right[i] < left[i]) return 1;
    }
    if (n1 < n2) return -1;
    if (n2 < n1) return 1;
    return 0;
}

void* APS5_VABI CollateCharTransform(void* result, const LibcxxFacet*, const char* lo, const char* hi) {
    const std::size_t count = CheckRangeCount(lo, hi);
    std::string text(count, '\0');
    if (count != 0 && !GuestCopyIn_nid_no_patch(text.data(), lo, count)) APS5_INVALID_ARG_EX;
    WriteLibcxxString(result, text);
    return result;
}

std::int64_t APS5_VABI CollateCharHash(const LibcxxFacet*, const char* lo, const char* hi) {
    const std::size_t count = CheckRangeCount(lo, hi);
    std::string text(count, '\0');
    if (count != 0 && !GuestCopyIn_nid_no_patch(text.data(), lo, count)) APS5_INVALID_ARG_EX;
    std::uint64_t hash = 0;
    for (char c : text) {
        hash = (hash << 4u) + static_cast<unsigned char>(c);
        const std::uint64_t high = hash & 0xF000000000000000ull;
        if (high != 0) hash ^= high >> 56u;
        hash &= ~high;
    }
    return static_cast<std::int64_t>(hash);
}

struct CollateCharVtable {
    std::intptr_t offsetToTop;
    const LibcException::TypeRecord* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&CollateCharCompare) compare;
    decltype(&CollateCharTransform) transform;
    decltype(&CollateCharHash) hash;
};
static_assert(offsetof(CollateCharVtable, facet) == 0x10);
static_assert(offsetof(CollateCharVtable, compare) == 0x28);
static_assert(sizeof(CollateCharVtable) == 0x40);

LibcxxFacet* ClassicCollateChar() {
    static const LibcException::TypeRecord collateType{
        TypeInfoVptr(_ZTVN10__cxxabiv120__si_class_type_infoE_nid_postfix), "NSt3__17collateIcEE",
        &_ZTINSt3__16locale5facetE_nid_postfix,
    };
    static const CollateCharVtable vtable{
        0, &collateType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        CollateCharCompare, CollateCharTransform, CollateCharHash,
    };
    static LibcxxFacet facet{&vtable.facet, 1};
    return &facet;
}

std::int64_t APS5_VABI MessagesCharOpen(const LibcxxFacet*, const void* name, const LibcxxLocale* loc) {
    static_cast<void>(ReadLibcxxString(name));
    if (loc == nullptr || !GuestReadable_nid_no_patch(loc, sizeof(*loc))) APS5_INVALID_ARG_EX;
    return -1;
}

void* APS5_VABI MessagesCharGet(void* result, const LibcxxFacet*, std::int64_t, int, int, const void* fallback) {
    const std::string text = ReadLibcxxString(fallback);
    WriteLibcxxString(result, text);
    return result;
}

void APS5_VABI MessagesCharClose(const LibcxxFacet*, std::int64_t) {}

struct MessagesCharVtable {
    std::intptr_t offsetToTop;
    const LibcException::MultipleTypeRecord<2>* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&MessagesCharOpen) open;
    decltype(&MessagesCharGet) get;
    decltype(&MessagesCharClose) close;
};
static_assert(offsetof(MessagesCharVtable, facet) == 0x10);
static_assert(offsetof(MessagesCharVtable, open) == 0x28);
static_assert(sizeof(MessagesCharVtable) == 0x40);

LibcxxFacet* ClassicMessagesChar() {
    static const LibcException::TypeRecord messagesBaseType{
        TypeInfoVptr(_ZTVN10__cxxabiv117__class_type_infoE_nid_postfix), "NSt3__113messages_baseE", nullptr,
    };
    static const LibcException::MultipleTypeRecord<2> messagesType{
        TypeInfoVptr(_ZTVN10__cxxabiv121__vmi_class_type_infoE_nid_postfix), "NSt3__18messagesIcEE", 0, 2,
        {{&_ZTINSt3__16locale5facetE_nid_postfix, PublicBase}, {&messagesBaseType, PublicBase}},
    };
    static const MessagesCharVtable vtable{
        0, &messagesType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        MessagesCharOpen, MessagesCharGet, MessagesCharClose,
    };
    static LibcxxFacet facet{&vtable.facet, 1};
    return &facet;
}

struct NumpunctCharObject {
    LibcxxFacet base;
    std::array<char, 24> grouping;
    char decimalPoint;
    char thousandsSep;
};
static_assert(offsetof(NumpunctCharObject, grouping) == 0x10);
static_assert(offsetof(NumpunctCharObject, decimalPoint) == 0x28);
static_assert(offsetof(NumpunctCharObject, thousandsSep) == 0x29);

char APS5_VABI NumpunctCharDecimalPoint(const LibcxxFacet*) { return '.'; }
char APS5_VABI NumpunctCharThousandsSep(const LibcxxFacet*) { return ','; }
void* APS5_VABI NumpunctGrouping(void* result, const LibcxxFacet*) {
    WriteLibcxxString(result, {});
    return result;
}
void* APS5_VABI NumpunctCharTruename(void* result, const LibcxxFacet*) {
    WriteLibcxxString(result, "true");
    return result;
}
void* APS5_VABI NumpunctCharFalsename(void* result, const LibcxxFacet*) {
    WriteLibcxxString(result, "false");
    return result;
}

struct NumpunctCharVtable {
    std::intptr_t offsetToTop;
    const LibcException::TypeRecord* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&NumpunctCharDecimalPoint) decimalPoint;
    decltype(&NumpunctCharThousandsSep) thousandsSep;
    decltype(&NumpunctGrouping) grouping;
    decltype(&NumpunctCharTruename) truename;
    decltype(&NumpunctCharFalsename) falsename;
};
static_assert(offsetof(NumpunctCharVtable, facet) == 0x10);
static_assert(offsetof(NumpunctCharVtable, decimalPoint) == 0x28);
static_assert(sizeof(NumpunctCharVtable) == 0x50);

LibcxxFacet* ClassicNumpunctChar() {
    static const LibcException::TypeRecord numpunctType{
        TypeInfoVptr(_ZTVN10__cxxabiv120__si_class_type_infoE_nid_postfix), "NSt3__18numpunctIcEE",
        &_ZTINSt3__16locale5facetE_nid_postfix,
    };
    static const NumpunctCharVtable vtable{
        0, &numpunctType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        NumpunctCharDecimalPoint, NumpunctCharThousandsSep, NumpunctGrouping, NumpunctCharTruename, NumpunctCharFalsename,
    };
    static NumpunctCharObject facet{{&vtable.facet, 1}, {}, '.', ','};
    return &facet.base;
}

struct NumpunctWideObject {
    LibcxxFacet base;
    std::array<char, 24> grouping;
    std::uint16_t decimalPoint;
    std::uint16_t thousandsSep;
};
static_assert(offsetof(NumpunctWideObject, grouping) == 0x10);
static_assert(offsetof(NumpunctWideObject, decimalPoint) == 0x28);
static_assert(offsetof(NumpunctWideObject, thousandsSep) == 0x2a);

std::uint16_t APS5_VABI NumpunctWideDecimalPoint(const LibcxxFacet*) { return u'.'; }
std::uint16_t APS5_VABI NumpunctWideThousandsSep(const LibcxxFacet*) { return u','; }
void* APS5_VABI NumpunctWideTruename(void* result, const LibcxxFacet*) {
    WriteLibcxxWideString(result, u"true");
    return result;
}
void* APS5_VABI NumpunctWideFalsename(void* result, const LibcxxFacet*) {
    WriteLibcxxWideString(result, u"false");
    return result;
}

struct NumpunctWideVtable {
    std::intptr_t offsetToTop;
    const LibcException::TypeRecord* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&NumpunctWideDecimalPoint) decimalPoint;
    decltype(&NumpunctWideThousandsSep) thousandsSep;
    decltype(&NumpunctGrouping) grouping;
    decltype(&NumpunctWideTruename) truename;
    decltype(&NumpunctWideFalsename) falsename;
};
static_assert(offsetof(NumpunctWideVtable, facet) == 0x10);
static_assert(offsetof(NumpunctWideVtable, decimalPoint) == 0x28);
static_assert(sizeof(NumpunctWideVtable) == 0x50);

LibcxxFacet* ClassicNumpunctWide() {
    static const LibcException::TypeRecord numpunctType{
        TypeInfoVptr(_ZTVN10__cxxabiv120__si_class_type_infoE_nid_postfix), "NSt3__18numpunctIwEE",
        &_ZTINSt3__16locale5facetE_nid_postfix,
    };
    static const NumpunctWideVtable vtable{
        0, &numpunctType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        NumpunctWideDecimalPoint, NumpunctWideThousandsSep, NumpunctGrouping, NumpunctWideTruename, NumpunctWideFalsename,
    };
    static NumpunctWideObject facet{{&vtable.facet, 1}, {}, u'.', u','};
    return &facet.base;
}

LibcxxStreambuf* APS5_VABI TimePutCharDoPut(
    const LibcxxFacet*, LibcxxStreambuf* out, void*, char, const GuestTm* time, char format, char modifier) {
    if (out == nullptr) return nullptr;
    GuestTm snapshot{};
    if (!GuestCopyIn_nid_no_patch(&snapshot, time, sizeof(snapshot))) APS5_INVALID_ARG_EX;
    char pattern[5]{'x', '%', '\0', '\0', '\0'};
    if (modifier != '\0') {
        pattern[2] = modifier;
        pattern[3] = format;
    } else {
        pattern[2] = format;
    }
    std::vector<char> buffer(256, '\0');
    std::size_t written = 0;
    while (buffer.size() <= 4096) {
        written = strftime_nid_postfix(buffer.data(), buffer.size(), pattern, &snapshot);
        if (written != 0) break;
        buffer.resize(buffer.size() * 2, '\0');
    }
    if (written <= 1) return out;
    const auto payloadLength = static_cast<std::int64_t>(written - 1);
    const auto put = _ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsputnEPKcl_nid_postfix(out, buffer.data() + 1, payloadLength);
    return put == payloadLength ? out : nullptr;
}

struct TimePutCharVtable {
    std::intptr_t offsetToTop;
    const LibcException::TypeRecord* type;
    GuestLocale::LibcxxFacetVtable facet;
    decltype(&TimePutCharDoPut) doPut;
};
static_assert(offsetof(TimePutCharVtable, facet) == 0x10);
static_assert(offsetof(TimePutCharVtable, doPut) == 0x28);
static_assert(sizeof(TimePutCharVtable) == 0x30);

LibcxxFacet* ClassicTimePutChar() {
    static const LibcException::TypeRecord timePutType{
        TypeInfoVptr(_ZTVN10__cxxabiv120__si_class_type_infoE_nid_postfix),
        "NSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEEE",
        &_ZTINSt3__16locale5facetE_nid_postfix,
    };
    static const TimePutCharVtable vtable{
        0, &timePutType,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, DeleteStaticFacet, _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        TimePutCharDoPut,
    };
    static LibcxxFacet facet{&vtable.facet, 1};
    return &facet;
}

LibcxxLocaleImp* MakeClassic() {
    struct ClassicEntry {
        LibcxxLocaleId* id;
        LibcxxFacet* (*provider)();
    };
    const ClassicEntry entries[]{
        {&_ZNSt3__15ctypeIcE2idE_nid_postfix, GuestLocale::LibcxxClassicCtype_nid_no_patch},
        {&_ZNSt3__17codecvtIcc11__mbstate_tE2idE_nid_postfix, ClassicCharCodecvt},
        {&_ZNSt3__17codecvtIDic11__mbstate_tE2idE_nid_postfix, ClassicUtf32Codecvt},
        {&_ZNSt3__17collateIcE2idE_nid_postfix, ClassicCollateChar},
        {&_ZNSt3__18messagesIcE2idE_nid_postfix, ClassicMessagesChar},
        {&_ZNSt3__18numpunctIcE2idE_nid_postfix, ClassicNumpunctChar},
        {&_ZNSt3__18numpunctIwE2idE_nid_postfix, ClassicNumpunctWide},
        {&_ZNSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix, ClassicTimePutChar},
        {&_ZNSt3__17num_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE2idE_nid_postfix, LibcxxNumPutFacet_nid_no_patch},
        {&_ZNSt3__15ctypeIwE2idE_nid_postfix, [] { return GuestLocale::LibcxxClassicFacet_nid_no_patch(&_ZNSt3__15ctypeIwE2idE_nid_postfix); }},
        {&_ZNSt3__17collateIwE2idE_nid_postfix, [] { return GuestLocale::LibcxxClassicFacet_nid_no_patch(&_ZNSt3__17collateIwE2idE_nid_postfix); }},
        {&_ZNSt3__17num_putIwNS_19ostreambuf_iteratorIwNS_11char_traitsIwEEEEE2idE_nid_postfix, LibcxxWideNumPutFacet_nid_no_patch},
    };
    auto imp = std::make_unique<LibcxxLocaleImp>(0, std::vector<LibcxxFacet*>{}, "C");
    for (const ClassicEntry& entry : entries) {
        const auto index = GuestLocale::LibcxxClassicFacetIndex_nid_no_patch(*entry.id);
        if (index >= imp->facets.size()) imp->facets.resize(index + 1);
        imp->facets[index] = entry.provider();
    }
    const auto codecvtIndex = GuestLocale::LibcxxClassicFacetIndex_nid_no_patch(
        _ZNSt3__17codecvtIcc11__mbstate_tE2idE_nid_postfix);
    if (codecvtIndex >= imp->facets.size()) imp->facets.resize(codecvtIndex + 1);
    imp->facets[codecvtIndex] = ClassicCharCodecvt();
    const auto utf32CodecvtIndex = GuestLocale::LibcxxClassicFacetIndex_nid_no_patch(
        _ZNSt3__17codecvtIDic11__mbstate_tE2idE_nid_postfix);
    if (utf32CodecvtIndex >= imp->facets.size()) imp->facets.resize(utf32CodecvtIndex + 1);
    imp->facets[utf32CodecvtIndex] = GuestLocale::LibcxxClassicUtf32Codecvt_nid_no_patch();
    return imp.release();
}

const LibcxxLocale& Classic() {
    static const LibcxxLocale classic {MakeClassic()};
    return classic;
}

constexpr int NameTooLong = 63;

std::mutex globalMutex;

LibcxxLocale& Global() {
    static LibcxxLocale global = [] {
        Acquire(Classic().imp);
        return Classic();
    }();
    return global;
}

LibcxxLocaleImp* AcquireGlobal() {
    const std::lock_guard lock(globalMutex);
    LibcxxLocaleImp* imp = Global().imp;
    Acquire(imp);
    return imp;
}

LibcxxLocaleImp* MakeNamed(const std::string& name) {
    if (!name.empty() && name != "C")
        _ZSt15_Xruntime_errorPKc_nid_postfix(("collate_byname<char>::collate_byname failed to construct for " + name).c_str());
    auto imp = std::make_unique<LibcxxLocaleImp>(0, Classic().imp->facets, name.empty() ? "" : "C");
    for (LibcxxFacet* facet : imp->facets)
        if (facet != nullptr) AddShared(facet);
    LibcxxFacet* const collate = GuestLocale::LibcxxNamedCollate_nid_no_patch();
    AddShared(collate);
    const auto index = GuestLocale::LibcxxClassicFacetIndex_nid_no_patch(_ZNSt3__17collateIcE2idE_nid_postfix);
    ReleaseShared(std::exchange(imp->facets[index], collate));
    return imp.release();
}

LibcxxLocaleImp* ImpOf(const LibcxxLocale* locale) {
    LibcxxLocale snapshot{};
    if (!GuestCopyIn_nid_no_patch(&snapshot, locale, sizeof(snapshot)) || snapshot.imp == nullptr) APS5_INVALID_ARG_EX;
    return snapshot.imp;
}

void StoreImp(LibcxxLocale* locale, LibcxxLocaleImp* imp) {
    const LibcxxLocale next{imp};
    if (!GuestCopyOut_nid_no_patch(locale, &next, sizeof(next))) APS5_INVALID_ARG_EX;
}

LibcxxFacet* FacetAt(const LibcxxLocale* locale, LibcxxLocaleId* id) {
    const LibcxxLocaleImp* imp = ImpOf(locale);
    const auto index = static_cast<std::size_t>(_ZNSt3__16locale2id5__getEv_nid_postfix(id));
    return index < imp->facets.size() ? imp->facets[index] : nullptr;
}

using NarrowChar = char (APS5_VABI*)(const LibcxxFacet*, char, char);
using FormatTime = void* (APS5_VABI*)(const LibcxxFacet*, void*, void*, char, const GuestTm*, char, char);
using Overflow = int (APS5_VABI*)(void*, int);

struct TimeOutputBuffer {
    const void* vtable;
    std::byte prefix[0x28];
    char* current;
    char* end;
};

static_assert(offsetof(TimeOutputBuffer, current) == 0x30);
static_assert(offsetof(TimeOutputBuffer, end) == 0x38);

template <typename T>
T Read(const T* address) {
    T value{};
    if (!GuestPtr<const T>(address).CopyIn(value)) APS5_INVALID_ARG_EX;
    return value;
}

template <typename TMethod>
TMethod Virtual(const void* vtable, std::size_t offset) {
    if (vtable == nullptr) APS5_INVALID_ARG_EX;
    const auto method = Read(reinterpret_cast<const TMethod*>(static_cast<const std::byte*>(vtable) + offset));
    if (method == nullptr) APS5_INVALID_ARG_EX;
    return method;
}

void* Emit(void* output, char value) {
    if (output == nullptr) return nullptr;
    auto* const buffer = static_cast<TimeOutputBuffer*>(output);
    auto* const current = Read(&buffer->current);
    if (current == Read(&buffer->end)) {
        const auto overflow = Virtual<Overflow>(Read(&buffer->vtable), 0x68);
        return overflow(buffer, static_cast<unsigned char>(value)) == -1 ? nullptr : output;
    }
    if (!GuestPtr<char>(current).CopyOut(value) || !GuestPtr<char*>(&buffer->current).CopyOut(current + 1))
        APS5_INVALID_ARG_EX;
    return output;
}

void* APS5_VABI FormatClassicTime(const LibcxxFacet*, void* output, void*, char, const GuestTm* time,
                                 char conversion, char modifier) {
    if (output == nullptr) return nullptr;
    const char format[]{'%', modifier == 0 ? conversion : modifier, modifier == 0 ? '\0' : conversion, '\0'};
    const auto formatted = GuestLocale::FormatTimeConversion(Read(time), format, conversion);
    for (char character : formatted) {
        output = Emit(output, character);
        if (output == nullptr) break;
    }
    return output;
}

LibcxxFacet* ClassicTimePut() {
    static const LibcException::TypeRecord type{
        _ZTINSt3__16locale5facetE_nid_postfix.vtable,
        "NSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEEE",
        &_ZTINSt3__16locale5facetE_nid_postfix,
    };
    struct Vtable {
        std::ptrdiff_t offset;
        const LibcException::TypeRecord* type;
        GuestLocale::LibcxxFacetVtable facet;
        FormatTime put;
    };
    static_assert(offsetof(Vtable, put) - offsetof(Vtable, facet) == 0x18);

    static const Vtable vtable{
        0, &type,
        {_ZNSt3__16locale5facetD2Ev_nid_postfix, _ZNSt3__16locale5facetD2Ev_nid_postfix,
         _ZNSt3__16locale5facet16__on_zero_sharedEv_nid_postfix},
        FormatClassicTime,
    };
    static LibcxxFacet facet{&vtable.facet, 0};
    return &facet;
}

}

extern "C" {

void APS5_VABI _ZNSt3__16localeC1Ev_nid_postfix(LibcxxLocale* self) {
    LibcxxLocaleImp* imp = AcquireGlobal();
    try {
        StoreImp(self, imp);
    } catch (...) {
        Release(imp);
        throw;
    }
}

void APS5_VABI _ZNSt3__16localeC1EPKc_nid_postfix(LibcxxLocale* self, const char* name) {
    if (self == nullptr) APS5_INVALID_ARG_EX;
    if (name == nullptr) _ZSt15_Xruntime_errorPKc_nid_postfix("locale constructed with null");
    std::string text;
    int error = 0;
    std::size_t maximum = 1024;
    do {
        error = CopyGuestString_nid_no_patch(name, maximum, text);
        maximum *= 2;
    } while (error == NameTooLong);
    if (error != 0) APS5_INVALID_ARG_EX;
    LibcxxLocaleImp* imp = MakeNamed(text);
    try {
        StoreImp(self, imp);
    } catch (...) {
        Release(imp);
        throw;
    }
}

void APS5_VABI _ZNSt3__16localeC1ERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEE_nid_postfix(LibcxxLocale* self, const void* name) {
    if (self == nullptr) APS5_INVALID_ARG_EX;
    const std::string text = ReadLibcxxString(name);
    if (text.find('\0') != std::string::npos) NotImplemented_nid_no_patch(__func__);
    LibcxxLocaleImp* imp = MakeNamed(text);
    try {
        StoreImp(self, imp);
    } catch (...) {
        Release(imp);
        throw;
    }
}

LibcxxLocale* APS5_VABI _ZNSt3__16locale6globalERKS0__nid_postfix(LibcxxLocale* result, const LibcxxLocale* locale) {
    if (result == nullptr) APS5_INVALID_ARG_EX;
    LibcxxLocaleImp* const imp = ImpOf(locale);
    Acquire(imp);
    {
        const std::lock_guard lock(globalMutex);
        try {
            StoreImp(result, Global().imp);
        } catch (...) {
            Release(imp);
            throw;
        }
        Global().imp = imp;
    }
    if (std::strcmp(imp->name, "*") != 0) setlocale_nid_postfix(0, imp->name);
    return result;
}

void APS5_VABI _ZNSt3__16localeC1ERKS0__nid_postfix(LibcxxLocale* self, const LibcxxLocale* other) {
    if (self == nullptr) APS5_INVALID_ARG_EX;
    LibcxxLocaleImp* imp = ImpOf(other);
    Acquire(imp);
    try {
        StoreImp(self, imp);
    } catch (...) {
        Release(imp);
        throw;
    }
}

void APS5_VABI _ZNSt3__16localeD1Ev_nid_postfix(LibcxxLocale* self) {
    Release(ImpOf(self));
}

const LibcxxLocale* APS5_VABI _ZNSt3__16localeaSERKS0__nid_postfix(LibcxxLocale* self, const LibcxxLocale* other) {
    LibcxxLocaleImp* previous = ImpOf(self);
    LibcxxLocaleImp* imp = ImpOf(other);
    Acquire(imp);
    try {
        StoreImp(self, imp);
    } catch (...) {
        Release(imp);
        throw;
    }
    Release(previous);
    return self;
}

void APS5_VABI _ZNSt3__16locale14__install_ctorERKS0_PNS0_5facetEl_nid_postfix(
    LibcxxLocale* self, const LibcxxLocale* other, LibcxxFacet* facet, std::int64_t id
) {
    if (self == nullptr) APS5_INVALID_ARG_EX;
    LibcxxLocaleImp* source = ImpOf(other);
    if (facet == nullptr) {
        Acquire(source);
        try {
            StoreImp(self, source);
        } catch (...) {
            Release(source);
            throw;
        }
        return;
    }
    if (!IsInstallableFacet(facet) || id < 0) APS5_INVALID_ARG_EX;
    const auto index = static_cast<std::size_t>(id);
    std::unique_ptr<LibcxxLocaleImp> imp;
    try {
        imp = std::make_unique<LibcxxLocaleImp>(0, source->facets, "*");
        imp->facets.resize(std::max(imp->facets.size(), index + 1));
    } catch (...) {
        AddShared(facet);
        ReleaseShared(facet);
        throw;
    }
    for (LibcxxFacet* installed : imp->facets)
        if (installed != nullptr) AddShared(installed);
    AddShared(facet);
    LibcxxFacet* replaced = std::exchange(imp->facets[index], facet);
    if (replaced != nullptr) ReleaseShared(replaced);
    LibcxxLocaleImp* built = imp.release();
    try {
        StoreImp(self, built);
    } catch (...) {
        Release(built);
        throw;
    }
}

const LibcxxLocale* APS5_VABI _ZNSt3__16locale7classicEv_nid_postfix() {
    return &Classic();
}

void* APS5_VABI _ZNKSt3__16locale4nameEv_nid_postfix(void* result, const LibcxxLocale* self) {
    WriteLibcxxString(result, ImpOf(self)->name);
    return result;
}

bool APS5_VABI _ZNKSt3__16localeeqERKS0__nid_postfix(const LibcxxLocale* self, const LibcxxLocale* other) {
    const LibcxxLocaleImp* left = ImpOf(self);
    const LibcxxLocaleImp* right = ImpOf(other);
    return left == right || (std::strcmp(left->name, "*") != 0 && std::strcmp(left->name, right->name) == 0);
}

bool APS5_VABI _ZNKSt3__16locale9has_facetERNS0_2idE_nid_postfix(const LibcxxLocale* self, LibcxxLocaleId* id) {
    return FacetAt(self, id) != nullptr;
}

LibcxxFacet* APS5_VABI _ZNKSt3__16locale9use_facetERNS0_2idE_nid_postfix(const LibcxxLocale* self, LibcxxLocaleId* id) {
    LibcxxFacet* facet = FacetAt(self, id);
    if (facet == nullptr) __cxa_bad_cast_nid_postfix();
    return facet;
}

void* APS5_VABI _ZNKSt3__18time_putIcNS_19ostreambuf_iteratorIcNS_11char_traitsIcEEEEE3putES4_RNS_8ios_baseEcPK2tmPKcSC__nid_postfix(
    const LibcxxFacet* self, void* output, void* stream, char fill, const GuestTm* time,
    const char* first, const char* last) {
    LibcxxLocale locale{};
    _ZNKSt3__18ios_base6getlocEv_nid_postfix(&locale, stream);
    const std::unique_ptr<LibcxxLocale, decltype(&_ZNSt3__16localeD1Ev_nid_postfix)> owned(
        &locale, _ZNSt3__16localeD1Ev_nid_postfix);
    const auto* const ctype = _ZNKSt3__16locale9use_facetERNS0_2idE_nid_postfix(owned.get(), &_ZNSt3__15ctypeIcE2idE_nid_postfix);
    const auto narrow = [ctype](char value) -> char {
        return Virtual<NarrowChar>(Read(&ctype->vtable), 0x48)(ctype, value, '\0');
    };

    auto cursor = reinterpret_cast<std::uintptr_t>(first);
    const auto end = reinterpret_cast<std::uintptr_t>(last);
    if (cursor > end) APS5_INVALID_ARG_EX;
    while (cursor < end) {
        const auto* literal = reinterpret_cast<const char*>(cursor++);
        if (narrow(Read(literal)) != '%' || cursor == end) {
            output = Emit(output, Read(literal));
            continue;
        }

        const auto* next = reinterpret_cast<const char*>(cursor++);
        char conversion = narrow(Read(next));
        char modifier = 0;
        if (conversion == 'E' || conversion == 'O') {
            if (cursor == end) {
                output = Emit(output, Read(literal));
                output = Emit(output, Read(next));
                break;
            }
            modifier = conversion;
            conversion = narrow(Read(reinterpret_cast<const char*>(cursor++)));
        }
        if (self == nullptr) APS5_INVALID_ARG_EX;
        output = Virtual<FormatTime>(Read(&self->vtable), 0x18)(self, output, stream, fill, time, conversion, modifier);
    }
    return output;
}

LibcxxFacet* LibcxxProvidedFacet_nid_no_patch(const LibcxxLocale* locale, LibcxxLocaleId* id) {
    LibcxxFacet* facet = FacetAt(locale, id);
    if (facet == nullptr) __cxa_bad_cast_nid_postfix();
    return facet;
}

}
