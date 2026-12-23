#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <cstddef>
#include <cstdio>
#include <string_view>

extern "C" const void* DecemberPthreadTable(void (APS5_VABI* yield)());

namespace {
using Table = PthreadSyncForwards_nid_no_patch;
static_assert(offsetof(Table, yield) == 24 * sizeof(void*));
static_assert(offsetof(Table, mutexTimedlock) == 25 * sizeof(void*));
static_assert(offsetof(Table, cleanupPop) == 28 * sizeof(void*));
int creates = 0;
int destroys = 0;
int yields = 0;
int APS5_VABI Create(void** handle, void* const*, const char*) { ++creates; *handle = &creates; return 0; }
int APS5_VABI Destroy(void**) { ++destroys; return 0; }
void APS5_VABI Yield() { ++yields; }
int APS5_VABI TimedMutex(void**, unsigned int) { return 0; }
int APS5_VABI TimedCondition(void**, void**, unsigned int) { return 0; }
void APS5_VABI Push(void (APS5_VABI*)(void*), void*, void*) {}
void APS5_VABI Pop(int) {}
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const bool legacy = std::string_view(argv[1]) == "legacy";
    if (!legacy && std::string_view(argv[1]) != "modern") return 1;
    static Table table{};
    table.mutexInit = table.condInit = Create;
    table.mutexDestroy = table.condDestroy = Destroy;
    table.yield = Yield;
    table.mutexTimedlock = TimedMutex;
    table.condTimedwait = TimedCondition;
    table.cleanupPush = Push;
    table.cleanupPop = Pop;
    const auto exercise = [](const Table* registered, int expected) {
        creates = destroys = yields = 0;
        RegisterPthreadSyncForwards_nid_no_patch(registered);
        _ZNSt8__sce_v211_Thrd_yieldEv_nid_postfix();
        void* mutex = nullptr;
        void* condition = nullptr;
        if (_Mtx_init_nid_postfix(&mutex, 1) != 0 || _Cnd_init_nid_postfix(&condition) != 0) return false;
        _Cnd_destroy_nid_postfix(&condition);
        _Mtx_destroy_nid_postfix(&mutex);
        RegisterPthreadSyncForwards_nid_no_patch(nullptr);
        if (creates == expected && destroys == expected && yields == 1) return true;
        std::fprintf(stderr, "got %d creates, %d destroys, %d yields; expected %d, %d, 1\n",
                     creates, destroys, yields, expected, expected);
        return false;
    };
    if (!exercise(&table, legacy ? 0 : 2)) return 1;
    if (legacy && !exercise(static_cast<const Table*>(DecemberPthreadTable(Yield)), 0)) return 1;
    return 0;
}
