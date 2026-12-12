#include "prx/libSceIcu/libSceIcu.hpp"
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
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

constexpr std::int32_t ZeroError = 0;
constexpr std::int32_t IllegalArgument = 1;
constexpr std::int32_t BufferOverflow = 15;
constexpr std::int32_t StringNotTerminated = -124;

constexpr std::int32_t CalGregorian = 1;
constexpr std::int32_t FieldYear = 1;
constexpr std::int32_t FieldMonth = 2;
constexpr std::int32_t FieldDate = 5;
constexpr std::int32_t FieldHourOfDay = 11;
constexpr std::int32_t FieldMinute = 12;
constexpr std::int32_t FieldSecond = 13;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "ICU Calendar behavior check failed: %s\n", message);
    std::abort();
}

template<typename TAction>
void RequireFaultPreservingErrno(TAction&& action, const char* message) {
    errno = 73;
    bool threw = false;
    try {
        action();
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw && errno == 73, message);
}

void TestOpenSetGetCloneClose() {
    constexpr double TimestampMs = 1718461845000.0;
    std::int32_t status = ZeroError;
    UCalendar* utc = ucal_open_nid_postfix(u"UTC", 3, "en_US", CalGregorian, &status);
    Require(status <= 0 && utc != nullptr, "ucal_open UTC failed");

    status = ZeroError;
    ucal_setMillis_nid_postfix(utc, TimestampMs, &status);
    Require(status == ZeroError, "ucal_setMillis UTC failed");

    status = ZeroError;
    Require(ucal_get_nid_postfix(utc, FieldYear, &status) == 2024 && status == ZeroError, "year mismatch");
    Require(ucal_get_nid_postfix(utc, FieldMonth, &status) == 5 && status == ZeroError, "month mismatch");
    Require(ucal_get_nid_postfix(utc, FieldDate, &status) == 15 && status == ZeroError, "date mismatch");
    Require(ucal_get_nid_postfix(utc, FieldHourOfDay, &status) == 14 && status == ZeroError, "hour mismatch");
    Require(ucal_get_nid_postfix(utc, FieldMinute, &status) == 30 && status == ZeroError, "minute mismatch");
    Require(ucal_get_nid_postfix(utc, FieldSecond, &status) == 45 && status == ZeroError, "second mismatch");

    status = ZeroError;
    UCalendar* cloned = ucal_clone_nid_postfix(utc, &status);
    Require(status == ZeroError && cloned != nullptr && cloned != utc, "ucal_clone failed");

    status = ZeroError;
    ucal_setMillis_nid_postfix(utc, 0.0, &status);
    Require(status == ZeroError, "ucal_setMillis epoch failed");
    Require(ucal_get_nid_postfix(utc, FieldYear, &status) == 1970 && status == ZeroError, "original year mismatch");
    Require(ucal_get_nid_postfix(cloned, FieldYear, &status) == 2024 && status == ZeroError, "cloned year mutated");

    status = ZeroError;
    UCalendar* plusNine = ucal_open_nid_postfix(u"GMT+09:00", -1, "ja_JP", CalGregorian, &status);
    Require(status <= 0 && plusNine != nullptr, "ucal_open GMT+09:00 failed");
    status = ZeroError;
    ucal_setMillis_nid_postfix(plusNine, TimestampMs, &status);
    Require(status == ZeroError, "ucal_setMillis GMT+09:00 failed");
    Require(ucal_get_nid_postfix(plusNine, FieldHourOfDay, &status) == 23 && status == ZeroError, "GMT+09:00 hour mismatch");

    status = ZeroError;
    ucal_setGregorianChange_nid_postfix(utc, 0.0, &status);
    Require(status <= 0, "ucal_setGregorianChange failed");

    const std::int32_t lenient = ucal_getAttribute_nid_postfix(utc, 0);
    Require(lenient == 0 || lenient == 1, "ucal_getAttribute lenient out of range");
    const std::int32_t firstDay = ucal_getAttribute_nid_postfix(utc, 1);
    Require(firstDay >= 1 && firstDay <= 7, "ucal_getAttribute firstDay out of range");
    Require(ucal_getAttribute_nid_postfix(utc, -1) == -1, "ucal_getAttribute invalid attr");

    for (std::int32_t day = 1; day <= 7; ++day) {
        status = ZeroError;
        const std::int32_t dowType = ucal_getDayOfWeekType_nid_postfix(utc, day, &status);
        Require(status == ZeroError && dowType >= 0 && dowType <= 3, "ucal_getDayOfWeekType valid day failed");
    }
    status = ZeroError;
    (void)ucal_getDayOfWeekType_nid_postfix(utc, 0, &status);
    Require(status == IllegalArgument, "ucal_getDayOfWeekType invalid day should fail");

    ucal_close_nid_postfix(plusNine);
    ucal_close_nid_postfix(cloned);
    ucal_close_nid_postfix(utc);

    RequireFaultPreservingErrno([&] { ucal_close_nid_postfix(utc); }, "double ucal_close should fault");
}

