#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "ucol_swp.h"
#include "udataswp.h"
#include "unicode/utypes.h"
#include "uresdata.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr std::size_t HeaderSize = 32;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t BufferOverflow = 15;

void* APS5_VABI TestAlloc_nid_no_patch(std::size_t size) { return std::malloc(size); }
void APS5_VABI TestFree_nid_no_patch(void* pointer) { std::free(pointer); }
void* APS5_VABI TestCalloc_nid_no_patch(std::size_t count, std::size_t size) { return std::calloc(count, size); }
void* APS5_VABI TestRealloc_nid_no_patch(void* pointer, std::size_t size) { return std::realloc(pointer, size); }
void* APS5_VABI TestAlign_nid_no_patch(std::size_t, std::size_t) { throw std::runtime_error("unexpected aligned_alloc"); }
void* APS5_VABI TestRealign_nid_no_patch(void*, std::size_t, std::size_t) { throw std::runtime_error("unexpected realign"); }
int APS5_VABI TestPosixAlign_nid_no_patch(void**, std::size_t, std::size_t) { throw std::runtime_error("unexpected posix_memalign"); }

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("icu collator behavior: " + message);
}

template <class Fn>
void RequireFaultPreservingErrno(Fn&& fn, const std::string& message) {
    errno = 73;
    bool threw = false;
    try {
        fn();
    } catch (const std::runtime_error& ex) {
        threw = std::string_view(ex.what()).find("faults on") != std::string_view::npos;
    }
    Require(threw && errno == 73, message);
}

void Put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void Put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

std::vector<std::uint8_t> ReadFileBytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    Require(in.is_open(), "failed to open " + path.string());
    const auto size = in.tellg();
    Require(size > 0, "empty file " + path.string());
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    Require(static_cast<bool>(in.read(reinterpret_cast<char*>(data.data()), size)), "failed to read " + path.string());
    return data;
}

std::vector<std::uint8_t> SwapDataToNative(const std::vector<std::uint8_t>& input, bool isCollationBinary) {
    std::vector<std::uint8_t> output(input.size());
    UErrorCode status = U_ZERO_ERROR;
    UDataSwapper* ds = udata_openSwapperForInputData(
        input.data(), static_cast<std::int32_t>(input.size()), U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
    Require(U_SUCCESS(status) && ds != nullptr, "udata_openSwapperForInputData failed: " + std::to_string(status));
    const std::int32_t swapped = isCollationBinary
        ? ucol_swap(ds, input.data(), static_cast<std::int32_t>(input.size()), output.data(), &status)
        : ures_swap(ds, input.data(), static_cast<std::int32_t>(input.size()), output.data(), &status);
    udata_closeSwapper(ds);
    Require(U_SUCCESS(status) && swapped > 0, "swap failed with status " + std::to_string(status));
    output.resize(static_cast<std::size_t>(swapped));
    return output;
}

struct ArchiveEntry {
    std::string name;
    std::vector<std::uint8_t> data;
};

std::vector<std::uint8_t> BuildCommonData(std::vector<ArchiveEntry> entries) {
    std::sort(entries.begin(), entries.end(),
              [](const ArchiveEntry& a, const ArchiveEntry& b) { return a.name < b.name; });
    const std::size_t count = entries.size();
    const std::size_t tocOffset = HeaderSize;
    std::size_t namesCursor = tocOffset + 4 + count * 8;
    std::vector<std::size_t> nameOffsets(count);
    for (std::size_t i = 0; i < count; ++i) {
        nameOffsets[i] = namesCursor;
        namesCursor += entries[i].name.size() + 1;
    }
    std::size_t dataCursor = (namesCursor + 15) / 16 * 16;
    std::vector<std::size_t> dataOffsets(count);
    for (std::size_t i = 0; i < count; ++i) {
        dataOffsets[i] = dataCursor;
        dataCursor += (entries[i].data.size() + 15) / 16 * 16;
    }
    std::vector<std::uint8_t> image(dataCursor, 0);
    Put16(image, 0, HeaderSize);
    image[2] = 0xda;
    image[3] = 0x27;
    Put16(image, 4, 20);
    image[8] = U_IS_BIG_ENDIAN;
    image[9] = U_CHARSET_FAMILY;
    image[10] = U_SIZEOF_UCHAR;
    std::memcpy(image.data() + 12, "CmnD", 4);
    image[16] = 1;
    Put32(image, tocOffset, static_cast<std::uint32_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        Put32(image, tocOffset + 4 + i * 8, static_cast<std::uint32_t>(nameOffsets[i] - tocOffset));
        Put32(image, tocOffset + 8 + i * 8, static_cast<std::uint32_t>(dataOffsets[i] - tocOffset));
        std::memcpy(image.data() + nameOffsets[i], entries[i].name.data(), entries[i].name.size());
        std::memcpy(image.data() + dataOffsets[i], entries[i].data.data(), entries[i].data.size());
    }
    return image;
}

std::vector<std::string> CollectEnumeration(UEnumeration* en) {
    std::vector<std::string> result;
    std::int32_t status = 0;
    const std::int32_t count = uenum_count_nid_postfix(en, &status);
    Require(status == 0 && count >= 0, "uenum_count failed");
    for (;;) {
        std::int32_t len = 0;
        const char* item = uenum_next_nid_postfix(en, &len, &status);
        Require(status == 0, "uenum_next failed");
        if (!item) break;
        result.emplace_back(item, static_cast<std::size_t>(len));
    }
    Require(static_cast<std::int32_t>(result.size()) == count, "enumeration count mismatch");
    return result;
}

struct ReentrantIterContext {
    const UCollator* collator = nullptr;
    const char16_t* text = nullptr;
    std::int32_t length = 0;
    std::int32_t index = 0;
    std::int32_t observedStrength = UCOL_DEFAULT;
    std::int32_t observedAttr = UCOL_DEFAULT;
    std::int32_t callbackHits = 0;
    bool attemptMutate = false;
};

std::int32_t APS5_VABI ReentrantGetIndex(UCharIterator* iter, UCharIteratorOrigin origin) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    if (origin == UITER_START) return 0;
    if (origin == UITER_CURRENT) return ctx->index;
    return ctx->length;
}

