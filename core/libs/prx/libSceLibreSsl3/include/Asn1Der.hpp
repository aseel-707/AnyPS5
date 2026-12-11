#pragma once

#include "prx/libSceLibreSsl3/include/Api.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace LibreSsl3 {

struct Tlv {
    unsigned char tag;
    std::span<const unsigned char> content;
    std::span<const unsigned char> encoded;
};

enum class HighTagPolicy {
    Ignore,
    Reject,
    Decode,
    ThrowNotImplemented,
};

struct TlvPolicy {
    bool reportErrors = true;
    bool strictDerLength = true;
    bool rejectReservedLengthCount = false;
    bool capLengthAtInt64Max = false;
    bool checkSequenceNotConstructed = true;
    std::size_t maxLengthBytes = sizeof(std::size_t);
    int headerErrorReason = 102;
    HighTagPolicy highTag = HighTagPolicy::Ignore;
    const char* highTagNotImplemented = nullptr;
    const char* indefiniteLengthNotImplemented = nullptr;
};

struct NewObjectOptions {
    bool checkLengthOverflow = true;
    bool reportDataAllocationError = true;
};

void AppendLength(std::vector<unsigned char>& output, std::size_t length);
void AppendTlv(std::vector<unsigned char>& output, unsigned char tag, std::span<const unsigned char> content);
bool IsObjectEncoding(std::span<const unsigned char> content, bool rejectZeroAfterWrap = false);
Asn1Object_nid_no_patch* NewObject(std::span<const unsigned char> content, NewObjectOptions options = {});
bool ReadTlv(std::span<const unsigned char>& input, Tlv& value, const TlvPolicy& policy);
bool Next(std::span<const unsigned char>& input, unsigned char tag, Tlv& value, const TlvPolicy& policy);

} // namespace LibreSsl3
