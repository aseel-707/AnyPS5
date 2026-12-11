#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libc/include/GuestTime.hpp"
#include "prx/libc/include/General.hpp"

#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace {

constexpr std::size_t MaxInputLength = 65536;
constexpr std::size_t MaxFormatLength = 4096;

struct MonthName {
    std::string_view abbrev;
    std::string_view full;
    int index;
};

constexpr MonthName Months[] = {
    {"jan", "january", 0},
    {"feb", "february", 1},
    {"mar", "march", 2},
    {"apr", "april", 3},
    {"may", "may", 4},
    {"jun", "june", 5},
    {"jul", "july", 6},
    {"aug", "august", 7},
    {"sep", "september", 8},
    {"oct", "october", 9},
    {"nov", "november", 10},
    {"dec", "december", 11},
};

struct WeekdayName {
    std::string_view abbrev;
    std::string_view full;
    int index;
};

constexpr WeekdayName Weekdays[] = {
    {"sun", "sunday", 0},
    {"mon", "monday", 1},
    {"tue", "tuesday", 2},
    {"wed", "wednesday", 3},
    {"thu", "thursday", 4},
    {"fri", "friday", 5},
    {"sat", "saturday", 6},
};

bool MatchesCaseInsensitive(const char*& buf, std::string_view target) {
    const char* p = buf;
    for (char c : target) {
        if (*p == '\0' || std::tolower(static_cast<unsigned char>(*p)) != std::tolower(static_cast<unsigned char>(c))) {
            return false;
        }
        ++p;
    }
    buf = p;
    return true;
}

bool ParseDigits(const char*& buf, int minDigits, int maxDigits, int minVal, int maxVal, int& out) {
    const char* p = buf;
    int value = 0;
    int digits = 0;
    while (digits < maxDigits && *p >= '0' && *p <= '9') {
        value = value * 10 + (*p - '0');
        ++p;
        ++digits;
    }
    if (digits < minDigits || value < minVal || value > maxVal) {
        return false;
    }
    buf = p;
    out = value;
    return true;
}

bool IsLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int CalculateDayOfYear(int year, int mon, int mday) {
    constexpr int daysBeforeMonth[2][12] = {
        {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334},
        {0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335},
    };
    const bool leap = IsLeapYear(year);
    return daysBeforeMonth[leap ? 1 : 0][mon] + (mday - 1);
}

