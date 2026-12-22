#pragma once

#include "prx/libSceAgcDriver/Execution/include/ColdIndirectHooks.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <string>

namespace AgcDriver::ColdTiming {

enum Phase : std::size_t { Validate, Depth, Lock1, Work1, Hook, Lock2, Work2, Direct, Tail, Probe, PhaseCount };
enum Result : std::size_t { Empty, Nonempty, Unreadable, ResultCount };
enum State : std::size_t { NotReached, NoWriter, Open, Inflight, Signaled, StateCount };
inline constexpr std::array<const char*, PhaseCount> PhaseNames{"validate", "depth", "lock1", "work1", "flushGpuWrites", "lock2", "work2", "directSync", "tail", "probe"};
inline constexpr std::array<const char*, ResultCount> ResultNames{"empty", "nonempty", "unreadable"};
inline constexpr std::array<const char*, StateCount> StateNames{"not-reached", "none", "open", "inflight", "signaled"};

struct Target {
    State state = NotReached;
    std::uint64_t serial = 0;
    std::size_t batches = 0;
};

struct Identity {
    std::uint64_t low = 0, high = 0;
    bool pushes = false;
    bool operator==(const Identity&) const = default;
};

struct Sample {
    std::array<std::int64_t, PhaseCount> ns{};
    Target beforeHook, beforeDirect;
    HookTimes hookSites;
    std::optional<std::int64_t> hookFenceNs;
    std::uint64_t hookWaits = 0;
    Result result = Unreadable;
    std::uint32_t queue = 0;
    std::size_t words = 0;
    unsigned shader = 0, args = 0;

    std::int64_t Total() const {
        std::int64_t total = 0;
        for (auto elapsed : ns) total += elapsed;
        return total;
    }

    std::int64_t Work() const { return Total() - ns[Probe]; }
};

struct Report {
    std::uint64_t first = 0, last = 0, count = 0, hookWaits = 0, fenceSamples = 0;
    std::array<std::uint64_t, ResultCount> results{};
    std::array<std::uint64_t, StateCount> hookStates{}, directStates{};
    std::array<std::int64_t, PhaseCount> ns{};
    HookTimes hookSites;
    std::int64_t hookFenceNs = 0;
    std::array<Sample, 4> slowest{};
    std::size_t used = 0;

    void Add(const Sample& sample) {
        ++count;
        ++results[sample.result];
        ++hookStates[sample.beforeHook.state];
        ++directStates[sample.beforeDirect.state];
        for (std::size_t i = 0; i < PhaseCount; ++i) ns[i] += sample.ns[i];
        hookSites.Add(sample.hookSites);
        hookWaits += sample.hookWaits;
        if (sample.hookFenceNs) {
            ++fenceSamples;
            hookFenceNs += *sample.hookFenceNs;
        }
        std::size_t pos = 0;
        while (pos < used && slowest[pos].Work() >= sample.Work()) ++pos;
        if (pos == slowest.size()) return;
        if (used < slowest.size()) ++used;
        for (auto i = used - 1; i > pos; --i) slowest[i] = slowest[i - 1];
        slowest[pos] = sample;
    }

    std::string Line() const {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::fixed << std::setprecision(3);
        const auto ms = [](std::int64_t n) { return static_cast<double>(n) / 1e6; };
        const auto phases = [&](const auto& ticks) {
            for (std::size_t i = 0; i < PhaseCount; ++i) out << ' ' << PhaseNames[i] << '=' << ms(ticks[i]);
        };
        const auto nestedSites = [&](const HookTimes& times) {
            out << " hookPendingMs=" << ms(times.ns[PendingWrite]) << " hookPendingCalls=" << times.calls[PendingWrite]
                << " hookStoreMs=" << ms(times.ns[RecordedStore]) << " hookStoreCalls=" << times.calls[RecordedStore];
        };
        const auto buckets = [&](const char* key, const auto& names, const auto& numbers) {
            out << ' ' << key << '=';
            for (std::size_t i = 0; i < names.size(); ++i) out << (i ? "," : "") << names[i] << ':' << numbers[i];
        };
        const auto target = [&](Target t) { out << StateNames[t.state] << '/' << t.serial << '/' << t.batches; };
        out << "[cold-stall] frames=" << first << '-' << last << " over5ms=" << count;
        buckets("results", ResultNames, results);
        phases(ns);
        nestedSites(hookSites);
        out << " nestedFenceMs=";
        if (fenceSamples && fenceSamples == count) out << ms(hookFenceNs); else out << "n/a";
        out << " nestedRealWaits=" << hookWaits;
        buckets("beforeHook", StateNames, hookStates);
        buckets("beforeDirect", StateNames, directStates);
        for (std::size_t i = 0; i < used; ++i) {
            const auto& s = slowest[i];
            out << " [q=" << s.queue << " shader=" << s.shader << " words=" << s.words << " args=" << s.args
                << " result=" << ResultNames[s.result] << " total=" << ms(s.Total()) << " work=" << ms(s.Work());
            phases(s.ns);
            nestedSites(s.hookSites);
            out << " nestedFenceMs=";
            if (s.hookFenceNs) out << ms(*s.hookFenceNs); else out << "n/a";
            out << " nestedRealWaits=" << s.hookWaits << " beforeHook=";
            target(s.beforeHook);
            out << " beforeDirect=";
            target(s.beforeDirect);
            out << ']';
        }
        return out.str();
    }
};

template<class Key>
class AnonymousIds {
public:
    unsigned Id(const Key& key) {
        const auto end = values.begin() + used;
        const auto found = std::find(values.begin(), end, key);
        if (found != end) return static_cast<unsigned>(found - values.begin()) + 1;
        if (used == values.size()) return 0;
        values[used++] = key;
        return static_cast<unsigned>(used);
    }

private:
    std::array<Key, 256> values{};
    std::size_t used = 0;
};

class Windows {
public:
    explicit Windows(std::uint32_t every) : every(every) {}

    void Completed(Sample sample, Identity pipeline, std::uint64_t address) {
        if (!every || sample.Work() <= 5000000) return;
        sample.shader = (pipeline.low || pipeline.high) ? shaders.Id(pipeline) : 0;
        sample.args = address ? args.Id(address) : 0;
        current.Add(sample);
    }

    std::optional<Report> Presented() {
        if (!every || ++frames % every) return {};
        current.first = frames - every + 1;
        current.last = frames;
        auto ready = current;
        current = {};
        return ready;
    }

private:
    std::uint32_t every;
    std::uint64_t frames = 0;
    AnonymousIds<Identity> shaders;
    AnonymousIds<std::uint64_t> args;
    Report current;
};

}
