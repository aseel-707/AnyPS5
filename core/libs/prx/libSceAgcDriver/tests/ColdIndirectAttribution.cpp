#include "prx/libSceAgcDriver/Execution/include/ColdIndirectAttribution.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {

using namespace AgcDriver::ColdTiming;

void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void Intervals() {
    for (const auto* text : {"", "0", "-1", "2x", " 1", "+2", "10001", "42949672960"}) Require(Interval(text) == 0, "invalid interval enabled profiling");
    Require(Interval(nullptr) == 0 && Interval("1") == 1 && Interval("10000") == 10000, "interval boundary");
    Windows disabled(0);
    Require(!disabled.Presented(), "off emitted a report");
}

void NestedHookSites() {
    const auto at = [](long ms) { return HookWindow::Clock::time_point{} + std::chrono::milliseconds(ms); };
    HookLedger ledger;
    const auto idle = ledger.Begin(PendingWrite, 10);
    const auto suspended = ledger.Switch(HookSiteCount, 20);
    ledger.Switch(suspended, 30);
    ledger.Switch(idle, 50);
    Require(!ledger.Running() && ledger.Read().ns[PendingWrite] == 30 && ledger.Read().calls[PendingWrite] == 1, "suspended parent charged child or counted a second call");
    Require(!HookWindow::Site(true), "captured a hook outside a cold flush");
    {
        const HookWindow window;
        const HookWindow::Site configured;
        Require(static_cast<bool>(configured) == (Frames() != 0), "configured hook site disagrees with startup switch");
        Require(!HookWindow::Site(false), "disabled observer captured a hook");
        HookWindow::Site pending(true), store(true), recursive(true);
        Require(pending && store && recursive, "active cold window not observed");
        pending.Begin(PendingWrite, at(1));
        store.Begin(RecordedStore, at(3));
        recursive.Begin(PendingWrite, at(5));
        recursive.End(at(8));
        store.End(at(9));
        pending.End(at(13));
        const auto& times = window.Read();
        Require(times.ns[PendingWrite] == 9000000 && times.ns[RecordedStore] == 3000000, "nested site charged twice or lost");
        Require(times.calls[PendingWrite] == 2 && times.calls[RecordedStore] == 1, "nested calls not counted");
        {
            const HookWindow separate;
            HookWindow::Site next(true);
            next.Begin(RecordedStore, at(20));
            next.End(at(22));
            Require(separate.Read().ns[RecordedStore] == 2000000 && separate.Read().calls[PendingWrite] == 0, "nested cold window not isolated");
        }
        Require(window.Read().ns[RecordedStore] == 3000000, "child changed parent totals");
        HookWindow::Site resumed(true);
        resumed.Begin(PendingWrite, at(25));
        resumed.End(at(26));
        Require(window.Read().ns[PendingWrite] == 10000000, "parent observer was not restored");
    }
    Require(!HookWindow::Site(true), "observer leaked into a later hook");
}

