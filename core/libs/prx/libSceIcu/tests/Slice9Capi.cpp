#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libSceIcu/tests/RecoveredSignatureChecks.hpp"
#include "ucmndata.h"
#include "udataswp.h"
#include "unicode/udata.h"
#include "uresdata.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using IcuRecoveredTest::Require;
using IcuRecoveredTest::RequireThrows;

constexpr std::int32_t ZeroError = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t InvalidFormat = 3;
constexpr std::int32_t FileAccessError = 4;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t DecimalStyle = 1;

std::vector<char> LoadResource(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    Require(file.is_open(), "failed to open icu resource file");
    const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    Require(!raw.empty() && raw.size() <= INT32_MAX, "invalid resource size");
    auto status = U_ZERO_ERROR;
    const auto length = static_cast<std::int32_t>(raw.size());
    auto* swapper = udata_openSwapperForInputData(raw.data(), length, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, &status);
    Require(swapper && U_SUCCESS(status), "failed to open udata swapper");
    std::vector<char> data(raw.size());
    const auto written = ures_swap(swapper, raw.data(), length, data.data(), &status);
    udata_closeSwapper(swapper);
    Require(written > 0 && written <= length && U_SUCCESS(status), "ures_swap failed");
    return data;
}

void RegisterCommonData(const std::string& icu4jMain) {
    const std::string core = icu4jMain + "/core/src/main/resources/com/ibm/icu/impl/data/icudata";
    const std::string curr = icu4jMain + "/currdata/src/main/resources/com/ibm/icu/impl/data/icudata/curr";
    static const auto currEn = LoadResource(curr + "/en.res");
    static const auto currPool = LoadResource(curr + "/pool.res");
    static const auto currRoot = LoadResource(curr + "/root.res");
    static const auto currSupplemental = LoadResource(curr + "/supplementalData.res");
    static const auto dayPeriods = LoadResource(core + "/dayPeriods.res");
    static const auto en = LoadResource(core + "/en.res");
    static const auto enUs = LoadResource(core + "/en_US.res");
    static const auto icustd = LoadResource(core + "/icustd.res");
    static const auto keyTypeData = LoadResource(core + "/keyTypeData.res");
    static const auto langInfo = LoadResource(core + "/langInfo.res");
    static const auto metaZones = LoadResource(core + "/metaZones.res");
    static const auto metadata = LoadResource(core + "/metadata.res");
    static const auto numberingSystems = LoadResource(core + "/numberingSystems.res");
    static const auto pluralRanges = LoadResource(core + "/pluralRanges.res");
    static const auto plurals = LoadResource(core + "/plurals.res");
    static const auto pool = LoadResource(core + "/pool.res");
    static const auto root = LoadResource(core + "/root.res");
    static const auto supplementalData = LoadResource(core + "/supplementalData.res");
    static const auto timezoneTypes = LoadResource(core + "/timezoneTypes.res");
    static const auto zoneinfo64 = LoadResource(core + "/zoneinfo64.res");
    struct Entry { const char* name; const void* data; };
    struct Package { DataHeader header; std::uint32_t count; std::uint32_t reserved; Entry entries[20]; };
    static const Package data{
        {{sizeof(DataHeader), 0xda, 0x27},
         {sizeof(UDataInfo), 0, U_IS_BIG_ENDIAN, U_CHARSET_FAMILY, U_SIZEOF_UCHAR, 0,
          {'T', 'o', 'C', 'P'}, {1, 0, 0, 0}, {}}},
        20,
        0,
        {
            {U_ICUDATA_NAME "/curr/en.res", currEn.data()},
            {U_ICUDATA_NAME "/curr/pool.res", currPool.data()},
            {U_ICUDATA_NAME "/curr/root.res", currRoot.data()},
            {U_ICUDATA_NAME "/curr/supplementalData.res", currSupplemental.data()},
            {U_ICUDATA_NAME "/dayPeriods.res", dayPeriods.data()},
            {U_ICUDATA_NAME "/en.res", en.data()},
            {U_ICUDATA_NAME "/en_US.res", enUs.data()},
            {U_ICUDATA_NAME "/icustd.res", icustd.data()},
            {U_ICUDATA_NAME "/keyTypeData.res", keyTypeData.data()},
            {U_ICUDATA_NAME "/langInfo.res", langInfo.data()},
            {U_ICUDATA_NAME "/metaZones.res", metaZones.data()},
            {U_ICUDATA_NAME "/metadata.res", metadata.data()},
            {U_ICUDATA_NAME "/numberingSystems.res", numberingSystems.data()},
            {U_ICUDATA_NAME "/pluralRanges.res", pluralRanges.data()},
            {U_ICUDATA_NAME "/plurals.res", plurals.data()},
            {U_ICUDATA_NAME "/pool.res", pool.data()},
            {U_ICUDATA_NAME "/root.res", root.data()},
            {U_ICUDATA_NAME "/supplementalData.res", supplementalData.data()},
            {U_ICUDATA_NAME "/timezoneTypes.res", timezoneTypes.data()},
            {U_ICUDATA_NAME "/zoneinfo64.res", zoneinfo64.data()}
        }};
    std::int32_t status = ZeroError;
    udata_setCommonData_nid_postfix(&data, &status);
    Require(status == ZeroError, "udata_setCommonData failed");
}