std::int32_t APS5_VABI ReentrantMove(UCharIterator* iter, std::int32_t delta, UCharIteratorOrigin origin) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    std::int32_t pos = 0;
    if (origin == UITER_CURRENT) pos = ctx->index;
    else if (origin == UITER_LIMIT || origin == UITER_LENGTH) pos = ctx->length;
    pos += delta;
    if (pos < 0) pos = 0;
    if (pos > ctx->length) pos = ctx->length;
    ctx->index = pos;
    iter->index = pos;
    return pos;
}

std::int8_t APS5_VABI ReentrantHasNext(UCharIterator* iter) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    return ctx->index < ctx->length ? 1 : 0;
}

std::int8_t APS5_VABI ReentrantHasPrevious(UCharIterator* iter) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    return ctx->index > 0 ? 1 : 0;
}

std::int32_t APS5_VABI ReentrantCurrent(UCharIterator* iter) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    return ctx->index < ctx->length ? static_cast<std::int32_t>(ctx->text[ctx->index]) : -1;
}

std::int32_t APS5_VABI ReentrantNext(UCharIterator* iter) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    ++ctx->callbackHits;
    if (ctx->collator) {
        ctx->observedStrength = ucol_getStrength_nid_postfix(ctx->collator);
        std::int32_t attrStatus = 0;
        ctx->observedAttr = ucol_getAttribute_nid_postfix(ctx->collator, UCOL_STRENGTH, &attrStatus);
        if (ctx->attemptMutate) {
            ucol_setStrength_nid_postfix(const_cast<UCollator*>(ctx->collator), UCOL_PRIMARY);
        }
    }
    if (ctx->index >= ctx->length) return -1;
    const std::int32_t unit = static_cast<std::int32_t>(ctx->text[ctx->index++]);
    iter->index = ctx->index;
    return unit;
}

std::int32_t APS5_VABI ReentrantPrevious(UCharIterator* iter) {
    auto* ctx = static_cast<ReentrantIterContext*>(const_cast<void*>(iter->context));
    if (ctx->index <= 0) return -1;
    const std::int32_t unit = static_cast<std::int32_t>(ctx->text[--ctx->index]);
    iter->index = ctx->index;
    return unit;
}

UCharIterator MakeReentrantIterator(ReentrantIterContext* ctx) {
    UCharIterator iter{};
    iter.context = ctx;
    iter.length = ctx->length;
    iter.start = 0;
    iter.index = ctx->index;
    iter.limit = ctx->length;
    iter.getIndex = ReentrantGetIndex;
    iter.move = ReentrantMove;
    iter.hasNext = ReentrantHasNext;
    iter.hasPrevious = ReentrantHasPrevious;
    iter.current = ReentrantCurrent;
    iter.next = ReentrantNext;
    iter.previous = ReentrantPrevious;
    return iter;
}