void TestTimeZoneQueriesAndEnumerations() {
    std::int32_t status = ZeroError;
    const std::int32_t defaultLen = ucal_getDefaultTimeZone_nid_postfix(nullptr, 0, &status);
    Require(defaultLen > 0 && status == BufferOverflow, "default tz preflight failed");

    std::u16string defaultBuf(static_cast<std::size_t>(defaultLen) + 1, u'\0');
    status = ZeroError;
    const std::int32_t copiedLen = ucal_getDefaultTimeZone_nid_postfix(
        defaultBuf.data(), static_cast<std::int32_t>(defaultBuf.size()), &status);
    Require(status == ZeroError && copiedLen == defaultLen && defaultBuf[static_cast<std::size_t>(copiedLen)] == u'\0',
            "default tz copy failed");

    if (defaultLen > 1) {
        std::array<char16_t, 2> tiny{u'z', u'w'};
        status = ZeroError;
        const std::int32_t overflowLen = ucal_getDefaultTimeZone_nid_postfix(tiny.data(), 1, &status);
        Require(status == BufferOverflow && overflowLen == defaultLen && tiny[0] == u'z' && tiny[1] == u'w',
                "default tz overflow failed");
    }

    char16_t canonBuf[32]{};
    std::int8_t isSystem = -1;
    status = ZeroError;
    const std::int32_t canonLen = ucal_getCanonicalTimeZoneID_nid_postfix(u"GMT+09:00", 9, canonBuf, 32, &isSystem, &status);
    Require(status == ZeroError && canonLen > 0 && isSystem == 0, "canonical custom tz failed");
    Require(std::u16string_view(canonBuf, static_cast<std::size_t>(canonLen)) == u"GMT+09:00",
            "canonical custom tz value mismatch");

    status = ZeroError;
    const std::int32_t exactCap = canonLen;
    std::u16string exactBuf(static_cast<std::size_t>(exactCap), u'x');
    const std::int32_t exactLen = ucal_getCanonicalTimeZoneID_nid_postfix(u"GMT+09:00", 9, exactBuf.data(), exactCap,
                                                                         nullptr, &status);
    Require(status == StringNotTerminated && exactLen == canonLen, "canonical tz exact cap warning mismatch");

    status = ZeroError;
    UCalendar* cal = ucal_open_nid_postfix(u"GMT+09:00", 9, "en_US", CalGregorian, &status);
    Require(status <= 0 && cal != nullptr, "ucal_open for display name failed");
    char16_t dispBuf[64]{};
    status = ZeroError;
    const std::int32_t dispLen = ucal_getTimeZoneDisplayName_nid_postfix(cal, 0, "en_US", dispBuf, 64, &status);
    Require(status <= 0 && dispLen >= 0, "ucal_getTimeZoneDisplayName failed");
    status = ZeroError;
    const std::int32_t dispPreflight = ucal_getTimeZoneDisplayName_nid_postfix(cal, 0, "en_US", nullptr, 0, &status);
    Require((dispLen > 0 ? status == BufferOverflow : status == StringNotTerminated) && dispPreflight == dispLen,
            "ucal_getTimeZoneDisplayName preflight failed");
    ucal_close_nid_postfix(cal);

    status = ZeroError;
    UEnumeration* zones = ucal_openTimeZones_nid_postfix(&status);
    if (zones) {
        std::int32_t countStatus = ZeroError;
        const std::int32_t count = uenum_count_nid_postfix(zones, &countStatus);
        Require(countStatus == ZeroError && count >= 0, "uenum_count on openTimeZones failed");
        uenum_close_nid_postfix(zones);
    }

    status = ZeroError;
    const std::int32_t rawOffset = 0;
    UEnumeration* filtered = ucal_openTimeZoneIDEnumeration_nid_postfix(0, nullptr, &rawOffset, &status);
    if (filtered) {
        std::int32_t countStatus = ZeroError;
        const std::int32_t count = uenum_count_nid_postfix(filtered, &countStatus);
        Require(countStatus == ZeroError && count >= 0, "uenum_count on openTimeZoneIDEnumeration failed");
        uenum_close_nid_postfix(filtered);
    }

    status = ZeroError;
    UEnumeration* keywords = ucal_getKeywordValuesForLocale_nid_postfix("calendar", "en_US", 1, &status);
    if (keywords) {
        std::int32_t nextStatus = ZeroError;
        std::int32_t len = 0;
        (void)uenum_next_nid_postfix(keywords, &len, &nextStatus);
        uenum_close_nid_postfix(keywords);
    }
}