int CalculateDayOfWeek(int y, int m, int d) {
    constexpr int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    const int w = (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    return w < 0 ? w + 7 : w;
}

void DayOfYearToMonthAndDay(int year, int yday, int& mon, int& mday) {
    const int daysInMonth[12] = {31, IsLeapYear(year) ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int remaining = yday;
    for (int m = 0; m < 12; ++m) {
        if (remaining < daysInMonth[m]) {
            mon = m;
            mday = remaining + 1;
            return;
        }
        remaining -= daysInMonth[m];
    }
    mon = 11;
    mday = 31;
}

int IsoWeeksInYear(int isoYear) {
    const int jan1Wday = CalculateDayOfWeek(isoYear, 1, 1);
    return (jan1Wday == 4 || (IsLeapYear(isoYear) && jan1Wday == 3)) ? 53 : 52;
}

bool ParseEpochSeconds(const char*& buf, std::int64_t& out) {
    const char* p = buf;
    bool negative = false;
    if (*p == '-') {
        negative = true;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    if (*p < '0' || *p > '9') {
        return false;
    }
    const std::uint64_t limit = negative
        ? static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL
        : static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    std::uint64_t acc = 0;
    while (*p >= '0' && *p <= '9') {
        const std::uint64_t digit = static_cast<std::uint64_t>(*p - '0');
        if (acc > (limit - digit) / 10ULL) {
            return false;
        }
        acc = acc * 10ULL + digit;
        ++p;
    }
    buf = p;
    if (negative) {
        if (acc == static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) + 1ULL) {
            out = std::numeric_limits<std::int64_t>::min();
        } else {
            out = -static_cast<std::int64_t>(acc);
        }
    } else {
        out = static_cast<std::int64_t>(acc);
    }
    return true;
}

struct ParseState {
    int century = -1;
    int yearTwoDigit = -1;
    int yearFull = -1;
    int isoYearTwoDigit = -1;
    int isoYearFull = -1;
    int isoWeek = -1;
    int weekSunday = -1;
    int weekMonday = -1;
    int hour12 = -1;
    int hour24 = -1;
    int pmOffset = -1;
    bool hasYear = false;
    bool hasIsoYear = false;
    bool hasMon = false;
    bool hasMday = false;
    bool hasWday = false;
    bool hasYday = false;
};

const char* ParseInternal(const char* buf, const char* format, GuestTm& tm, ParseState& state, int depth) {
    if (depth > 8) return nullptr;
    const char* b = buf;
    const char* f = format;

    while (*f != '\0') {
        if (std::isspace(static_cast<unsigned char>(*f))) {
            while (std::isspace(static_cast<unsigned char>(*f))) ++f;
            while (std::isspace(static_cast<unsigned char>(*b))) ++b;
            continue;
        }

        if (*f != '%') {
            if (*b != *f) return nullptr;
            ++b;
            ++f;
            continue;
        }

        ++f;
        if (*f == 'E' || *f == 'O') {
            ++f;
        }

        switch (*f) {
            case '%': {
                if (*b != '%') return nullptr;
                ++b;
                break;
            }
            case 'n':
            case 't': {
                while (std::isspace(static_cast<unsigned char>(*b))) ++b;
                break;
            }
            case 'a':
            case 'A': {
                bool matched = false;
                for (const auto& w : Weekdays) {
                    const char* trial = b;
                    if (MatchesCaseInsensitive(trial, w.full) || MatchesCaseInsensitive(trial, w.abbrev)) {
                        b = trial;
                        tm.tm_wday = w.index;
                        state.hasWday = true;
                        matched = true;
                        break;
                    }
                }
                if (!matched) return nullptr;
                break;
            }
            case 'b':
            case 'B':
            case 'h': {
                bool matched = false;
                for (const auto& m : Months) {
                    const char* trial = b;
                    if (MatchesCaseInsensitive(trial, m.full) || MatchesCaseInsensitive(trial, m.abbrev)) {
                        b = trial;
                        tm.tm_mon = m.index;
                        state.hasMon = true;
                        matched = true;
                        break;
                    }
                }
                if (!matched) return nullptr;
                break;
            }
            case 'c': {
                b = ParseInternal(b, "%a %b %e %H:%M:%S %Y", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'C': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 99, val)) return nullptr;
                state.century = val;
                break;
            }
            case 'd':
            case 'e': {
                while (*b == ' ') ++b;
                int val = 0;
                if (!ParseDigits(b, 1, 2, 1, 31, val)) return nullptr;
                tm.tm_mday = val;
                state.hasMday = true;
                break;
            }
            case 'D': {
                b = ParseInternal(b, "%m/%d/%y", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'F': {
                b = ParseInternal(b, "%Y-%m-%d", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'H': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 23, val)) return nullptr;
                state.hour24 = val;
                break;
            }
            case 'I': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 1, 12, val)) return nullptr;
                state.hour12 = val;
                break;
            }
            case 'j': {
                int val = 0;
                if (!ParseDigits(b, 1, 3, 1, 366, val)) return nullptr;
                tm.tm_yday = val - 1;
                state.hasYday = true;
                break;
            }
            case 'm': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 1, 12, val)) return nullptr;
                tm.tm_mon = val - 1;
                state.hasMon = true;
                break;
            }
            case 'M': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 59, val)) return nullptr;
                tm.tm_min = val;
                break;
            }
            case 'p': {
                const char* trial = b;
                if (MatchesCaseInsensitive(trial, "am")) {
                    b = trial;
                    state.pmOffset = 0;
                } else if (MatchesCaseInsensitive(trial, "pm")) {
                    b = trial;
                    state.pmOffset = 12;
                } else {
                    return nullptr;
                }
                break;
            }
            case 'r': {
                b = ParseInternal(b, "%I:%M:%S %p", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'R': {
                b = ParseInternal(b, "%H:%M", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'S': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 60, val)) return nullptr;
                tm.tm_sec = val;
                break;
            }
            case 'T': {
                b = ParseInternal(b, "%H:%M:%S", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'u': {
                int val = 0;
                if (!ParseDigits(b, 1, 1, 1, 7, val)) return nullptr;
                tm.tm_wday = (val == 7 ? 0 : val);
                state.hasWday = true;
                break;
            }
            case 'w': {
                int val = 0;
                if (!ParseDigits(b, 1, 1, 0, 6, val)) return nullptr;
                tm.tm_wday = val;
                state.hasWday = true;
                break;
            }
            case 'x': {
                b = ParseInternal(b, "%m/%d/%y", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'X': {
                b = ParseInternal(b, "%H:%M:%S", tm, state, depth + 1);
                if (b == nullptr) return nullptr;
                break;
            }
            case 'y': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 99, val)) return nullptr;
                state.yearTwoDigit = val;
                break;
            }
            case 'Y': {
                int val = 0;
                if (!ParseDigits(b, 1, 4, 0, 9999, val)) return nullptr;
                state.yearFull = val;
                state.hasYear = true;
                break;
            }
            case 'z': {
                if (*b == 'Z' || *b == 'z') {
                    ++b;
                    tm.tm_gmtoff = 0;
                } else if (*b == '+' || *b == '-') {
                    const char sign = *b++;
                    int hours = 0;
                    if (!ParseDigits(b, 2, 2, 0, 23, hours)) return nullptr;
                    int mins = 0;
                    if (*b == ':') ++b;
                    if (*b >= '0' && *b <= '9') {
                        if (!ParseDigits(b, 2, 2, 0, 59, mins)) return nullptr;
                    }
                    const int totalSec = (hours * 3600 + mins * 60) * (sign == '-' ? -1 : 1);
                    tm.tm_gmtoff = totalSec;
                } else {
                    return nullptr;
                }
                break;
            }
            case 'Z': {
                const char* start = b;
                while (std::isalpha(static_cast<unsigned char>(*b))) ++b;
                if (b == start) return nullptr;
                const std::string_view name(start, static_cast<std::size_t>(b - start));
                if (name == "UTC" || name == "GMT") {
                    tm.tm_gmtoff = 0;
                }
                break;
            }
            case 'U': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 53, val)) return nullptr;
                state.weekSunday = val;
                break;
            }
            case 'W': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 53, val)) return nullptr;
                state.weekMonday = val;
                break;
            }
            case 's': {
                std::int64_t epochSeconds = 0;
                if (!ParseEpochSeconds(b, epochSeconds)) return nullptr;
                GuestTm converted{};
                if (localtime_r_nid_postfix(&epochSeconds, &converted) == nullptr) return nullptr;
                tm = converted;
                state = ParseState{};
                break;
            }
            case 'G': {
                int val = 0;
                if (!ParseDigits(b, 1, 4, 0, 9999, val)) return nullptr;
                state.isoYearFull = val;
                state.hasIsoYear = true;
                break;
            }
            case 'g': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 99, val)) return nullptr;
                state.isoYearTwoDigit = val;
                break;
            }
            case 'V': {
                int val = 0;
                if (!ParseDigits(b, 1, 2, 1, 53, val)) return nullptr;
                state.isoWeek = val;
                break;
            }
            case 'k': {
                while (*b == ' ') ++b;
                int val = 0;
                if (!ParseDigits(b, 1, 2, 0, 23, val)) return nullptr;
                state.hour24 = val;
                break;
            }
            case 'l': {
                while (*b == ' ') ++b;
                int val = 0;
                if (!ParseDigits(b, 1, 2, 1, 12, val)) return nullptr;
                state.hour12 = val;
                break;
            }
            default: {
                return nullptr;
            }
        }
        ++f;
    }

    if (depth == 0) {
        if (state.hour24 >= 0) {
            tm.tm_hour = state.hour24;
        } else if (state.hour12 >= 0) {
            if (state.pmOffset == 0) {
                tm.tm_hour = (state.hour12 == 12 ? 0 : state.hour12);
            } else if (state.pmOffset == 12) {
                tm.tm_hour = (state.hour12 == 12 ? 12 : state.hour12 + 12);
            } else {
                tm.tm_hour = state.hour12;
            }
        }

        if (state.hasYear) {
            tm.tm_year = state.yearFull - 1900;
        } else if (state.yearTwoDigit >= 0) {
            if (state.century >= 0) {
                tm.tm_year = (state.century * 100 + state.yearTwoDigit) - 1900;
            } else {
                tm.tm_year = (state.yearTwoDigit >= 69 ? state.yearTwoDigit : state.yearTwoDigit + 100);
            }
            state.hasYear = true;
        } else if (state.century >= 0) {
            const int existingYearInCentury = (tm.tm_year >= 0 ? tm.tm_year % 100 : (100 - ((-tm.tm_year) % 100)) % 100);
            tm.tm_year = (state.century * 100 + existingYearInCentury) - 1900;
            state.hasYear = true;
        }

        const bool hasResolvedIsoYear = state.hasIsoYear || state.isoYearTwoDigit >= 0;
        int isoYear = 0;
        if (state.hasIsoYear) {
            isoYear = state.isoYearFull;
        } else if (state.isoYearTwoDigit >= 0) {
            if (state.century >= 0) {
                isoYear = state.century * 100 + state.isoYearTwoDigit;
            } else {
                isoYear = (state.isoYearTwoDigit >= 69 ? 1900 + state.isoYearTwoDigit : 2000 + state.isoYearTwoDigit);
            }
        }

        if (hasResolvedIsoYear && state.isoWeek >= 1) {
            if (state.isoWeek > IsoWeeksInYear(isoYear)) {
                return nullptr;
            }
            if (!state.hasMon && !state.hasMday && !state.hasYday) {
                const int wdayMonOffset = state.hasWday ? (tm.tm_wday + 6) % 7 : 0;
                const int jan4Wday = CalculateDayOfWeek(isoYear, 1, 4);
                const int jan4MonOffset = (jan4Wday + 6) % 7;
                int dayOffset = (3 - jan4MonOffset) + (state.isoWeek - 1) * 7 + wdayMonOffset;
                int calYear = isoYear;
                if (dayOffset < 0) {
                    --calYear;
                    dayOffset += IsLeapYear(calYear) ? 366 : 365;
                } else {
                    const int daysInIsoYear = IsLeapYear(isoYear) ? 366 : 365;
                    if (dayOffset >= daysInIsoYear) {
                        ++calYear;
                        dayOffset -= daysInIsoYear;
                    }
                }
                tm.tm_year = calYear - 1900;
                tm.tm_yday = dayOffset;
                DayOfYearToMonthAndDay(calYear, dayOffset, tm.tm_mon, tm.tm_mday);
                if (!state.hasWday) {
                    tm.tm_wday = 1;
                }
                state.hasYear = true;
                state.hasMon = true;
                state.hasMday = true;
                state.hasYday = true;
                state.hasWday = true;
            }
        } else if (hasResolvedIsoYear && !state.hasYear) {
            tm.tm_year = isoYear - 1900;
            state.hasYear = true;
        }

        if (state.hasYear && !state.hasMon && !state.hasMday && !state.hasYday && state.hasWday) {
            const int fullYear = tm.tm_year + 1900;
            const int daysInYear = IsLeapYear(fullYear) ? 366 : 365;
            if (state.weekSunday >= 0) {
                const int jan1Wday = CalculateDayOfWeek(fullYear, 1, 1);
                const int firstSundayYday = (7 - jan1Wday) % 7;
                const int yday = firstSundayYday + (state.weekSunday - 1) * 7 + tm.tm_wday;
                if (yday < 0 || yday >= daysInYear) return nullptr;
                tm.tm_yday = yday;
                DayOfYearToMonthAndDay(fullYear, yday, tm.tm_mon, tm.tm_mday);
                state.hasMon = true;
                state.hasMday = true;
                state.hasYday = true;
            } else if (state.weekMonday >= 0) {
                const int jan1Wday = CalculateDayOfWeek(fullYear, 1, 1);
                const int jan1MonOffset = (jan1Wday + 6) % 7;
                const int firstMondayYday = (7 - jan1MonOffset) % 7;
                const int wdayMonOffset = (tm.tm_wday + 6) % 7;
                const int yday = firstMondayYday + (state.weekMonday - 1) * 7 + wdayMonOffset;
                if (yday < 0 || yday >= daysInYear) return nullptr;
                tm.tm_yday = yday;
                DayOfYearToMonthAndDay(fullYear, yday, tm.tm_mon, tm.tm_mday);
                state.hasMon = true;
                state.hasMday = true;
                state.hasYday = true;
            }
        }

        if (state.hasYear && state.hasMon && state.hasMday) {
            const int fullYear = tm.tm_year + 1900;
            if (!state.hasYday) {
                tm.tm_yday = CalculateDayOfYear(fullYear, tm.tm_mon, tm.tm_mday);
            }
            if (!state.hasWday) {
                tm.tm_wday = CalculateDayOfWeek(fullYear, tm.tm_mon + 1, tm.tm_mday);
            }
        }
    }

    return b;
}

} // namespace