void RunOpenStrengthAttributesAndCompare() {
    std::int32_t status = 0;
    UCollator* en = ucol_open_nid_postfix("en", &status);
    Require(en != nullptr && status <= 0, "ucol_open(en) failed with status " + std::to_string(status));

    status = 0;
    UCollator* sv = ucol_open_nid_postfix("sv", &status);
    Require(sv != nullptr && status <= 0, "ucol_open(sv) failed with status " + std::to_string(status));

    status = 0;
    UCollator* dePhone = ucol_open_nid_postfix("de@collation=phonebook", &status);
    Require(dePhone != nullptr && status <= 0, "ucol_open(de@collation=phonebook) failed");

    status = 0;
    UCollator* root = ucol_open_nid_postfix("", &status);
    Require(root != nullptr && status <= 0, "ucol_open(root) failed");

    status = 0;
    UCollator* defColl = ucol_open_nid_postfix(nullptr, &status);
    Require(defColl != nullptr && status <= 0, "ucol_open(nullptr) failed");
    ucol_close_nid_postfix(defColl);
    ucol_close_nid_postfix(root);

    Require(ucol_getStrength_nid_postfix(en) == UCOL_TERTIARY, "default strength should be tertiary");
    Require(ucol_getStrength_nid_postfix(nullptr) == UCOL_DEFAULT, "null strength should be UCOL_DEFAULT");
    ucol_setStrength_nid_postfix(nullptr, UCOL_PRIMARY);

    Require(ucol_strcoll_nid_postfix(en, u"a", -1, u"A", -1) < 0, "tertiary: a < A");
    Require(ucol_strcoll_nid_postfix(en, u"a", 1, u"a", 1) == 0, "a == a");
    Require(ucol_strcoll_nid_postfix(en, nullptr, 0, u"", 0) == 0, "empty == empty");

    ucol_setStrength_nid_postfix(en, UCOL_PRIMARY);
    Require(ucol_getStrength_nid_postfix(en) == UCOL_PRIMARY, "strength should be primary");
    Require(ucol_strcoll_nid_postfix(en, u"a", -1, u"A", -1) == 0, "primary: a == A");
    Require(ucol_strcoll_nid_postfix(en, u"a", -1, u"\u00e1", -1) == 0, "primary: a == a-acute");

    ucol_setStrength_nid_postfix(en, UCOL_SECONDARY);
    Require(ucol_strcoll_nid_postfix(en, u"a", -1, u"A", -1) == 0, "secondary: a == A");
    Require(ucol_strcoll_nid_postfix(en, u"a", -1, u"\u00e1", -1) < 0, "secondary: a < a-acute");

    status = 0;
    ucol_setAttribute_nid_postfix(en, UCOL_STRENGTH, UCOL_TERTIARY, &status);
    Require(status == 0, "setAttribute strength failed");
    Require(ucol_getAttribute_nid_postfix(en, UCOL_STRENGTH, &status) == UCOL_TERTIARY && status == 0,
            "getAttribute strength mismatch");

    status = 0;
    ucol_setAttribute_nid_postfix(en, UCOL_CASE_FIRST, UCOL_UPPER_FIRST, &status);
    Require(status == 0, "setAttribute case_first failed");
    Require(ucol_getAttribute_nid_postfix(en, UCOL_CASE_FIRST, &status) == UCOL_UPPER_FIRST && status == 0,
            "getAttribute case_first mismatch");
    Require(ucol_strcoll_nid_postfix(en, u"A", -1, u"a", -1) < 0, "upper-first: A < a");

    status = 0;
    ucol_setAttribute_nid_postfix(en, UCOL_NUMERIC_COLLATION, UCOL_ON, &status);
    Require(status == 0, "setAttribute numeric failed");
    Require(ucol_strcoll_nid_postfix(en, u"item2", -1, u"item10", -1) < 0, "numeric: item2 < item10");
    ucol_setAttribute_nid_postfix(en, UCOL_NUMERIC_COLLATION, UCOL_OFF, &status);
    Require(status == 0, "setAttribute numeric off failed");
    Require(ucol_strcoll_nid_postfix(en, u"item2", -1, u"item10", -1) > 0, "non-numeric: item2 > item10");

    status = 0;
    ucol_setAttribute_nid_postfix(en, UCOL_STRENGTH, static_cast<UColAttributeValue>(9999), &status);
    Require(status == IllegalArgument, "invalid attribute value should set U_ILLEGAL_ARGUMENT_ERROR");
    status = 0;
    Require(ucol_getAttribute_nid_postfix(en, 9999, &status) == UCOL_DEFAULT && status == IllegalArgument,
            "invalid attribute id should set U_ILLEGAL_ARGUMENT_ERROR");
    const auto priorStrength = ucol_getStrength_nid_postfix(en);
    ucol_setStrength_nid_postfix(en, static_cast<UColAttributeValue>(9999));
    Require(ucol_getStrength_nid_postfix(en) == priorStrength,
            "out-of-range ucol_setStrength should leave strength unchanged");

    Require(ucol_strcoll_nid_postfix(en, u"\u00f6", -1, u"z", -1) < 0, "en: o-umlaut < z");
    Require(ucol_strcoll_nid_postfix(sv, u"z", -1, u"\u00f6", -1) < 0, "sv: z < o-umlaut");

    status = 0;
    Require(ucol_strcollUTF8_nid_postfix(en, "\xC3\xB6", -1, "z", -1, &status) < 0 && status == 0,
            "en utf8: o-umlaut < z");
    Require(ucol_strcollUTF8_nid_postfix(sv, "z", 1, "\xC3\xB6", 2, &status) < 0 && status == 0,
            "sv utf8: z < o-umlaut");
    Require(ucol_strcollUTF8_nid_postfix(en, nullptr, 0, "", 0, &status) == 0 && status == 0,
            "utf8 empty == empty");
    Require(ucol_strcollUTF8_nid_postfix(en, nullptr, 1, "a", 1, &status) == 0 && status == IllegalArgument,
            "utf8 null with positive length should fail");
    status = 0;
    Require(ucol_strcollUTF8_nid_postfix(en, "a", -2, "b", 1, &status) == 0 && status == IllegalArgument,
            "utf8 length < -1 should fail");

    UCharIterator leftIter{};
    UCharIterator rightIter{};
    const char16_t svZ[] = u"z";
    const char16_t svO[] = u"\u00f6";
    uiter_setString_nid_postfix(&leftIter, svZ, 1);
    uiter_setString_nid_postfix(&rightIter, svO, 1);
    status = 0;
    Require(ucol_strcollIter_nid_postfix(sv, &leftIter, &rightIter, &status) < 0 && status == 0,
            "sv utf16 iter: z < o-umlaut");

    UCharIterator utf8Left{};
    UCharIterator utf8Right{};
    uiter_setUTF8_nid_postfix(&utf8Left, "\xC3\xB6", 2);
    uiter_setUTF8_nid_postfix(&utf8Right, "z", 1);
    status = 0;
    Require(ucol_strcollIter_nid_postfix(en, &utf8Left, &utf8Right, &status) < 0 && status == 0,
            "en utf8 iter: o-umlaut < z");

    UCharIterator sameIter{};
    const char16_t singleA[] = u"a";
    uiter_setString_nid_postfix(&sameIter, singleA, 1);
    status = 0;
    Require(ucol_strcollIter_nid_postfix(en, &sameIter, &sameIter, &status) == 0 && status == 0,
            "same iterator should compare equal");
    Require(sameIter.index == 0, "same iterator should not advance");

    ReentrantIterContext reentrantLeftCtx{en, u"alpha", 5, 0, UCOL_DEFAULT, UCOL_DEFAULT, 0, false};
    ReentrantIterContext reentrantRightCtx{en, u"beta", 4, 0, UCOL_DEFAULT, UCOL_DEFAULT, 0, false};
    UCharIterator reentrantLeft = MakeReentrantIterator(&reentrantLeftCtx);
    UCharIterator reentrantRight = MakeReentrantIterator(&reentrantRightCtx);
    status = 0;
    Require(ucol_strcollIter_nid_postfix(en, &reentrantLeft, &reentrantRight, &status) < 0 && status == 0,
            "reentrant read-only iterator comparison should succeed");
    Require(reentrantLeftCtx.callbackHits > 0 && reentrantLeftCtx.observedStrength == UCOL_TERTIARY &&
                reentrantLeftCtx.observedAttr == UCOL_TERTIARY,
            "reentrant callback should observe collator strength without deadlocking");

    ReentrantIterContext mutateLeftCtx{en, u"alpha", 5, 0, UCOL_DEFAULT, UCOL_DEFAULT, 0, true};
    ReentrantIterContext mutateRightCtx{en, u"beta", 4, 0, UCOL_DEFAULT, UCOL_DEFAULT, 0, false};
    UCharIterator mutateLeft = MakeReentrantIterator(&mutateLeftCtx);
    UCharIterator mutateRight = MakeReentrantIterator(&mutateRightCtx);
    status = 0;
    RequireFaultPreservingErrno([&] { ucol_strcollIter_nid_postfix(en, &mutateLeft, &mutateRight, &status); },
                                "reentrant mutation during strcollIter should fault");

    UCharIterator badCallbackLeft = MakeReentrantIterator(&reentrantLeftCtx);
    int nonExecTarget = 0;
    badCallbackLeft.next = reinterpret_cast<UCharIterator::NextFn>(&nonExecTarget);
    UCharIterator validRight{};
    uiter_setString_nid_postfix(&validRight, singleA, 1);
    status = 0;
    RequireFaultPreservingErrno([&] { ucol_strcollIter_nid_postfix(en, &badCallbackLeft, &validRight, &status); },
                                "non-executable iterator callback should fault");

    ucol_close_nid_postfix(dePhone);
    ucol_close_nid_postfix(sv);
    ucol_close_nid_postfix(en);

    RequireFaultPreservingErrno([&] { ucol_close_nid_postfix(en); }, "double close should fault");
}