void WindowAndAttribution() {
    Windows w(2);
    const Identity shader{7, 9, true};
    Sample s;
    s.queue = 0;
    s.words = 49152;
    s.result = Empty;
    s.ns[Hook] = 5000000;
    s.ns[Probe] = 4000000;
    w.Completed(s, shader, 0xfeedabc000u);
    s.ns[Hook] = 7000000;
    s.ns[Probe] = 12000;
    s.beforeHook = {Inflight, 81, 2};
    s.hookFenceNs = 5500000;
    s.hookWaits = 1;
    s.hookSites.ns = {2000000, 1000000};
    s.hookSites.calls = {1, 2};
    w.Completed(s, shader, 0xfeedabc000u);
    Require(!w.Presented(), "per-call or too-early report");
    s.ns = {};
    s.hookSites = {};
    s.ns[Direct] = 9500000;
    s.result = Nonempty;
    s.beforeDirect = {Open, 88, 3};
    s.hookFenceNs = 0;
    s.hookWaits = 0;
    w.Completed(s, shader, 0xfeedabc000u);
    const auto first = w.Presented();
    Require(first && first->first == 1 && first->last == 2 && first->count == 2, "wrong window or non-strict cutoff");
    Require(first->ns[Hook] == 7000000 && first->ns[Direct] == 9500000 && first->ns[Probe] == 12000, "phase totals mixed or duplicated");
    Require(first->hookFenceNs == 5500000 && first->hookWaits == 1 && first->fenceSamples == 2, "nested fences confused with wall time");
    Require(first->hookSites.ns[PendingWrite] == 2000000 && first->hookSites.ns[RecordedStore] == 1000000 && first->hookSites.calls[RecordedStore] == 2, "nested hook subtotals mixed with main phases");
    Require(first->results[Empty] == 1 && first->results[Nonempty] == 1 && first->hookStates[Inflight] == 2 && first->directStates[Open] == 1 && first->directStates[NotReached] == 1, "result or producer classification");
    Require(first->used == 2 && first->slowest[0].Total() == 9500000 && first->slowest[1].Total() == 7012000, "top samples or nested double-count");
    Require(first->slowest[0].shader == 1 && first->slowest[1].shader == 1 && first->slowest[0].args == first->slowest[1].args, "unstable anonymous ids");
    auto line = first->Line();
    Require(line.find("frames=1-2 over5ms=2") != line.npos && line.find("flushGpuWrites=7.000") != line.npos && line.find("directSync=9.500") != line.npos && line.find("nestedFenceMs=5.500") != line.npos && line.find("beforeDirect=open/88/3") != line.npos, "summary missing evidence");
    Require(line.find("hookPendingMs=2.000 hookPendingCalls=1 hookStoreMs=1.000 hookStoreCalls=2") != line.npos, "per-site nested timing missing");
    Require(line.find('\n') == line.npos && line.find("0x") == line.npos && line.find(std::to_string(0xfeedabc000u)) == line.npos, "raw address or multiline");
    s.result = Unreadable;
    s.beforeHook = {NoWriter};
    s.beforeDirect = {Signaled, 93, 1};
    s.hookFenceNs.reset();
    w.Completed(s, {7, 9, false}, 0xfeedabd000u);
    Require(!w.Presented(), "interval did not reset");
    const auto next = w.Presented();
    Require(next && next->first == 3 && next->last == 4 && next->count == 1 && next->slowest[0].shader == 2 && next->slowest[0].args == 2, "leaked window or lost pipeline variant");
    Require(next->results[Unreadable] == 1 && next->results[Empty] == 0 && next->directStates[Signaled] == 1 && next->Line().find("nestedFenceMs=n/a") != line.npos, "absent measurements are not zero");
    Require(!w.Presented() && w.Presented()->count == 0, "quiet interval or cadence");
}

void BoundedDetails() {
    AnonymousIds<std::uint64_t> ids;
    for (unsigned i = 1; i <= 256; ++i) Require(ids.Id(i + 10000) == i, "id order");
    Require(ids.Id(99999) == 0 && ids.Id(10001) == 1, "unbounded table or evicted label");
    Windows w(1);
    for (unsigned i = 0; i < 6; ++i) {
        Sample s;
        s.ns[Tail] = 5000001 + i;
        w.Completed(s, {}, 0);
    }
    const auto r = w.Presented();
    Require(r && r->count == 6 && r->used == 4 && r->slowest[0].Total() == 5000006 && r->slowest[3].Total() == 5000003, "discarded totals or wrong slowest four");
    Require(r->slowest[0].shader == 0 && r->slowest[0].args == 0, "unavailable labels");
}

}

int main() {
    try {
        Intervals();
        NestedHookSites();
        WindowAndAttribution();
        BoundedDetails();
        std::cout << "cold indirect attribution tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
