#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace LibreSsl3 {

std::size_t Utf8SequenceLength(std::span<const unsigned char> bytes);
void AppendUtf8(std::vector<unsigned char>& output, std::uint32_t code);
std::optional<std::vector<unsigned char>> ToUtf8(std::span<const unsigned char> bytes, int type, bool rejectTrailingBytes);

} // namespace LibreSsl3