void RunRulesReorderSetsKeywordsAndAvailability() {
    std::int32_t status = 0;
    UCollator* sv = ucol_open_nid_postfix("sv", &status);
    Require(sv != nullptr && status <= 0, "ucol_open(sv) failed");

    status = 0;
    UCollator* dePhone = ucol_open_nid_postfix("de@collation=phonebook", &status);
    Require(dePhone != nullptr && status <= 0, "ucol_open(de@collation=phonebook) failed");

    std::int32_t rulesLen = -1;
    const char16_t* rules = ucol_getRules_nid_postfix(sv, &rulesLen);
    Require(rules != nullptr && rulesLen >= 0, "ucol_getRules failed");

    status = 0;
    const std::int32_t reorderCount = ucol_getReorderCodes_nid_postfix(sv, nullptr, 0, &status);
    Require(status == 0 && reorderCount == 0, "default reorder codes should be empty");
    std::array<std::int32_t, 4> reorderBuf{};
    status = 0;
    Require(ucol_getReorderCodes_nid_postfix(sv, reorderBuf.data(), -1, &status) == 0 && status == IllegalArgument,
            "negative destCapacity should fail");
    status = 0;
    Require(ucol_getReorderCodes_nid_postfix(sv, nullptr, 4, &status) == 0 && status == IllegalArgument,
            "null dest with positive capacity should fail");

    status = 0;
    USet* tailored = ucol_getTailoredSet_nid_postfix(sv, &status);
    Require(tailored != nullptr && status == 0, "ucol_getTailoredSet failed");
    Require(uset_getItemCount_nid_postfix(tailored) > 0, "sv tailored set should be non-empty");
    Require(uset_contains_nid_postfix(tailored, 0x00f6) != 0, "sv tailored set should contain o-umlaut");
    uset_close_nid_postfix(tailored);

    USet* contractions = uset_openEmpty_nid_postfix();
    USet* expansions = uset_openEmpty_nid_postfix();
    Require(contractions != nullptr && expansions != nullptr, "uset_openEmpty failed");
    status = 0;
    ucol_getContractionsAndExpansions_nid_postfix(dePhone, contractions, expansions, 0, &status);
    Require(status == 0, "ucol_getContractionsAndExpansions failed");
    Require(uset_getItemCount_nid_postfix(expansions) > 0, "de@collation=phonebook should have expansions");
    status = 0;
    ucol_getContractionsAndExpansions_nid_postfix(dePhone, nullptr, nullptr, 0, &status);
    Require(status == 0, "ucol_getContractionsAndExpansions with null sets should succeed");
    uset_close_nid_postfix(expansions);
    uset_close_nid_postfix(contractions);

    status = 0;
    UEnumeration* allValues = ucol_getKeywordValues_nid_postfix("collation", &status);
    Require(allValues != nullptr && status == 0, "ucol_getKeywordValues failed");
    const auto values = CollectEnumeration(allValues);
    uenum_close_nid_postfix(allValues);
    Require(std::find(values.begin(), values.end(), "standard") != values.end(),
            "collation keyword values should contain standard");

    status = 0;
    UEnumeration* deValues = ucol_getKeywordValuesForLocale_nid_postfix("collation", "de", 1, &status);
    Require(deValues != nullptr && status == 0, "ucol_getKeywordValuesForLocale failed");
    const auto deList = CollectEnumeration(deValues);
    uenum_close_nid_postfix(deValues);
    Require(!deList.empty(), "de collation keyword values should be non-empty");
    Require(std::find(deList.begin(), deList.end(), "phonebook") != deList.end(),
            "de collation keyword values should contain phonebook");

    const std::int32_t availCount = ucol_countAvailable_nid_postfix();
    Require(availCount > 0, "ucol_countAvailable should be positive");
    Require(ucol_getAvailable_nid_postfix(0) != nullptr, "ucol_getAvailable(0) should be non-null");
    Require(ucol_getAvailable_nid_postfix(availCount) == nullptr, "ucol_getAvailable(count) should be null");
    RequireFaultPreservingErrno([&] { ucol_getAvailable_nid_postfix(-1); },
                                "ucol_getAvailable(-1) should fault");

    auto* badPtr = reinterpret_cast<void*>(std::uintptr_t{0x10});
    status = 0;
    RequireFaultPreservingErrno([&] { ucol_open_nid_postfix(static_cast<const char*>(badPtr), &status); },
                                "ucol_open with bad locale should fault");
    RequireFaultPreservingErrno([&] { ucol_strcoll_nid_postfix(sv, static_cast<const char16_t*>(badPtr), 1, u"a", 1); },
                                "ucol_strcoll with bad source should fault");
    RequireFaultPreservingErrno([&] { ucol_strcollUTF8_nid_postfix(sv, static_cast<const char*>(badPtr), 1, "a", 1, &status); },
                                "ucol_strcollUTF8 with bad source should fault");
    RequireFaultPreservingErrno([&] { ucol_getRules_nid_postfix(sv, static_cast<std::int32_t*>(badPtr)); },
                                "ucol_getRules with bad length should fault");
    RequireFaultPreservingErrno([&] { ucol_getKeywordValuesForLocale_nid_postfix("collation", static_cast<const char*>(badPtr), 1, &status); },
                                "ucol_getKeywordValuesForLocale with bad locale should fault");
    RequireFaultPreservingErrno([&] { ucol_getContractionsAndExpansions_nid_postfix(sv, static_cast<USet*>(badPtr), nullptr, 0, &status); },
                                "ucol_getContractionsAndExpansions with unmapped set should fault");

    alignas(16) std::array<std::int32_t, 32> forgedSet{};
    forgedSet[0] = 0x55534554;
    RequireFaultPreservingErrno([&] {
        ucol_getContractionsAndExpansions_nid_postfix(sv, reinterpret_cast<USet*>(forgedSet.data()), nullptr, 0, &status);
    }, "ucol_getContractionsAndExpansions with forged magic set should fault");

    RequireFaultPreservingErrno([&] {
        ucol_getContractionsAndExpansions_nid_postfix(sv, contractions, nullptr, 0, &status);
    }, "ucol_getContractionsAndExpansions with closed set should fault");

    RequireFaultPreservingErrno([&] {
        ucol_strcoll_nid_postfix(sv, static_cast<const char16_t*>(badPtr), std::numeric_limits<std::int32_t>::max(), u"a", 1);
    }, "ucol_strcoll with bad source and INT32_MAX length should fault without bad_alloc");
    RequireFaultPreservingErrno([&] {
        ucol_strcollUTF8_nid_postfix(sv, static_cast<const char*>(badPtr), std::numeric_limits<std::int32_t>::max(), "a", 1, &status);
    }, "ucol_strcollUTF8 with bad source and INT32_MAX length should fault without bad_alloc");

    USet* sharedSet = uset_openEmpty_nid_postfix();
    Require(sharedSet != nullptr, "uset_openEmpty for sharedSet failed");
    status = 0;
    ucol_getContractionsAndExpansions_nid_postfix(dePhone, sharedSet, sharedSet, 0, &status);
    Require(status == 0 && uset_getItemCount_nid_postfix(sharedSet) > 0,
            "ucol_getContractionsAndExpansions with aliased set should succeed");
    uset_close_nid_postfix(sharedSet);

    ucol_close_nid_postfix(dePhone);
    ucol_close_nid_postfix(sv);
}

