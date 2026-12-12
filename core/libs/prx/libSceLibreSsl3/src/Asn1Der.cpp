#include "prx/libSceLibreSsl3/include/Asn1Der.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace {

constexpr int Asn1Library = 13;
constexpr int AnyFunction = 0xfff;
constexpr int MallocFailure = 65;
constexpr int BadObjectHeader = 102;
constexpr int SequenceNotConstructed = 149;
constexpr int TooLong = 155;
constexpr int WrongTag = 168;
constexpr int InvalidObjectEncoding = 216;

constexpr int ObjectDynamic = 0x01;
constexpr int ObjectDynamicData = 0x08;

constexpr unsigned char ConstructedFlag = 0x20;
constexpr unsigned char TagNumberMask = 0x1f;
constexpr unsigned char SequenceTag = 0x30;
constexpr std::uint64_t MaxTagNumberBeforeShift = std::numeric_limits<std::int32_t>::max() >> 7;
constexpr std::uint64_t MaxInt64Length = std::numeric_limits<std::int64_t>::max();

void PutAsn1Error(int reason) {
    LibreSslPutError_nid_no_patch(Asn1Library, AnyFunction, reason);
}

bool FailHeader(const LibreSsl3::TlvPolicy& policy, int reason) {
    if (policy.reportErrors) PutAsn1Error(reason);
    return false;
}

} // namespace

