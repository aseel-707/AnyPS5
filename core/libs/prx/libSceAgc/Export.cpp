#include "prx/libSceAgc/include/Agc.hpp"
#include "prx/libSceAgc/Command/include/Packet.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include <array>
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

extern "C" {

int APS5_VABI sceAgcSuspendPointAndCheckStatus(void) {
    AgcDriverSuspendPoint_nid_postfix();
    return 0;
}

}