void RunConcurrencyRegressions() {
    std::int32_t status = 0;
    UCollator* collA = ucol_open_nid_postfix("en", &status);
    Require(collA != nullptr && status <= 0, "ucol_open(en) for concurrency test failed");
    status = 0;
    UCollator* collB = ucol_open_nid_postfix("sv", &status);
    Require(collB != nullptr && status <= 0, "ucol_open(sv) for concurrency test failed");
    status = 0;
    UCollator* dePhone = ucol_open_nid_postfix("de@collation=phonebook", &status);
    Require(dePhone != nullptr && status <= 0, "ucol_open(de@collation=phonebook) for concurrency test failed");

    struct CycleIterContext {
        UCollator* otherCollator = nullptr;
        UColAttributeValue newStrength = UCOL_PRIMARY;
        std::atomic<int>* barrier = nullptr;
        const char16_t* text = nullptr;
        std::int32_t length = 0;
        std::int32_t index = 0;
        bool synced = false;
    };
    const auto cycleNext = [](UCharIterator* iter) APS5_VABI -> std::int32_t {
        auto* ctx = static_cast<CycleIterContext*>(const_cast<void*>(iter->context));
        if (!ctx->synced && ctx->barrier) {
            ctx->synced = true;
            ctx->barrier->fetch_add(1, std::memory_order_acq_rel);
            while (ctx->barrier->load(std::memory_order_acquire) < 2) {
                std::this_thread::yield();
            }
            ucol_setStrength_nid_postfix(ctx->otherCollator, ctx->newStrength);
            (void)ucol_getStrength_nid_postfix(ctx->otherCollator);
        }
        if (ctx->index >= ctx->length) return -1;
        const std::int32_t ch = static_cast<std::int32_t>(ctx->text[ctx->index++]);
        iter->index = ctx->index;
        return ch;
    };
    const auto makeCycleIter = [&](CycleIterContext* ctx) {
        UCharIterator iter{};
        iter.context = ctx;
        iter.length = ctx->length;
        iter.limit = ctx->length;
        iter.getIndex = [](UCharIterator* it, UCharIteratorOrigin origin) APS5_VABI -> std::int32_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            if (origin == UITER_START) return 0;
            if (origin == UITER_CURRENT) return c->index;
            return c->length;
        };
        iter.move = [](UCharIterator* it, std::int32_t delta, UCharIteratorOrigin origin) APS5_VABI -> std::int32_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            std::int32_t pos = 0;
            if (origin == UITER_CURRENT) pos = c->index;
            else if (origin == UITER_LIMIT || origin == UITER_LENGTH) pos = c->length;
            pos = std::clamp(pos + delta, 0, c->length);
            c->index = pos;
            it->index = pos;
            return pos;
        };
        iter.hasNext = [](UCharIterator* it) APS5_VABI -> std::int8_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            return c->index < c->length ? 1 : 0;
        };
        iter.hasPrevious = [](UCharIterator* it) APS5_VABI -> std::int8_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            return c->index > 0 ? 1 : 0;
        };
        iter.current = [](UCharIterator* it) APS5_VABI -> std::int32_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            return c->index < c->length ? static_cast<std::int32_t>(c->text[c->index]) : -1;
        };
        iter.next = cycleNext;
        iter.previous = [](UCharIterator* it) APS5_VABI -> std::int32_t {
            auto* c = static_cast<CycleIterContext*>(const_cast<void*>(it->context));
            if (c->index <= 0) return -1;
            const std::int32_t ch = static_cast<std::int32_t>(c->text[--c->index]);
            it->index = c->index;
            return ch;
        };
        return iter;
    };

    for (int round = 0; round < 16; ++round) {
        std::atomic<int> barrier{0};
        std::atomic<bool> failed{false};
        const auto targetStrengthA = (round & 1) ? UCOL_PRIMARY : UCOL_TERTIARY;
        const auto targetStrengthB = (round & 1) ? UCOL_SECONDARY : UCOL_TERTIARY;
        std::thread workerA([&] {
            CycleIterContext leftCtx{collB, targetStrengthB, &barrier, u"alpha", 5, 0, false};
            CycleIterContext rightCtx{nullptr, UCOL_TERTIARY, nullptr, u"beta", 4, 0, true};
            UCharIterator left = makeCycleIter(&leftCtx);
            UCharIterator right = makeCycleIter(&rightCtx);
            std::int32_t st = 0;
            if (ucol_strcollIter_nid_postfix(collA, &left, &right, &st) >= 0 || st != 0 || !leftCtx.synced) {
                failed.store(true, std::memory_order_relaxed);
            }
        });
        std::thread workerB([&] {
            CycleIterContext leftCtx{collA, targetStrengthA, &barrier, u"alpha", 5, 0, false};
            CycleIterContext rightCtx{nullptr, UCOL_TERTIARY, nullptr, u"beta", 4, 0, true};
            UCharIterator left = makeCycleIter(&leftCtx);
            UCharIterator right = makeCycleIter(&rightCtx);
            std::int32_t st = 0;
            if (ucol_strcollIter_nid_postfix(collB, &left, &right, &st) >= 0 || st != 0 || !leftCtx.synced) {
                failed.store(true, std::memory_order_relaxed);
            }
        });
        workerA.join();
        workerB.join();
        Require(!failed.load(std::memory_order_relaxed),
                "synchronized cross-collator strcollIter lock-cycle regression failed");
    }

    for (int i = 0; i < 40; ++i) {
        USet* contractions = uset_openEmpty_nid_postfix();
        USet* expansions = uset_openEmpty_nid_postfix();
        Require(contractions != nullptr && expansions != nullptr, "uset_openEmpty in stress loop failed");
        std::atomic<bool> go{false};
        std::thread closer([&] {
            while (!go.load(std::memory_order_acquire)) {}
            uset_close_nid_postfix(contractions);
            uset_close_nid_postfix(expansions);
        });
        go.store(true, std::memory_order_release);
        bool faulted = false;
        std::string faultMessage;
        std::int32_t st = 0;
        try {
            ucol_getContractionsAndExpansions_nid_postfix(dePhone, contractions, expansions, 0, &st);
        } catch (const std::runtime_error& ex) {
            faulted = true;
            faultMessage = ex.what();
        }
        closer.join();
        if (faulted) {
            Require(faultMessage.find("faults on") != std::string::npos,
                    "unexpected exception during concurrent set close: " + faultMessage);
        } else {
            Require(st == 0, "ucol_getContractionsAndExpansions failed during concurrent close");
        }
    }

    ucol_close_nid_postfix(dePhone);
    ucol_close_nid_postfix(collB);
    ucol_close_nid_postfix(collA);
}

} // namespace