extern "C" char* APS5_VABI strptime_nid_postfix(const char* buf, const char* format, GuestTm* timeptr) {
    if (buf == nullptr || format == nullptr || timeptr == nullptr) {
        return nullptr;
    }
    const int savedErrno = errno;
    std::string input;
    if (CopyGuestString_nid_no_patch(buf, MaxInputLength, input) != 0) {
        errno = savedErrno;
        return nullptr;
    }
    std::string fmt;
    if (CopyGuestString_nid_no_patch(format, MaxFormatLength, fmt) != 0) {
        errno = savedErrno;
        return nullptr;
    }
    GuestTm tm{};
    if (!GuestCopyIn_nid_no_patch(&tm, timeptr, sizeof(tm))) {
        errno = savedErrno;
        return nullptr;
    }

    ParseState state{};
    const char* const end = ParseInternal(input.c_str(), fmt.c_str(), tm, state, 0);
    if (end == nullptr) {
        errno = savedErrno;
        return nullptr;
    }

    if (!GuestCopyOut_nid_no_patch(timeptr, &tm, sizeof(tm))) {
        errno = savedErrno;
        return nullptr;
    }
    errno = savedErrno;
    const std::size_t consumed = static_cast<std::size_t>(end - input.c_str());
    return const_cast<char*>(buf + consumed);
}
