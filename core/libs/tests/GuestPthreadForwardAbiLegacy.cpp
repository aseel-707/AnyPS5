#include "prx/libc/include/general/VabiMacros.hpp"

#include <cstddef>

namespace {
struct DecemberTable {
    int (APS5_VABI* mutexattrInit)(void**);
    int (APS5_VABI* mutexattrSettype)(void**, int);
    int (APS5_VABI* mutexattrDestroy)(void**);
    int (APS5_VABI* mutexInit)(void**, void* const*, const char*);
    int (APS5_VABI* mutexDestroy)(void**);
    int (APS5_VABI* mutexLock)(void**);
    int (APS5_VABI* mutexTrylock)(void**);
    int (APS5_VABI* mutexUnlock)(void**);
    int (APS5_VABI* condInit)(void**, void* const*, const char*);
    int (APS5_VABI* condDestroy)(void**);
    int (APS5_VABI* condWait)(void**, void**);
    int (APS5_VABI* condSignal)(void**);
    int (APS5_VABI* condBroadcast)(void**);
    int (APS5_VABI* rwlockInit)(void**, void* const*, const char*);
    int (APS5_VABI* rwlockDestroy)(void**);
    int (APS5_VABI* rwlockRdlock)(void**);
    int (APS5_VABI* rwlockWrlock)(void**);
    int (APS5_VABI* rwlockTryrdlock)(void**);
    int (APS5_VABI* rwlockTrywrlock)(void**);
    int (APS5_VABI* rwlockTimedrdlock)(void**, unsigned int);
    int (APS5_VABI* rwlockTimedwrlock)(void**, unsigned int);
    int (APS5_VABI* rwlockUnlock)(void**);
    int (APS5_VABI* detach)(void*);
    int (APS5_VABI* join)(void*, void**);
    void (APS5_VABI* yield)();
};
static_assert(offsetof(DecemberTable, yield) == 24 * sizeof(void*));
static_assert(sizeof(DecemberTable) == 25 * sizeof(void*));
}

extern "C" const void* DecemberPthreadTable(void (APS5_VABI* yield)()) {
    static const DecemberTable table = [yield] {
        DecemberTable result{};
        result.yield = yield;
        return result;
    }();
    return &table;
}
