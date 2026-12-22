#pragma once

#include "prx/libc/include/HostThreadSlot.hpp"
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace AgcDriver::ColdTiming {

inline std::uint32_t Interval(const char* text) {
    if (!text) return 0;
    const std::string_view value{text};
    std::uint32_t frames = 0;
    const auto end = value.data() + value.size();
    const auto [ptr, ec] = std::from_chars(value.data(), end, frames);
    return ptr == end && ec == std::errc{} && frames <= 10000 ? frames : 0;
}

inline const std::uint32_t FrameInterval = Interval(std::getenv("APS5_PROFILE_COLD_INDIRECT"));
inline std::uint32_t Frames() { return FrameInterval; }

enum HookSite : std::size_t { PendingWrite, RecordedStore, HookSiteCount };

struct HookTimes {
    std::array<std::int64_t, HookSiteCount> ns{};
    std::array<std::uint64_t, HookSiteCount> calls{};

    void Add(const HookTimes& other) {
        for (std::size_t i = 0; i < HookSiteCount; ++i) {
            ns[i] += other.ns[i];
            calls[i] += other.calls[i];
        }
    }
};

class HookLedger {
public:
    HookSite Switch(HookSite next, std::int64_t now) {
        if (active != HookSiteCount) times.ns[active] += now - changed;
        const auto previous = active;
        active = next;
        changed = now;
        return previous;
    }

    HookSite Begin(HookSite site, std::int64_t now) {
        ++times.calls[site];
        return Switch(site, now);
    }

    bool Running() const { return active != HookSiteCount; }
    const HookTimes& Read() const { return times; }

private:
    HookTimes times;
    HookSite active = HookSiteCount;
    std::int64_t changed = 0;
};

class HookWindow {
    struct SlotTag {};
    using Slot = HostThreadSlot<HookLedger*, SlotTag>;

public:
    using Clock = std::chrono::steady_clock;
    static std::int64_t Tick(Clock::time_point now) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    }

    HookWindow() : previous(Slot::Get()) {
        if (previous && previous->Running()) suspended = previous->Switch(HookSiteCount, Tick(Clock::now()));
        Slot::Set(&ledger);
    }
    ~HookWindow() {
        Slot::Set(previous);
        if (suspended != HookSiteCount) previous->Switch(suspended, Tick(Clock::now()));
    }
    HookWindow(const HookWindow&) = delete;
    HookWindow& operator=(const HookWindow&) = delete;
    const HookTimes& Read() const { return ledger.Read(); }

    class Site {
    public:
        explicit Site(bool enabled = Frames() != 0) : target(enabled ? Slot::Get() : nullptr) {}
        Site(const Site&) = delete;
        Site& operator=(const Site&) = delete;
        explicit operator bool() const { return target != nullptr; }
        void Begin(HookSite site, Clock::time_point now) {
            if (target) previous = target->Begin(site, Tick(now));
        }
        void End(Clock::time_point now) {
            if (target) target->Switch(previous, Tick(now));
        }

    private:
        HookLedger* target;
        HookSite previous = HookSiteCount;
    };

private:
    HookLedger ledger;
    HookLedger* previous;
    HookSite suspended = HookSiteCount;
};

}