void TestGuestPointerSafety() {
    const std::size_t pageSize =
#ifdef _WIN32
        4096;
#else
        static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
#endif
    void* roPage = nullptr;
#ifdef _WIN32
    roPage = VirtualAlloc(nullptr, pageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(roPage != nullptr, "VirtualAlloc failed");
#else
    roPage = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roPage != MAP_FAILED, "mmap failed");
#endif
    const std::int32_t zero = 0;
    std::memcpy(roPage, &zero, sizeof(zero));
#ifdef _WIN32
    DWORD oldProtect = 0;
    Require(VirtualProtect(roPage, pageSize, PAGE_READONLY, &oldProtect) != 0, "VirtualProtect failed");
#else
    Require(mprotect(roPage, pageSize, PROT_READ) == 0, "mprotect failed");
#endif
    auto* roStatus = static_cast<std::int32_t*>(roPage);
    auto* roU16 = static_cast<char16_t*>(roPage);
    auto* badStatus = reinterpret_cast<std::int32_t*>(std::uintptr_t{0x10});
    auto* badStr = reinterpret_cast<const char*>(std::uintptr_t{0x10});
    auto* badU16 = reinterpret_cast<const char16_t*>(std::uintptr_t{0x10});

    std::int32_t status = ZeroError;
    UCalendar* cal = ucal_open_nid_postfix(u"UTC", 3, "en_US", CalGregorian, &status);
    Require(status <= 0 && cal != nullptr, "open cal for guest pointer test failed");

    RequireFaultPreservingErrno([&] { ucal_open_nid_postfix(badU16, 3, "en_US", CalGregorian, &status); }, "bad zoneId");
    RequireFaultPreservingErrno([&] { ucal_open_nid_postfix(u"UTC", 3, badStr, CalGregorian, &status); }, "bad locale");
    RequireFaultPreservingErrno([&] { ucal_open_nid_postfix(u"UTC", 3, "en_US", CalGregorian, badStatus); }, "bad status");
    RequireFaultPreservingErrno([&] { ucal_get_nid_postfix(cal, FieldYear, badStatus); }, "ucal_get bad status");
    RequireFaultPreservingErrno([&] { ucal_getDefaultTimeZone_nid_postfix(roU16, 16, &status); }, "default tz ro buffer");
    RequireFaultPreservingErrno([&] { ucal_getDefaultTimeZone_nid_postfix(nullptr, 0, roStatus); }, "default tz ro status");
    RequireFaultPreservingErrno([&] { ucal_getCanonicalTimeZoneID_nid_postfix(badU16, 3, roU16, 16, nullptr, &status); },
                                "canonical tz bad id");
    RequireFaultPreservingErrno([&] { ucal_getTimeZoneDisplayName_nid_postfix(cal, 0, badStr, nullptr, 0, &status); },
                                "tz display name bad locale");
    RequireFaultPreservingErrno([&] { ucal_getKeywordValuesForLocale_nid_postfix(badStr, "en_US", 0, &status); },
                                "keyword bad key");
    RequireFaultPreservingErrno([&] { ucal_openTimeZoneIDEnumeration_nid_postfix(0, badStr, nullptr, &status); },
                                "tz enum bad region");
    RequireFaultPreservingErrno([&] { ucal_openTimeZoneIDEnumeration_nid_postfix(0, nullptr, badStatus, &status); },
                                "tz enum bad offset");

    ucal_close_nid_postfix(cal);
#ifdef _WIN32
    VirtualFree(roPage, 0, MEM_RELEASE);
#else
    munmap(roPage, pageSize);
#endif
}

}

int main() {
    TestOpenSetGetCloneClose();
    TestTimeZoneQueriesAndEnumerations();
    TestGuestPointerSafety();
    return 0;
}