struct ProtectedPage {
    void* address = nullptr;
    std::size_t size = 0;

    explicit ProtectedPage(bool readOnly) {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        address = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE,
                               readOnly ? PAGE_READONLY : PAGE_NOACCESS);
#else
        size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        address = mmap(nullptr, size, readOnly ? PROT_READ : PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (address == MAP_FAILED) address = nullptr;
#endif
        Require(address != nullptr, "page allocation failed");
    }

    ~ProtectedPage() {
        if (!address) return;
#ifdef _WIN32
        VirtualFree(address, 0, MEM_RELEASE);
#else
        munmap(address, size);
#endif
    }
};

void TestDateIntervalAndFormattedValue(void* unmapped, void* readOnly) {
    errno = 42;
    std::int32_t status = ZeroError;
    UDateIntervalFormat* fmt = udtitvfmt_open_nid_postfix("en_US", u"yMMMd", -1, u"UTC", -1, &status);
    Require(errno == 42, "udtitvfmt_open modified errno");
    Require(fmt != nullptr && status <= 0, "udtitvfmt_open failed");

    status = ZeroError;
    UFormattedDateInterval* result = udtitvfmt_openResult_nid_postfix(&status);
    Require(result != nullptr && status == ZeroError, "udtitvfmt_openResult failed");

    status = ZeroError;
    udtitvfmt_formatToResult_nid_postfix(fmt, 0.0, 86400000.0, result, &status);
    Require(status <= 0, "udtitvfmt_formatToResult failed");

    status = ZeroError;
    const UFormattedValue* value = udtitvfmt_resultAsValue_nid_postfix(result, &status);
    Require(value != nullptr && status == ZeroError, "udtitvfmt_resultAsValue failed");

    status = ZeroError;
    std::int32_t length = -1;
    const char16_t* text = ufmtval_getString_nid_postfix(value, &length, &status);
    Require(text != nullptr && length > 0 && status == ZeroError, "ufmtval_getString failed");
    Require(text[length] == 0, "ufmtval_getString not NUL-terminated");

    status = ZeroError;
    const char16_t* textNoLen = ufmtval_getString_nid_postfix(value, nullptr, &status);
    Require(textNoLen == text && status == ZeroError, "ufmtval_getString with null length failed");

    status = ZeroError;
    RequireThrows([&] { ufmtval_getString_nid_postfix(value, static_cast<std::int32_t*>(readOnly), &status); });
    Require(ufmtval_getString_nid_postfix(reinterpret_cast<const UFormattedValue*>(readOnly), &length, &status) == nullptr &&
            status == InvalidFormat, "ufmtval_getString non-magic handle should return InvalidFormat");
    status = ZeroError;
    RequireThrows([&] { ufmtval_getString_nid_postfix(reinterpret_cast<const UFormattedValue*>(unmapped), &length, &status); });
    std::array<std::uint32_t, 8> forgedValue{};
    forgedValue[0] = 0x55465600;
    RequireThrows([&] { ufmtval_getString_nid_postfix(reinterpret_cast<const UFormattedValue*>(forgedValue.data()), &length, &status); });

    status = ZeroError;
    UConstrainedFieldPosition* cfpos = ucfpos_open_nid_postfix(&status);
    Require(cfpos != nullptr && status == ZeroError, "ucfpos_open failed");
    std::int32_t positionCount = 0;
    while (ufmtval_nextPosition_nid_postfix(value, cfpos, &status) != 0) {
        Require(status == ZeroError, "ufmtval_nextPosition status failed");
        std::int32_t start = -1;
        std::int32_t limit = -1;
        ucfpos_getIndexes_nid_postfix(cfpos, &start, &limit, &status);
        Require(status == ZeroError && start >= 0 && limit >= start && limit <= length, "invalid field indexes");
        ++positionCount;
        Require(positionCount < 64, "field position iteration did not terminate");
    }
    Require(status == ZeroError && positionCount > 0, "ufmtval_nextPosition yielded no positions");
    ucfpos_close_nid_postfix(cfpos);

    status = ZeroError;
    Require(ufmtval_nextPosition_nid_postfix(reinterpret_cast<const UFormattedValue*>(readOnly),
                                             reinterpret_cast<UConstrainedFieldPosition*>(readOnly), &status) == 0 &&
            status == InvalidFormat, "ufmtval_nextPosition non-magic handle should return InvalidFormat");
    status = ZeroError;
    RequireThrows([&] {
        ufmtval_nextPosition_nid_postfix(reinterpret_cast<const UFormattedValue*>(unmapped),
                                         reinterpret_cast<UConstrainedFieldPosition*>(unmapped), &status);
    });
    RequireThrows([&] {
        ufmtval_nextPosition_nid_postfix(reinterpret_cast<const UFormattedValue*>(forgedValue.data()),
                                         reinterpret_cast<UConstrainedFieldPosition*>(readOnly), &status);
    });

    status = ZeroError;
    udtitvfmt_formatCalendarToResult_nid_postfix(fmt, nullptr, nullptr, result, &status);
    Require(status == IllegalArgument, "formatCalendarToResult null calendars should set IllegalArgument");

    status = ZeroError;
    RequireThrows([&] {
        udtitvfmt_formatCalendarToResult_nid_postfix(fmt, reinterpret_cast<UCalendar*>(readOnly),
                                                     reinterpret_cast<UCalendar*>(readOnly), result, &status);
    });

    RequireThrows([&] { udtitvfmt_open_nid_postfix(static_cast<const char*>(unmapped), u"yMMMd", -1, nullptr, 0, &status); });
    RequireThrows([&] { udtitvfmt_open_nid_postfix("en_US", static_cast<const char16_t*>(unmapped), 5, nullptr, 0, &status); });
    RequireThrows([&] { udtitvfmt_close_nid_postfix(reinterpret_cast<UDateIntervalFormat*>(readOnly)); });
    RequireThrows([&] { udtitvfmt_closeResult_nid_postfix(reinterpret_cast<UFormattedDateInterval*>(readOnly)); });

    udtitvfmt_closeResult_nid_postfix(result);
    udtitvfmt_close_nid_postfix(fmt);

    status = ZeroError;
    UListFormatter* listFmt = ulistfmt_openForType_nid_postfix("en", 0, 0, &status);
    Require(listFmt != nullptr && status <= 0, "ulistfmt_openForType failed");
    status = ZeroError;
    UFormattedList* listResult = ulistfmt_openResult_nid_postfix(&status);
    Require(listResult != nullptr && status == ZeroError, "ulistfmt_openResult failed");
    const char16_t* items[2] = {u"A", u"B"};
    const std::int32_t itemLengths[2] = {1, 1};
    status = ZeroError;
    ulistfmt_formatStringsToResult_nid_postfix(listFmt, items, itemLengths, 2, listResult, &status);
    Require(status <= 0, "ulistfmt_formatStringsToResult failed");
    status = ZeroError;
    const UFormattedValue* listValue = ulistfmt_resultAsValue_nid_postfix(listResult, &status);
    Require(listValue != nullptr && status == ZeroError, "ulistfmt_resultAsValue failed");
    status = ZeroError;
    std::int32_t listLen = -1;
    const char16_t* listText = ufmtval_getString_nid_postfix(listValue, &listLen, &status);
    Require(listText != nullptr && listLen > 0 && status == ZeroError, "ufmtval_getString on list value failed");
    status = ZeroError;
    UConstrainedFieldPosition* listCfpos = ucfpos_open_nid_postfix(&status);
    Require(listCfpos != nullptr && status == ZeroError, "ucfpos_open for list value failed");
    std::int32_t listPosCount = 0;
    while (ufmtval_nextPosition_nid_postfix(listValue, listCfpos, &status) != 0) {
        Require(status == ZeroError, "ufmtval_nextPosition on list value failed");
        ++listPosCount;
        Require(listPosCount < 64, "list field position iteration did not terminate");
    }
    Require(status == ZeroError && listPosCount > 0, "ufmtval_nextPosition on list value yielded no positions");
    ucfpos_close_nid_postfix(listCfpos);
    ulistfmt_closeResult_nid_postfix(listResult);
    ulistfmt_close_nid_postfix(listFmt);
    Require(errno == 42, "DateIntervalFormat/FormattedValue modified errno");
}

