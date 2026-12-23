#include "prx/libSceAgcDriver/Graphics/include/DrawStageReuse.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace AgcDriver::Graphics;
namespace {
using Role = ShaderRecompiler::DescriptorRole;
constexpr auto Bda = Role::BdaPagetable, Fault = Role::FaultBuffer, Other = Role::GuestBuffers;
using Address = DrawAddressStages;
struct Program { std::vector<ShaderRecompiler::DescriptorBinding> bindings; bool writes = false; };
struct Stage { const Program* program; };

template<class Stages, class Stores>
Address resolve(const Stages& stages, Stores&& stores) {
    Address a = Address::None;
    for (const auto& s : stages) {
        if (s.program == nullptr || std::none_of(s.program->bindings.begin(), s.program->bindings.end(), [](const auto& b) { return b.role == Bda; })) continue;
        if (stores(*s.program)) return Address::Storing;
        a = Address::ReadOnly;
    }
    return a;
}

template<class Stages, class Stores>
DrawStageReuse before(const Stages& stages, bool disabled, bool guard, bool recordable, Stores&& stores) {
    const bool never = std::any_of(stages.begin(), stages.end(), [&](const auto& s) {
        return s.program != nullptr && std::any_of(s.program->bindings.begin(), s.program->bindings.end(), [&](const auto& b) {
            return (b.role == Bda && (disabled || stores(*s.program))) || (guard && b.role == Fault);
        });
    });
    return {never, recordable && !disabled ? resolve(stages, stores) : Address::None};
}

template<class Stages, class Stores>
DrawStageReuse after(const Stages& stages, bool disabled, bool guard, bool recordable, Stores&& stores) {
    const auto reuse = ClassifyDrawStages(stages, disabled, guard, Bda, Fault, stores);
    return {reuse.neverReusable, !recordable || disabled ? Address::None : reuse.addresses == Address::Unknown ? resolve(stages, stores) : reuse.addresses};
}

Program program(unsigned bits, bool writes) {
    Program p; p.writes = writes;
    for (int i=0; i < 3; ++i) {
        ShaderRecompiler::DescriptorBinding b{}; b.role = std::array{Other, Bda, Fault}[bits % 3]; bits /= 3;
        p.bindings.push_back(std::move(b));
    }
    return p;
}

bool check() {
    std::vector<Program> all;
    for (unsigned n = 0; n < 27; ++n) for (bool writes : {false, true}) all.push_back(program(n, writes));
    const auto stores = [](const Program& p) { return p.writes; };
    for (const auto& a : all) for (const auto& b : all) for (bool disabled : {false, true}) for (bool guard : {false, true}) for (bool recordable : {false, true}) {
        const std::array stages{Stage{&a}, Stage{nullptr}, Stage{&b}};
        const auto old = before(stages, disabled, guard, recordable, stores), now = after(stages, disabled, guard, recordable, stores);
        if (old.neverReusable != now.neverReusable || old.addresses != now.addresses) return false;
    }
    const auto read = program(1, false), write = program(1, true);
    const std::array both{Stage{&read}, Stage{&write}};
    unsigned oldCount = 0, newCount = 0;
    const auto old = before(both, false, false, true, [&](const Program& p) { ++oldCount; return p.writes; });
    const auto now = after(both, false, false, true, [&](const Program& p) { ++newCount; return p.writes; });
    return old.addresses == Address::Storing && now.addresses == old.addresses && oldCount == 4 && newCount == 2;
}

void bench() {
    std::uint64_t total = 0;
    for (unsigned count : {2u, 8u, 32u, 64u}) for (bool address : {false, true}) {
        std::array<Program,3> p;
        std::array<Stage,3> stages;
        std::mutex m;
        std::unordered_map<const Program*, bool> warm;
        for (unsigned i = 0; i < p.size(); ++i) {
            p[i].bindings.resize(count);
            for (auto& b : p[i].bindings) b.role = Other;
            if (address) p[i].bindings.back().role = Bda;
            stages[i].program = &p[i]; warm.emplace(&p[i], false);
        }
        const auto stores = [&](const Program& s) { const std::lock_guard lock(m); return warm.at(&s); };
        std::array<double, 9> a{}, b{};
        for (unsigned k=0; k<a.size(); ++k) for (unsigned j=0; j<2; ++j) {
            const bool on = ((k + j) & 1) != 0;
            const auto start = std::chrono::steady_clock::now();
            for (unsigned i=0; i<60000; ++i) {
                const auto v = on ? after(stages, false, false, true, stores) : before(stages, false, false, true, stores);
                total += static_cast<unsigned>(v.addresses) + unsigned(v.neverReusable);
            }
            (on ? b : a)[k] = std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now() - start).count() / 60000.0;
        }
        std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end());
        std::printf("3x%u BDA=%d: %.1f -> %.1f ns/classification\n", count, int(address), a[4], b[4]);
    }
    std::printf("checksum %llu\n", static_cast<unsigned long long>(total));
}
}

int main(int argc, char** argv) {
    if (!check()) return 1;
    if (argc == 2 && std::strcmp(argv[1], "--bench") == 0) bench();
    return 0;
}