namespace LibreSsl3 {

void AppendLength(std::vector<unsigned char>& output, std::size_t length) {
    if (length < 0x80) {
        output.push_back(static_cast<unsigned char>(length));
        return;
    }
    std::array<unsigned char, sizeof(std::size_t)> bytes{};
    std::size_t count = 0;
    for (std::size_t remaining = length; remaining != 0; remaining >>= 8)
        bytes[count++] = static_cast<unsigned char>(remaining & 0xff);
    output.push_back(static_cast<unsigned char>(0x80 | count));
    while (count != 0) output.push_back(bytes[--count]);
}

void AppendTlv(std::vector<unsigned char>& output, unsigned char tag, std::span<const unsigned char> content) {
    output.push_back(tag);
    AppendLength(output, content.size());
    output.insert(output.end(), content.begin(), content.end());
}

bool IsObjectEncoding(std::span<const unsigned char> content, bool rejectZeroAfterWrap) {
    if (content.empty() || (content.back() & 0x80)) return false;
    if (rejectZeroAfterWrap) {
        std::size_t position = 0;
        while (position < content.size()) {
            std::uint64_t arc = 0;
            unsigned char value = 0;
            do {
                if (position == content.size()) return false;
                value = content[position++];
                if (arc == 0 && value == 0x80) return false;
                arc = (arc << 7) | (value & 0x7f);
            } while (value & 0x80);
        }
        return true;
    }
    bool first = true;
    for (const unsigned char byte : content) {
        if (first && byte == 0x80) return false;
        first = !(byte & 0x80);
    }
    return true;
}

Asn1Object_nid_no_patch* NewObject(std::span<const unsigned char> content, NewObjectOptions options) {
    if (!IsObjectEncoding(content)) {
        PutAsn1Error(InvalidObjectEncoding);
        return nullptr;
    }
    if (options.checkLengthOverflow && content.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        PutAsn1Error(TooLong);
        return nullptr;
    }
    auto* data = static_cast<unsigned char*>(malloc_nid_postfix(content.size()));
    if (!data) {
        if (options.reportDataAllocationError) PutAsn1Error(MallocFailure);
        return nullptr;
    }
    std::memcpy(data, content.data(), content.size());
    auto* object = static_cast<Asn1Object_nid_no_patch*>(calloc_nid_postfix(1, sizeof(Asn1Object_nid_no_patch)));
    if (!object) {
        free_nid_postfix(data);
        PutAsn1Error(MallocFailure);
        return nullptr;
    }
    object->length = static_cast<int>(content.size());
    object->data = data;
    object->flags = ObjectDynamic | ObjectDynamicData;
    return object;
}

bool ReadTlv(std::span<const unsigned char>& input, Tlv& value, const TlvPolicy& policy) {
    if (input.empty()) return FailHeader(policy, policy.headerErrorReason);
    const unsigned char identifier = input[0];
    unsigned char tag = identifier;
    std::size_t offset = 1;
    if ((identifier & TagNumberMask) == TagNumberMask) {
        if (policy.highTag == HighTagPolicy::Reject) {
            return FailHeader(policy, policy.headerErrorReason);
        }
        if (policy.highTag == HighTagPolicy::ThrowNotImplemented) {
            if (input.size() < 2) return FailHeader(policy, policy.headerErrorReason);
            NotImplemented_nid_no_patch(policy.highTagNotImplemented);
        }
        if (policy.highTag == HighTagPolicy::Decode) {
            std::uint64_t number = 0;
            for (;;) {
                if (offset == input.size()) return FailHeader(policy, policy.headerErrorReason);
                const unsigned char octet = input[offset++];
                number = (number << 7) | (octet & 0x7f);
                if (!(octet & 0x80)) break;
                if (number > MaxTagNumberBeforeShift) return FailHeader(policy, policy.headerErrorReason);
            }
            if (number < TagNumberMask)
                tag = static_cast<unsigned char>((identifier & ~TagNumberMask) | number);
        }
    }
    if (offset >= input.size()) return FailHeader(policy, policy.headerErrorReason);
    const unsigned char first = input[offset++];
    std::uint64_t length = first;
    if (first == 0x80) {
        if (policy.indefiniteLengthNotImplemented)
            NotImplemented_nid_no_patch(policy.indefiniteLengthNotImplemented);
        if (policy.highTag == HighTagPolicy::Decode && (identifier & ConstructedFlag))
            return FailHeader(policy, BadObjectHeader);
        return FailHeader(policy, policy.headerErrorReason);
    }
    if (first & 0x80) {
        std::size_t count = first & 0x7f;
        if (policy.rejectReservedLengthCount && count == 0x7f)
            return FailHeader(policy, policy.headerErrorReason);
        if (policy.strictDerLength) {
            if (count == 0 || count > policy.maxLengthBytes || input.size() - offset < count || input[offset] == 0)
                return FailHeader(policy, policy.headerErrorReason);
            length = 0;
            for (std::size_t index = 0; index < count; ++index)
                length = (length << 8) | input[offset++];
            if (length < 0x80) return FailHeader(policy, policy.headerErrorReason);
        } else {
            if (input.size() - offset < count) return FailHeader(policy, policy.headerErrorReason);
            while (count != 0 && input[offset] == 0) {
                ++offset;
                --count;
            }
            if (count > policy.maxLengthBytes) return FailHeader(policy, policy.headerErrorReason);
            length = 0;
            for (; count != 0; --count) length = (length << 8) | input[offset++];
        }
        if (policy.capLengthAtInt64Max && length > MaxInt64Length)
            return FailHeader(policy, policy.headerErrorReason);
    }
    if (length > input.size() - offset) return FailHeader(policy, TooLong);
    const auto contentLength = static_cast<std::size_t>(length);
    value.tag = tag;
    value.content = input.subspan(offset, contentLength);
    value.encoded = input.first(offset + contentLength);
    input = input.subspan(offset + contentLength);
    return true;
}

bool Next(std::span<const unsigned char>& input, unsigned char tag, Tlv& value, const TlvPolicy& policy) {
    if (!ReadTlv(input, value, policy)) return false;
    if (value.tag == tag) return true;
    if (policy.reportErrors) {
        if (policy.checkSequenceNotConstructed && tag == SequenceTag && (value.tag & TagNumberMask) == 0x10 &&
            (value.tag & ConstructedFlag) == 0) {
            PutAsn1Error(SequenceNotConstructed);
        } else {
            PutAsn1Error(WrongTag);
        }
    }
    return false;
}

} // namespace LibreSsl3