void TestDateTimePatternGenerator(void* unmapped, void* readOnly) {
    errno = 55;
    std::int32_t status = ZeroError;
    UDateTimePatternGenerator* dtpg = udatpg_open_nid_postfix("en_US", &status);
    Require(dtpg != nullptr && status <= 0, "udatpg_open failed");

    status = ZeroError;
    const std::int32_t needed = udatpg_getBestPattern_nid_postfix(dtpg, u"yMMMd", -1, nullptr, 0, &status);
    Require(needed > 0 && status == BufferOverflow, "udatpg_getBestPattern preflight failed");

    std::array<char16_t, 4> smallPattern{u'X', u'Y', u'Z', u'W'};
    status = ZeroError;
    const std::int32_t overflowLen = udatpg_getBestPattern_nid_postfix(
        dtpg, u"yMMMd", -1, smallPattern.data(), 2, &status);
    Require(overflowLen == needed && status == BufferOverflow, "udatpg_getBestPattern overflow failed");
    Require(smallPattern[0] == u'X' && smallPattern[1] == u'Y', "udatpg_getBestPattern modified buffer on overflow");

    std::vector<char16_t> largePattern(70000, 0);
    status = ZeroError;
    const std::int32_t largeWritten = udatpg_getBestPattern_nid_postfix(
        dtpg, u"yMMMd", -1, largePattern.data(), static_cast<std::int32_t>(largePattern.size()), &status);
    Require(largeWritten == needed && status == ZeroError && largePattern[static_cast<std::size_t>(largeWritten)] == 0,
            "udatpg_getBestPattern with large capacity failed");

    std::array<char16_t, 64> pattern{};
    status = ZeroError;
    const std::int32_t written = udatpg_getBestPattern_nid_postfix(dtpg, u"yMMMd", -1, pattern.data(), static_cast<std::int32_t>(pattern.size()), &status);
    Require(written == needed && status == ZeroError && pattern[static_cast<std::size_t>(written)] == 0, "udatpg_getBestPattern failed");

    std::array<char16_t, 64> patternOpt{};
    status = ZeroError;
    const std::int32_t writtenOpt = udatpg_getBestPatternWithOptions_nid_postfix(
        dtpg, u"jmm", -1, UDATPG_MATCH_ALL_FIELDS_LENGTH, patternOpt.data(), static_cast<std::int32_t>(patternOpt.size()), &status);
    Require(writtenOpt > 0 && status == ZeroError, "udatpg_getBestPatternWithOptions failed");

    std::array<char16_t, 64> skeleton{};
    status = ZeroError;
    const std::int32_t skelLen = udatpg_getSkeleton_nid_postfix(
        dtpg, u"yyyy-MM-dd HH:mm", -1, skeleton.data(), static_cast<std::int32_t>(skeleton.size()), &status);
    Require(skelLen > 0 && status == ZeroError, "udatpg_getSkeleton failed");

    std::array<char16_t, 64> skeletonNullDtpg{};
    status = ZeroError;
    const std::int32_t skelNullLen = udatpg_getSkeleton_nid_postfix(
        nullptr, u"yyyy-MM-dd HH:mm", -1, skeletonNullDtpg.data(), static_cast<std::int32_t>(skeletonNullDtpg.size()), &status);
    Require(skelNullLen == skelLen && status == ZeroError, "udatpg_getSkeleton with null dtpg failed");

    std::array<char16_t, 64> fieldName{};
    status = ZeroError;
    const std::int32_t fieldLen = udatpg_getFieldDisplayName_nid_postfix(
        dtpg, 1, 0, fieldName.data(), static_cast<std::int32_t>(fieldName.size()), &status);
    Require(fieldLen > 0 && status <= 0, "udatpg_getFieldDisplayName failed");

    status = ZeroError;
    const std::int32_t fieldNullPreflight = udatpg_getFieldDisplayName_nid_postfix(dtpg, 1, 0, nullptr, 0, &status);
    Require(fieldNullPreflight == fieldLen && status == ZeroError,
            "udatpg_getFieldDisplayName null preflight should preserve ZeroError");

    status = ZeroError;
    const std::int32_t fieldNonNullZeroCap = udatpg_getFieldDisplayName_nid_postfix(
        dtpg, 1, 0, static_cast<char16_t*>(readOnly), 0, &status);
    Require(fieldNonNullZeroCap == fieldLen && status == BufferOverflow,
            "udatpg_getFieldDisplayName non-null zero capacity should report BufferOverflow");

    status = ZeroError;
    Require(udatpg_getFieldDisplayName_nid_postfix(dtpg, -1, 0, fieldName.data(), 64, &status) == -1 && status == IllegalArgument,
            "udatpg_getFieldDisplayName negative field should fail");
    status = ZeroError;
    Require(udatpg_getFieldDisplayName_nid_postfix(dtpg, 100, 0, fieldName.data(), 64, &status) == -1 && status == IllegalArgument,
            "udatpg_getFieldDisplayName OOB field should fail");
    status = ZeroError;
    Require(udatpg_getFieldDisplayName_nid_postfix(dtpg, 1, -1, fieldName.data(), 64, &status) == -1 && status == IllegalArgument,
            "udatpg_getFieldDisplayName negative width should fail");
    status = ZeroError;
    Require(udatpg_getFieldDisplayName_nid_postfix(dtpg, 1, 3, fieldName.data(), 64, &status) == -1 && status == IllegalArgument,
            "udatpg_getFieldDisplayName OOB width should fail");

    status = ZeroError;
    RequireThrows([&] { udatpg_open_nid_postfix(static_cast<const char*>(unmapped), &status); });
    RequireThrows([&] { udatpg_getBestPattern_nid_postfix(dtpg, u"yMMMd", -1, static_cast<char16_t*>(readOnly), 16, &status); });
    RequireThrows([&] { udatpg_getSkeleton_nid_postfix(reinterpret_cast<UDateTimePatternGenerator*>(readOnly), u"y", -1, skeleton.data(), 16, &status); });
    RequireThrows([&] { udatpg_close_nid_postfix(reinterpret_cast<UDateTimePatternGenerator*>(readOnly)); });

    udatpg_close_nid_postfix(dtpg);
    Require(errno == 55, "DateTimePatternGenerator modified errno");
}