int main(int argc, char** argv) {
    Require(argc == 2, "expected path to ICU coll data directory");
    std::array<void*, 10> api{
        reinterpret_cast<void*>(TestAlloc_nid_no_patch), reinterpret_cast<void*>(TestFree_nid_no_patch),
        reinterpret_cast<void*>(TestCalloc_nid_no_patch), reinterpret_cast<void*>(TestRealloc_nid_no_patch),
        reinterpret_cast<void*>(TestAlign_nid_no_patch), reinterpret_cast<void*>(TestRealign_nid_no_patch),
        reinterpret_cast<void*>(TestPosixAlign_nid_no_patch)};
    ApplicationHeapRegister_nid_no_patch(api.data());
    const std::filesystem::path collDir(argv[1]);
    std::vector<ArchiveEntry> entries;
    entries.push_back({std::string(U_ICUDATA_NAME) + "/coll/ucadata.icu",
                       SwapDataToNative(ReadFileBytes(collDir / "ucadata.icu"), true)});
    for (const char* file : {"root.res", "en.res", "de.res", "sv.res", "es.res", "res_index.res"}) {
        entries.push_back({std::string(U_ICUDATA_NAME) + "/coll/" + file,
                           SwapDataToNative(ReadFileBytes(collDir / file), false)});
    }
    static std::vector<std::uint8_t> storage;
    storage = BuildCommonData(std::move(entries));
    std::int32_t status = 0;
    udata_setCommonData_nid_postfix(storage.data(), &status);
    Require(status == 0, "udata_setCommonData failed with status " + std::to_string(status));

    RunOpenStrengthAttributesAndCompare();
    RunRulesReorderSetsKeywordsAndAvailability();
    RunConcurrencyRegressions();
    return 0;
}
