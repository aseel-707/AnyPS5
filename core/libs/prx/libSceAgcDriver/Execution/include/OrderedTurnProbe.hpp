#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_ORDEREDTURNPROBE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_ORDEREDTURNPROBE_HPP

#include <cstdint>

namespace AgcDriver {

class VulkanDevice;

constexpr std::uint32_t OrderedTurnReads = 1000000;

std::uint32_t DispatchOrderedTurnProbe(VulkanDevice& device, std::uint32_t turnReads);

}

#endif