void TestPluralRulesSelectWithFormat(void* readOnly) {
    errno = 66;
    std::int32_t status = ZeroError;
    UPluralRules* rules = uplrules_openForType_nid_postfix("en", 0, &status);
    Require(rules != nullptr && status <= 0, "uplrules_openForType failed");

    status = ZeroError;
    UNumberFormat* fmt = unum_open_nid_postfix(DecimalStyle, nullptr, 0, "en", nullptr, &status);
    Require(fmt != nullptr && status <= 0, "unum_open failed");

    status = ZeroError;
    const std::int32_t needed = uplrules_selectWithFormat_nid_postfix(rules, 1.0, fmt, nullptr, 0, &status);
    Require(needed > 0 && status == BufferOverflow, "uplrules_selectWithFormat preflight failed");

    std::array<char16_t, 4> smallKeyword{u'A', u'B', u'C', u'D'};
    status = ZeroError;
    const std::int32_t overflowLen = uplrules_selectWithFormat_nid_postfix(
        rules, 1.0, fmt, smallKeyword.data(), 1, &status);
    Require(overflowLen == needed && status == BufferOverflow, "uplrules_selectWithFormat overflow failed");
    Require(smallKeyword[0] == u'A', "uplrules_selectWithFormat modified buffer on overflow");

    std::array<char16_t, 32> keyword{};
    status = ZeroError;
    const std::int32_t written = uplrules_selectWithFormat_nid_postfix(
        rules, 1.0, fmt, keyword.data(), static_cast<std::int32_t>(keyword.size()), &status);
    Require(written == needed && status == ZeroError && keyword[static_cast<std::size_t>(written)] == 0,
            "uplrules_selectWithFormat failed");

    status = ZeroError;
    RequireThrows([&] {
        uplrules_selectWithFormat_nid_postfix(rules, 1.0, fmt, static_cast<char16_t*>(readOnly), 8, &status);
    });
    RequireThrows([&] {
        uplrules_selectWithFormat_nid_postfix(reinterpret_cast<const UPluralRules*>(readOnly), 1.0, fmt,
                                              keyword.data(), static_cast<std::int32_t>(keyword.size()), &status);
    });
    RequireThrows([&] {
        uplrules_selectWithFormat_nid_postfix(rules, 1.0, reinterpret_cast<const UNumberFormat*>(readOnly),
                                              keyword.data(), static_cast<std::int32_t>(keyword.size()), &status);
    });

    unum_close_nid_postfix(fmt);
    uplrules_close_nid_postfix(rules);
    Require(errno == 66, "PluralRules selectWithFormat modified errno");
}

