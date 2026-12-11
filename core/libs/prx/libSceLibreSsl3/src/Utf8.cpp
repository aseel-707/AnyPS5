#include "prx/libSceLibreSsl3/include/Utf8.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace {

constexpr int Asn1Library = 13;
constexpr int AnyFunction = 0xfff;
constexpr int IllegalCharacters = 124;
constexpr int InvalidBmpStringLength = 129;
constexpr int InvalidUniversalStringLength = 133;
constexpr int InvalidUtf8String = 134;

constexpr int Utf8StringType = 12;
constexpr int UniversalStringType = 28;
constexpr int BmpStringType = 30;
constexpr std::uint32_t UnicodeMax = 0x10ffff;

void PutAsn1Error(int reason) {
    LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, reason);
}

bool IsSurrogate(std::uint32_t value) {
    return value >= 0xd800 && value <= 0xdfff;
}

} // namespace

namespace LibreSsl3 {

std::size_t Utf8SequenceLength(std::span<const unsigned char> bytes) {
    const unsigned char lead = bytes.front();
    if (lead < 0x80) return 1;
    std::size_t length = 0;
    std::uint32_t minimum = 0;
    std::uint32_t value = 0;
    if (lead >= 0xc2 && lead <= 0xdf) {
        length = 2;
        minimum = 0x80;
        value = lead & 0x1f;
    } else if ((lead & 0xf0) == 0xe0) {
        length = 3;
        minimum = 0x800;
        value = lead & 0x0f;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        length = 4;
        minimum = 0x10000;
        value = lead & 0x07;
    } else {
        return 0;
    }
    if (bytes.size() < length) return 0;
    for (std::size_t index = 1; index < length; ++index) {
        if ((bytes[index] & 0xc0) != 0x80) return 0;
        value = (value << 6) | (bytes[index] & 0x3f);
    }
    if (value < minimum || value > UnicodeMax || IsSurrogate(value)) return 0;
    return length;
}

void AppendUtf8(std::vector<unsigned char>& output, std::uint32_t code) {
    if (code <= 0x7f) {
        output.push_back(static_cast<unsigned char>(code));
    } else if (code <= 0x7ff) {
        output.push_back(static_cast<unsigned char>(0xc0 | (code >> 6)));
        output.push_back(static_cast<unsigned char>(0x80 | (code & 0x3f)));
    } else if (code <= 0xffff) {
        output.push_back(static_cast<unsigned char>(0xe0 | (code >> 12)));
        output.push_back(static_cast<unsigned char>(0x80 | ((code >> 6) & 0x3f)));
        output.push_back(static_cast<unsigned char>(0x80 | (code & 0x3f)));
    } else {
        output.push_back(static_cast<unsigned char>(0xf0 | (code >> 18)));
        output.push_back(static_cast<unsigned char>(0x80 | ((code >> 12) & 0x3f)));
        output.push_back(static_cast<unsigned char>(0x80 | ((code >> 6) & 0x3f)));
        output.push_back(static_cast<unsigned char>(0x80 | (code & 0x3f)));
    }
}

std::optional<std::vector<unsigned char>> ToUtf8(std::span<const unsigned char> bytes, int type, bool rejectTrailingBytes) {
    if (type == Utf8StringType) {
        for (std::size_t index = 0; index < bytes.size();) {
            const std::size_t length = Utf8SequenceLength(bytes.subspan(index));
            if (length == 0) {
                PutAsn1Error(InvalidUtf8String);
                return std::nullopt;
            }
            index += length;
        }
        return std::vector<unsigned char>(bytes.begin(), bytes.end());
    }
    std::vector<unsigned char> converted;
    converted.reserve(bytes.size());
    if (type == BmpStringType || type == UniversalStringType) {
        const std::size_t width = type == BmpStringType ? 2 : 4;
        if (rejectTrailingBytes && bytes.size() % width != 0) {
            PutAsn1Error(width == 2 ? InvalidBmpStringLength : InvalidUniversalStringLength);
            return std::nullopt;
        }
        for (std::size_t index = 0; index + width <= bytes.size(); index += width) {
            std::uint32_t code = 0;
            for (std::size_t byte = 0; byte < width; ++byte) code = (code << 8) | bytes[index + byte];
            if (code > UnicodeMax || IsSurrogate(code)) {
                PutAsn1Error(IllegalCharacters);
                return std::nullopt;
            }
            AppendUtf8(converted, code);
        }
        return converted;
    }
    for (const unsigned char character : bytes) AppendUtf8(converted, character);
    return converted;
}

} // namespace LibreSsl3
