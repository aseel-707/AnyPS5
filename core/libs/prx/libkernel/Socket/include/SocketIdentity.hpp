#pragma once
#include <cstdint>
#include <optional>
#include <utility>

namespace GuestSockets {

using NativeSocketKey = std::pair<std::uint64_t, std::uint64_t>;

#ifndef _WIN32
std::optional<NativeSocketKey> NativeSocketIdentity(int native);
#endif

}