void TestLocaleTestHelpersAndNormalization(void* unmapped, void* readOnly) {
    errno = 77;
    std::int32_t count = -1;
    const char* const* locales = ulocimp_getKnownCanonicalizedLocaleForTest_nid_postfix(&count);
    Require(locales != nullptr && count > 0 && locales[0] != nullptr,
            "ulocimp_getKnownCanonicalizedLocaleForTest failed");
    RequireThrows([&] { ulocimp_getKnownCanonicalizedLocaleForTest_nid_postfix(nullptr); });
    RequireThrows([&] { ulocimp_getKnownCanonicalizedLocaleForTest_nid_postfix(static_cast<std::int32_t*>(readOnly)); });

    Require(ulocimp_isCanonicalizedLocaleForTest_nid_postfix("en_US"), "en_US should be canonicalized");
    Require(!ulocimp_isCanonicalizedLocaleForTest_nid_postfix("iw"), "iw should not be canonicalized");
    RequireThrows([&] { ulocimp_isCanonicalizedLocaleForTest_nid_postfix(static_cast<const char*>(unmapped)); });

    std::int32_t status = ZeroError;
    const Icu::Normalizer2* nfc = unorm2_getInstance_nid_postfix(nullptr, "nfc", 0, &status);
    Require(nfc != nullptr && status == ZeroError, "unorm2_getInstance nfc failed");

    status = ZeroError;
    RequireThrows([&] { unorm2_getInstance_nid_postfix("missing_pkg", "missing_name", 0, &status); });
    RequireThrows([&] { unorm2_getInstance_nid_postfix(nullptr, "custom", 0, &status); });

    status = ZeroError;
    RequireThrows([&] { unorm2_getInstance_nid_postfix(static_cast<const char*>(unmapped), "nfc", 0, &status); });
    RequireThrows([&] { uenum_openFromStringEnumeration_nid_postfix(); });
    Require(errno == 77, "LocaleTestHelpers/Normalization modified errno");
}

}

int main(int argc, char** argv) {
    Require(argc > 1, "missing icudata directory argument");
    RegisterCommonData(argv[1]);
    ProtectedPage unmapped(false);
    ProtectedPage readOnly(true);
    TestLocaleTestHelpersAndNormalization(unmapped.address, readOnly.address);
    TestDateTimePatternGenerator(unmapped.address, readOnly.address);
    TestPluralRulesSelectWithFormat(readOnly.address);
    TestDateIntervalAndFormattedValue(unmapped.address, readOnly.address);
    return 0;
}
