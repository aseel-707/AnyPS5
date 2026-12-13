#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace asan_detail {

template <typename TIsReadable, typename TQueryProtection>
bool IsSpanReadableOrTrapped(
    std::uintptr_t begin,
    std::uintptr_t end,
    int requiredReadMask,
    TIsReadable&& isReadable,
    TQueryProtection&& queryProtection) {
    std::uintptr_t cursor = begin;
    while (cursor < end) {
        std::uintptr_t protEnd = end;
        const int protection = queryProtection(cursor, end, &protEnd);
        const std::uintptr_t spanEnd = (protEnd > cursor && protEnd <= end) ? protEnd : end;
        if (protection < 0 || (protection & requiredReadMask) == 0) {
            if (!isReadable(cursor, spanEnd - cursor)) {
                return false;
            }
        }
        cursor = spanEnd;
    }
    return true;
}

template <typename TIsReadable, typename TEnumReadTraps, typename TQueryProtection>
bool IsGuestRangeReadableWithOps(
    std::uintptr_t addr,
    std::size_t size,
    bool qualifyTrappedRuns,
    int requiredReadMask,
    TIsReadable&& isReadable,
    TEnumReadTraps&& enumReadTraps,
    TQueryProtection&& queryProtection) {
    if (isReadable(addr, size)) {
        return true;
    }
    struct TrapRange {
        std::uintptr_t begin;
        std::uintptr_t end;
    };
    std::vector<TrapRange> trappedRuns;
    enumReadTraps(
        addr, size,
        [](void* context, std::uintptr_t runBegin, std::uintptr_t runEnd) {
            static_cast<std::vector<TrapRange>*>(context)->push_back(TrapRange{runBegin, runEnd});
        },
        &trappedRuns);
    const std::uintptr_t end = addr + size;
    if (trappedRuns.empty()) {
        if (isReadable(addr, size)) {
            return true;
        }
        if (qualifyTrappedRuns) {
            return IsSpanReadableOrTrapped(addr, end, requiredReadMask, isReadable, queryProtection);
        }
        return false;
    }
    std::sort(trappedRuns.begin(), trappedRuns.end(),
        [](const TrapRange& lhs, const TrapRange& rhs) { return lhs.begin < rhs.begin; });
    std::uintptr_t cursor = addr;
    for (const auto& run : trappedRuns) {
        if (run.end <= cursor) continue;
        if (run.begin >= end) break;
        if (run.begin > cursor) {
            if (!isReadable(cursor, run.begin - cursor) &&
                (!qualifyTrappedRuns ||
                 !IsSpanReadableOrTrapped(cursor, run.begin, requiredReadMask, isReadable, queryProtection))) {
                return false;
            }
            cursor = run.begin;
        }
        const std::uintptr_t trappedEnd = std::min(end, run.end);
        if (qualifyTrappedRuns &&
            !IsSpanReadableOrTrapped(cursor, trappedEnd, requiredReadMask, isReadable, queryProtection)) {
            return false;
        }
        cursor = trappedEnd;
        if (cursor >= end) return true;
    }
    if (cursor < end) {
        if (isReadable(cursor, end - cursor)) {
            return true;
        }
        if (qualifyTrappedRuns) {
            return IsSpanReadableOrTrapped(cursor, end, requiredReadMask, isReadable, queryProtection);
        }
        return false;
    }
    return true;
}

}
