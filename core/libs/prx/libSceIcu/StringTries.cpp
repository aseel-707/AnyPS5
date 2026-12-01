// Derived from icu4c/source/common/bytestrie.cpp and ucharstrie.cpp@84e1f26ea77152936e70d53178a816dbfbf69989 (ICU 68.2): BytesTrie and UCharsTrie.
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/bytestrie.cpp
// https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/ucharstrie.cpp
//
// The upstream files' notices, verbatim:
//   © 2016 and later: Unicode, Inc. and others.
//   License & terms of use: http://www.unicode.org/copyright.html
//   Copyright (C) 2010-2011, International Business Machines
//   Corporation and others.  All Rights Reserved.

#include "prx/libSceIcu/StringTries.hpp"
#include "prx/libSceIcu/Configuration.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include <cstddef>
#include <cstdint>

namespace {

constexpr std::int32_t TrieNoMatch = 0;
constexpr std::int32_t TrieNoValue = 1;
constexpr std::int32_t TrieFinalValue = 2;
constexpr std::int32_t TrieIntermediateValue = 3;

constexpr std::int32_t BytesMaxBranchLinear = 5;
constexpr std::int32_t BytesMinLinearMatch = 0x10;
constexpr std::int32_t BytesMaxLinearMatchLength = 0x10;
constexpr std::int32_t BytesMinValueLead = BytesMinLinearMatch + BytesMaxLinearMatchLength;
constexpr std::int32_t BytesValueIsFinal = 1;
constexpr std::int32_t BytesMinOneByteValueLead = BytesMinValueLead / 2;
constexpr std::int32_t BytesMaxOneByteValue = 0x40;
constexpr std::int32_t BytesMinTwoByteValueLead = BytesMinOneByteValueLead + BytesMaxOneByteValue + 1;
constexpr std::int32_t BytesMaxTwoByteValue = 0x1aff;
constexpr std::int32_t BytesMinThreeByteValueLead = BytesMinTwoByteValueLead + (BytesMaxTwoByteValue >> 8) + 1;
constexpr std::int32_t BytesFourByteValueLead = 0x7e;
constexpr std::int32_t BytesMinTwoByteDeltaLead = 0xc0;
constexpr std::int32_t BytesMinThreeByteDeltaLead = 0xf0;
constexpr std::int32_t BytesFourByteDeltaLead = 0xfe;

constexpr std::int32_t UCharsMaxBranchLinear = 5;
constexpr std::int32_t UCharsMinLinearMatch = 0x30;
constexpr std::int32_t UCharsMaxLinearMatchLength = 0x10;
constexpr std::int32_t UCharsMinValueLead = UCharsMinLinearMatch + UCharsMaxLinearMatchLength;
constexpr std::int32_t UCharsNodeTypeMask = UCharsMinValueLead - 1;
constexpr std::int32_t UCharsValueIsFinal = 0x8000;
constexpr std::int32_t UCharsMaxOneUnitValue = 0x3fff;
constexpr std::int32_t UCharsMinTwoUnitValueLead = UCharsMaxOneUnitValue + 1;
constexpr std::int32_t UCharsThreeUnitValueLead = 0x7fff;
constexpr std::int32_t UCharsMaxOneUnitNodeValue = 0xff;
constexpr std::int32_t UCharsMinTwoUnitNodeValueLead = UCharsMinValueLead + ((UCharsMaxOneUnitNodeValue + 1) << 6);
constexpr std::int32_t UCharsThreeUnitNodeValueLead = 0x7fc0;
constexpr std::int32_t UCharsMinTwoUnitDeltaLead = 0xfc00;
constexpr std::int32_t UCharsThreeUnitDeltaLead = 0xffff;

template <typename T>
T* Required(T* pointer) {
    if (!pointer) APS5_INVALID_ARG_EX;
    return pointer;
}

template <typename Fn>
Fn ReadVtableSlot(const void* object, std::size_t slotIndex) {
    std::uintptr_t vtable = 0;
    if (!GuestCopyIn_nid_no_patch(&vtable, object, sizeof(vtable)) || vtable == 0) APS5_INVALID_ARG_EX;
    Fn fn = nullptr;
    const auto* slot = reinterpret_cast<const void*>(vtable + slotIndex * sizeof(Fn));
    if (!GuestCopyIn_nid_no_patch(&fn, slot, sizeof(fn)) || !fn) APS5_INVALID_ARG_EX;
    return fn;
}

using ByteSinkAppendFn = void (APS5_VABI*)(Icu::ByteSink*, const char*, std::int32_t);
using AppendCodeUnitFn = std::int8_t (APS5_VABI*)(Icu::Appendable*, char16_t);
using ReserveCapacityFn = std::int8_t (APS5_VABI*)(Icu::Appendable*, std::int32_t);

std::int32_t BytesValueResult(std::int32_t node) {
    return TrieIntermediateValue - (node & BytesValueIsFinal);
}

const std::uint8_t* BytesSkipValue(const std::uint8_t* pos, std::int32_t leadByte) {
    if (leadByte >= (BytesMinTwoByteValueLead << 1)) {
        if (leadByte < (BytesMinThreeByteValueLead << 1)) {
            ++pos;
        } else if (leadByte < (BytesFourByteValueLead << 1)) {
            pos += 2;
        } else {
            pos += 3 + ((leadByte >> 1) & 1);
        }
    }
    return pos;
}

const std::uint8_t* BytesSkipValueWithLead(const std::uint8_t* pos) {
    std::int32_t leadByte = *pos++;
    return BytesSkipValue(pos, leadByte);
}

const std::uint8_t* BytesSkipDelta(const std::uint8_t* pos) {
    std::int32_t delta = *pos++;
    if (delta >= BytesMinTwoByteDeltaLead) {
        if (delta < BytesMinThreeByteDeltaLead) {
            ++pos;
        } else if (delta < BytesFourByteDeltaLead) {
            pos += 2;
        } else {
            pos += 3 + (delta & 1);
        }
    }
    return pos;
}

std::int32_t UCharsValueResult(std::int32_t node) {
    return TrieIntermediateValue - (node >> 15);
}

std::int32_t UCharsReadValue(const char16_t* pos, std::int32_t leadUnit) {
    if (leadUnit < UCharsMinTwoUnitValueLead) {
        return leadUnit;
    }
    if (leadUnit < UCharsThreeUnitValueLead) {
        return ((leadUnit - UCharsMinTwoUnitValueLead) << 16) | *pos;
    }
    return (static_cast<std::int32_t>(pos[0]) << 16) | pos[1];
}

const char16_t* UCharsSkipValue(const char16_t* pos, std::int32_t leadUnit) {
    if (leadUnit >= UCharsMinTwoUnitValueLead) {
        if (leadUnit < UCharsThreeUnitValueLead) {
            ++pos;
        } else {
            pos += 2;
        }
    }
    return pos;
}

const char16_t* UCharsSkipValueWithLead(const char16_t* pos) {
    std::int32_t leadUnit = *pos++;
    return UCharsSkipValue(pos, leadUnit & 0x7fff);
}

std::int32_t UCharsReadNodeValue(const char16_t* pos, std::int32_t leadUnit) {
    if (leadUnit < UCharsMinTwoUnitNodeValueLead) {
        return (leadUnit >> 6) - 1;
    }
    if (leadUnit < UCharsThreeUnitNodeValueLead) {
        return (((leadUnit & 0x7fc0) - UCharsMinTwoUnitNodeValueLead) << 10) | *pos;
    }
    return (static_cast<std::int32_t>(pos[0]) << 16) | pos[1];
}

const char16_t* UCharsSkipNodeValue(const char16_t* pos, std::int32_t leadUnit) {
    if (leadUnit >= UCharsMinTwoUnitNodeValueLead) {
        if (leadUnit < UCharsThreeUnitNodeValueLead) {
            ++pos;
        } else {
            pos += 2;
        }
    }
    return pos;
}

const char16_t* UCharsJumpByDelta(const char16_t* pos) {
    std::int32_t delta = *pos++;
    if (delta >= UCharsMinTwoUnitDeltaLead) {
        if (delta == UCharsThreeUnitDeltaLead) {
            delta = (static_cast<std::int32_t>(pos[0]) << 16) | pos[1];
            pos += 2;
        } else {
            delta = ((delta - UCharsMinTwoUnitDeltaLead) << 16) | *pos++;
        }
    }
    return pos + delta;
}

const char16_t* UCharsSkipDelta(const char16_t* pos) {
    std::int32_t delta = *pos++;
    if (delta >= UCharsMinTwoUnitDeltaLead) {
        if (delta == UCharsThreeUnitDeltaLead) {
            pos += 2;
        } else {
            ++pos;
        }
    }
    return pos;
}

std::int32_t UCharsFirst(Icu::UCharsTrie* self, std::int32_t uchar) {
    self->remainingMatchLength = -1;
    if (self->uchars == nullptr) {
        self->pos = nullptr;
        return TrieNoMatch;
    }
    return _ZN6icu_6810UCharsTrie8nextImplEPKDsi_nid_postfix(self, self->uchars, uchar);
}

bool TrieHasNext(std::int32_t result) {
    return (result & 1) != 0;
}

} // namespace

extern "C" {

void APS5_VABI _ZN6icu_689BytesTrieD2Ev_nid_postfix(Icu::BytesTrie* self) {
    Required(self);
    if (self->ownedArray != nullptr) {
        IcuReleaseMemory_nid_no_patch(self->ownedArray);
        self->ownedArray = nullptr;
    }
}

void APS5_VABI _ZN6icu_689BytesTrieD1Ev_nid_postfix(Icu::BytesTrie* self) {
    _ZN6icu_689BytesTrieD2Ev_nid_postfix(self);
}

std::int32_t APS5_VABI _ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(const std::uint8_t* pos, std::int32_t leadByte) {
    Required(pos);
    if (leadByte < BytesMinTwoByteValueLead) {
        return leadByte - BytesMinOneByteValueLead;
    }
    if (leadByte < BytesMinThreeByteValueLead) {
        return ((leadByte - BytesMinTwoByteValueLead) << 8) | *pos;
    }
    if (leadByte < BytesFourByteValueLead) {
        return ((leadByte - BytesMinThreeByteValueLead) << 16) | (static_cast<std::int32_t>(pos[0]) << 8) | pos[1];
    }
    if (leadByte == BytesFourByteValueLead) {
        return (static_cast<std::int32_t>(pos[0]) << 16) | (static_cast<std::int32_t>(pos[1]) << 8) | pos[2];
    }
    return (static_cast<std::int32_t>(pos[0]) << 24) |
        (static_cast<std::int32_t>(pos[1]) << 16) |
        (static_cast<std::int32_t>(pos[2]) << 8) |
        pos[3];
}

const std::uint8_t* APS5_VABI _ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(const std::uint8_t* pos) {
    Required(pos);
    std::int32_t delta = *pos++;
    if (delta < BytesMinTwoByteDeltaLead) {
    } else if (delta < BytesMinThreeByteDeltaLead) {
        delta = ((delta - BytesMinTwoByteDeltaLead) << 8) | *pos++;
    } else if (delta < BytesFourByteDeltaLead) {
        delta = ((delta - BytesMinThreeByteDeltaLead) << 16) | (static_cast<std::int32_t>(pos[0]) << 8) | pos[1];
        pos += 2;
    } else if (delta == BytesFourByteDeltaLead) {
        delta = (static_cast<std::int32_t>(pos[0]) << 16) | (static_cast<std::int32_t>(pos[1]) << 8) | pos[2];
        pos += 3;
    } else {
        delta = (static_cast<std::int32_t>(pos[0]) << 24) |
            (static_cast<std::int32_t>(pos[1]) << 16) |
            (static_cast<std::int32_t>(pos[2]) << 8) |
            pos[3];
        pos += 4;
    }
    return pos + delta;
}

std::int32_t APS5_VABI _ZNK6icu_689BytesTrie7currentEv_nid_postfix(const Icu::BytesTrie* self) {
    Required(self);
    const std::uint8_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    std::int32_t node = 0;
    return (self->remainingMatchLength < 0 && (node = *pos) >= BytesMinValueLead) ?
        BytesValueResult(node) : TrieNoValue;
}

std::int32_t APS5_VABI _ZN6icu_689BytesTrie10branchNextEPKhii_nid_postfix(
    Icu::BytesTrie* self, const std::uint8_t* pos, std::int32_t length, std::int32_t inByte) {
    Required(self);
    Required(pos);
    if (length == 0) {
        length = *pos++;
    }
    ++length;
    while (length > BytesMaxBranchLinear) {
        if (inByte < *pos++) {
            length >>= 1;
            pos = _ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(pos);
        } else {
            length = length - (length >> 1);
            pos = BytesSkipDelta(pos);
        }
    }
    do {
        if (inByte == *pos++) {
            std::int32_t result = 0;
            std::int32_t node = *pos;
            if ((node & BytesValueIsFinal) != 0) {
                result = TrieFinalValue;
            } else {
                ++pos;
                node >>= 1;
                std::int32_t delta = _ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(pos, node);
                pos = BytesSkipValue(pos, node << 1);
                pos += delta;
                node = *pos;
                result = node >= BytesMinValueLead ? BytesValueResult(node) : TrieNoValue;
            }
            self->pos = pos;
            return result;
        }
        --length;
        pos = BytesSkipValueWithLead(pos);
    } while (length > 1);
    if (inByte == *pos++) {
        self->pos = pos;
        std::int32_t node = *pos;
        return node >= BytesMinValueLead ? BytesValueResult(node) : TrieNoValue;
    }
    self->pos = nullptr;
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_689BytesTrie8nextImplEPKhi_nid_postfix(
    Icu::BytesTrie* self, const std::uint8_t* pos, std::int32_t inByte) {
    Required(self);
    Required(pos);
    for (;;) {
        std::int32_t node = *pos++;
        if (node < BytesMinLinearMatch) {
            return _ZN6icu_689BytesTrie10branchNextEPKhii_nid_postfix(self, pos, node, inByte);
        } else if (node < BytesMinValueLead) {
            std::int32_t length = node - BytesMinLinearMatch;
            if (inByte == *pos++) {
                self->remainingMatchLength = --length;
                self->pos = pos;
                return (length < 0 && (node = *pos) >= BytesMinValueLead) ?
                    BytesValueResult(node) : TrieNoValue;
            }
            break;
        } else if ((node & BytesValueIsFinal) != 0) {
            break;
        } else {
            pos = BytesSkipValue(pos, node);
        }
    }
    self->pos = nullptr;
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_689BytesTrie4nextEi_nid_postfix(Icu::BytesTrie* self, std::int32_t inByte) {
    Required(self);
    const std::uint8_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    if (inByte < 0) {
        inByte += 0x100;
    }
    std::int32_t length = self->remainingMatchLength;
    if (length >= 0) {
        if (inByte == *pos++) {
            self->remainingMatchLength = --length;
            self->pos = pos;
            std::int32_t node = 0;
            return (length < 0 && (node = *pos) >= BytesMinValueLead) ?
                BytesValueResult(node) : TrieNoValue;
        }
        self->pos = nullptr;
        return TrieNoMatch;
    }
    return _ZN6icu_689BytesTrie8nextImplEPKhi_nid_postfix(self, pos, inByte);
}

std::int32_t APS5_VABI _ZN6icu_689BytesTrie4nextEPKci_nid_postfix(Icu::BytesTrie* self, const char* s, std::int32_t sLength) {
    Required(self);
    if (sLength == 0 || (sLength < 0 && Required(s)[0] == 0)) {
        return _ZNK6icu_689BytesTrie7currentEv_nid_postfix(self);
    }
    Required(s);
    const std::uint8_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    std::int32_t length = self->remainingMatchLength;
    for (;;) {
        std::int32_t inByte = 0;
        if (sLength < 0) {
            for (;;) {
                inByte = static_cast<std::uint8_t>(*s++);
                if (inByte == 0) {
                    self->remainingMatchLength = length;
                    self->pos = pos;
                    std::int32_t node = 0;
                    return (length < 0 && (node = *pos) >= BytesMinValueLead) ?
                        BytesValueResult(node) : TrieNoValue;
                }
                if (length < 0) {
                    self->remainingMatchLength = length;
                    break;
                }
                if (inByte != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
            }
        } else {
            for (;;) {
                if (sLength == 0) {
                    self->remainingMatchLength = length;
                    self->pos = pos;
                    std::int32_t node = 0;
                    return (length < 0 && (node = *pos) >= BytesMinValueLead) ?
                        BytesValueResult(node) : TrieNoValue;
                }
                inByte = static_cast<std::uint8_t>(*s++);
                --sLength;
                if (length < 0) {
                    self->remainingMatchLength = length;
                    break;
                }
                if (inByte != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
            }
        }
        for (;;) {
            std::int32_t node = *pos++;
            if (node < BytesMinLinearMatch) {
                std::int32_t result = _ZN6icu_689BytesTrie10branchNextEPKhii_nid_postfix(self, pos, node, inByte);
                if (result == TrieNoMatch) {
                    return TrieNoMatch;
                }
                if (sLength < 0) {
                    inByte = static_cast<std::uint8_t>(*s++);
                    if (inByte == 0) {
                        return result;
                    }
                } else {
                    if (sLength == 0) {
                        return result;
                    }
                    inByte = static_cast<std::uint8_t>(*s++);
                    --sLength;
                }
                if (result == TrieFinalValue) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                pos = self->pos;
            } else if (node < BytesMinValueLead) {
                length = node - BytesMinLinearMatch;
                if (inByte != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
                break;
            } else if ((node & BytesValueIsFinal) != 0) {
                self->pos = nullptr;
                return TrieNoMatch;
            } else {
                pos = BytesSkipValue(pos, node);
            }
        }
    }
}

const std::uint8_t* APS5_VABI _ZN6icu_689BytesTrie25findUniqueValueFromBranchEPKhiaRi_nid_postfix(
    const std::uint8_t* pos, std::int32_t length, std::int8_t haveUniqueValue, std::int32_t* uniqueValue) {
    Required(pos);
    Required(uniqueValue);
    while (length > BytesMaxBranchLinear) {
        ++pos;
        if (_ZN6icu_689BytesTrie25findUniqueValueFromBranchEPKhiaRi_nid_postfix(
                _ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(pos), length >> 1, haveUniqueValue, uniqueValue) == nullptr) {
            return nullptr;
        }
        length = length - (length >> 1);
        pos = BytesSkipDelta(pos);
    }
    do {
        ++pos;
        std::int32_t node = *pos++;
        std::int8_t isFinal = static_cast<std::int8_t>(node & BytesValueIsFinal);
        std::int32_t value = _ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(pos, node >> 1);
        pos = BytesSkipValue(pos, node);
        if (isFinal != 0) {
            if (haveUniqueValue != 0) {
                if (value != *uniqueValue) {
                    return nullptr;
                }
            } else {
                *uniqueValue = value;
                haveUniqueValue = 1;
            }
        } else {
            if (!_ZN6icu_689BytesTrie15findUniqueValueEPKhaRi_nid_postfix(pos + value, haveUniqueValue, uniqueValue)) {
                return nullptr;
            }
            haveUniqueValue = 1;
        }
    } while (--length > 1);
    return pos + 1;
}

std::int8_t APS5_VABI _ZN6icu_689BytesTrie15findUniqueValueEPKhaRi_nid_postfix(
    const std::uint8_t* pos, std::int8_t haveUniqueValue, std::int32_t* uniqueValue) {
    Required(pos);
    Required(uniqueValue);
    for (;;) {
        std::int32_t node = *pos++;
        if (node < BytesMinLinearMatch) {
            if (node == 0) {
                node = *pos++;
            }
            pos = _ZN6icu_689BytesTrie25findUniqueValueFromBranchEPKhiaRi_nid_postfix(
                pos, node + 1, haveUniqueValue, uniqueValue);
            if (pos == nullptr) {
                return 0;
            }
            haveUniqueValue = 1;
        } else if (node < BytesMinValueLead) {
            pos += node - BytesMinLinearMatch + 1;
        } else {
            std::int8_t isFinal = static_cast<std::int8_t>(node & BytesValueIsFinal);
            std::int32_t value = _ZN6icu_689BytesTrie9readValueEPKhi_nid_postfix(pos, node >> 1);
            if (haveUniqueValue != 0) {
                if (value != *uniqueValue) {
                    return 0;
                }
            } else {
                *uniqueValue = value;
                haveUniqueValue = 1;
            }
            if (isFinal != 0) {
                return 1;
            }
            pos = BytesSkipValue(pos, node);
        }
    }
}

std::int32_t APS5_VABI _ZNK6icu_689BytesTrie12getNextBytesERNS_8ByteSinkE_nid_postfix(
    const Icu::BytesTrie* self, Icu::ByteSink* out) {
    Required(self);
    Required(out);
    const std::uint8_t* pos = self->pos;
    if (pos == nullptr) {
        return 0;
    }
    if (self->remainingMatchLength >= 0) {
        _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(out, *pos);
        return 1;
    }
    std::int32_t node = *pos++;
    if (node >= BytesMinValueLead) {
        if ((node & BytesValueIsFinal) != 0) {
            return 0;
        }
        pos = BytesSkipValue(pos, node);
        node = *pos++;
    }
    if (node < BytesMinLinearMatch) {
        if (node == 0) {
            node = *pos++;
        }
        _ZN6icu_689BytesTrie18getNextBranchBytesEPKhiRNS_8ByteSinkE_nid_postfix(pos, ++node, out);
        return node;
    }
    _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(out, *pos);
    return 1;
}

void APS5_VABI _ZN6icu_689BytesTrie18getNextBranchBytesEPKhiRNS_8ByteSinkE_nid_postfix(
    const std::uint8_t* pos, std::int32_t length, Icu::ByteSink* out) {
    Required(pos);
    Required(out);
    while (length > BytesMaxBranchLinear) {
        ++pos;
        _ZN6icu_689BytesTrie18getNextBranchBytesEPKhiRNS_8ByteSinkE_nid_postfix(
            _ZN6icu_689BytesTrie11jumpByDeltaEPKh_nid_postfix(pos), length >> 1, out);
        length = length - (length >> 1);
        pos = BytesSkipDelta(pos);
    }
    do {
        _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(out, *pos++);
        pos = BytesSkipValueWithLead(pos);
    } while (--length > 1);
    _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(out, *pos);
}

void APS5_VABI _ZN6icu_689BytesTrie6appendERNS_8ByteSinkEi_nid_postfix(Icu::ByteSink* out, std::int32_t c) {
    Required(out);
    char ch = static_cast<char>(c);
    auto append = ReadVtableSlot<ByteSinkAppendFn>(out, 2);
    append(out, &ch, 1);
}

void APS5_VABI _ZN6icu_6810UCharsTrieD2Ev_nid_postfix(Icu::UCharsTrie* self) {
    Required(self);
    if (self->ownedArray != nullptr) {
        IcuReleaseMemory_nid_no_patch(self->ownedArray);
        self->ownedArray = nullptr;
    }
}

void APS5_VABI _ZN6icu_6810UCharsTrieD1Ev_nid_postfix(Icu::UCharsTrie* self) {
    _ZN6icu_6810UCharsTrieD2Ev_nid_postfix(self);
}

std::int32_t APS5_VABI _ZNK6icu_6810UCharsTrie7currentEv_nid_postfix(const Icu::UCharsTrie* self) {
    Required(self);
    const char16_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    std::int32_t node = 0;
    return (self->remainingMatchLength < 0 && (node = *pos) >= UCharsMinValueLead) ?
        UCharsValueResult(node) : TrieNoValue;
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie17firstForCodePointEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t cp) {
    Required(self);
    if (cp <= 0xffff) {
        return UCharsFirst(self, cp);
    }
    if (TrieHasNext(UCharsFirst(self, static_cast<std::int32_t>((cp >> 10) + 0xd7c0)))) {
        return _ZN6icu_6810UCharsTrie4nextEi_nid_postfix(self, static_cast<std::int32_t>((cp & 0x3ff) | 0xdc00));
    }
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie16nextForCodePointEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t cp) {
    Required(self);
    if (cp <= 0xffff) {
        return _ZN6icu_6810UCharsTrie4nextEi_nid_postfix(self, cp);
    }
    if (TrieHasNext(_ZN6icu_6810UCharsTrie4nextEi_nid_postfix(self, static_cast<std::int32_t>((cp >> 10) + 0xd7c0)))) {
        return _ZN6icu_6810UCharsTrie4nextEi_nid_postfix(self, static_cast<std::int32_t>((cp & 0x3ff) | 0xdc00));
    }
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie10branchNextEPKDsii_nid_postfix(
    Icu::UCharsTrie* self, const char16_t* pos, std::int32_t length, std::int32_t uchar) {
    Required(self);
    Required(pos);
    if (length == 0) {
        length = *pos++;
    }
    ++length;
    while (length > UCharsMaxBranchLinear) {
        if (uchar < *pos++) {
            length >>= 1;
            pos = UCharsJumpByDelta(pos);
        } else {
            length = length - (length >> 1);
            pos = UCharsSkipDelta(pos);
        }
    }
    do {
        if (uchar == *pos++) {
            std::int32_t result = 0;
            std::int32_t node = *pos;
            if ((node & UCharsValueIsFinal) != 0) {
                result = TrieFinalValue;
            } else {
                ++pos;
                std::int32_t delta = UCharsReadValue(pos, node);
                pos = UCharsSkipValue(pos, node);
                pos += delta;
                node = *pos;
                result = node >= UCharsMinValueLead ? UCharsValueResult(node) : TrieNoValue;
            }
            self->pos = pos;
            return result;
        }
        --length;
        pos = UCharsSkipValueWithLead(pos);
    } while (length > 1);
    if (uchar == *pos++) {
        self->pos = pos;
        std::int32_t node = *pos;
        return node >= UCharsMinValueLead ? UCharsValueResult(node) : TrieNoValue;
    }
    self->pos = nullptr;
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie8nextImplEPKDsi_nid_postfix(
    Icu::UCharsTrie* self, const char16_t* pos, std::int32_t uchar) {
    Required(self);
    Required(pos);
    std::int32_t node = *pos++;
    for (;;) {
        if (node < UCharsMinLinearMatch) {
            return _ZN6icu_6810UCharsTrie10branchNextEPKDsii_nid_postfix(self, pos, node, uchar);
        } else if (node < UCharsMinValueLead) {
            std::int32_t length = node - UCharsMinLinearMatch;
            if (uchar == *pos++) {
                self->remainingMatchLength = --length;
                self->pos = pos;
                return (length < 0 && (node = *pos) >= UCharsMinValueLead) ?
                    UCharsValueResult(node) : TrieNoValue;
            }
            break;
        } else if ((node & UCharsValueIsFinal) != 0) {
            break;
        } else {
            pos = UCharsSkipNodeValue(pos, node);
            node &= UCharsNodeTypeMask;
        }
    }
    self->pos = nullptr;
    return TrieNoMatch;
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie4nextEi_nid_postfix(Icu::UCharsTrie* self, std::int32_t uchar) {
    Required(self);
    const char16_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    std::int32_t length = self->remainingMatchLength;
    if (length >= 0) {
        if (uchar == *pos++) {
            self->remainingMatchLength = --length;
            self->pos = pos;
            std::int32_t node = 0;
            return (length < 0 && (node = *pos) >= UCharsMinValueLead) ?
                UCharsValueResult(node) : TrieNoValue;
        }
        self->pos = nullptr;
        return TrieNoMatch;
    }
    return _ZN6icu_6810UCharsTrie8nextImplEPKDsi_nid_postfix(self, pos, uchar);
}

std::int32_t APS5_VABI _ZN6icu_6810UCharsTrie4nextENS_14ConstChar16PtrEi_nid_postfix(
    Icu::UCharsTrie* self, const Icu::ConstChar16Ptr* ptr, std::int32_t sLength) {
    Required(self);
    const char16_t* s = Required(ptr)->pointer;
    if (sLength == 0 || (sLength < 0 && Required(s)[0] == 0)) {
        return _ZNK6icu_6810UCharsTrie7currentEv_nid_postfix(self);
    }
    Required(s);
    const char16_t* pos = self->pos;
    if (pos == nullptr) {
        return TrieNoMatch;
    }
    std::int32_t length = self->remainingMatchLength;
    for (;;) {
        std::int32_t uchar = 0;
        if (sLength < 0) {
            for (;;) {
                if ((uchar = *s++) == 0) {
                    self->remainingMatchLength = length;
                    self->pos = pos;
                    std::int32_t node = 0;
                    return (length < 0 && (node = *pos) >= UCharsMinValueLead) ?
                        UCharsValueResult(node) : TrieNoValue;
                }
                if (length < 0) {
                    self->remainingMatchLength = length;
                    break;
                }
                if (uchar != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
            }
        } else {
            for (;;) {
                if (sLength == 0) {
                    self->remainingMatchLength = length;
                    self->pos = pos;
                    std::int32_t node = 0;
                    return (length < 0 && (node = *pos) >= UCharsMinValueLead) ?
                        UCharsValueResult(node) : TrieNoValue;
                }
                uchar = *s++;
                --sLength;
                if (length < 0) {
                    self->remainingMatchLength = length;
                    break;
                }
                if (uchar != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
            }
        }
        std::int32_t node = *pos++;
        for (;;) {
            if (node < UCharsMinLinearMatch) {
                std::int32_t result = _ZN6icu_6810UCharsTrie10branchNextEPKDsii_nid_postfix(self, pos, node, uchar);
                if (result == TrieNoMatch) {
                    return TrieNoMatch;
                }
                if (sLength < 0) {
                    if ((uchar = *s++) == 0) {
                        return result;
                    }
                } else {
                    if (sLength == 0) {
                        return result;
                    }
                    uchar = *s++;
                    --sLength;
                }
                if (result == TrieFinalValue) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                pos = self->pos;
                node = *pos++;
            } else if (node < UCharsMinValueLead) {
                length = node - UCharsMinLinearMatch;
                if (uchar != *pos) {
                    self->pos = nullptr;
                    return TrieNoMatch;
                }
                ++pos;
                --length;
                break;
            } else if ((node & UCharsValueIsFinal) != 0) {
                self->pos = nullptr;
                return TrieNoMatch;
            } else {
                pos = UCharsSkipNodeValue(pos, node);
                node &= UCharsNodeTypeMask;
            }
        }
    }
}

const char16_t* APS5_VABI _ZN6icu_6810UCharsTrie25findUniqueValueFromBranchEPKDsiaRi_nid_postfix(
    const char16_t* pos, std::int32_t length, std::int8_t haveUniqueValue, std::int32_t* uniqueValue) {
    Required(pos);
    Required(uniqueValue);
    while (length > UCharsMaxBranchLinear) {
        ++pos;
        if (_ZN6icu_6810UCharsTrie25findUniqueValueFromBranchEPKDsiaRi_nid_postfix(
                UCharsJumpByDelta(pos), length >> 1, haveUniqueValue, uniqueValue) == nullptr) {
            return nullptr;
        }
        length = length - (length >> 1);
        pos = UCharsSkipDelta(pos);
    }
    do {
        ++pos;
        std::int32_t node = *pos++;
        std::int8_t isFinal = static_cast<std::int8_t>(node >> 15);
        node &= 0x7fff;
        std::int32_t value = UCharsReadValue(pos, node);
        pos = UCharsSkipValue(pos, node);
        if (isFinal != 0) {
            if (haveUniqueValue != 0) {
                if (value != *uniqueValue) {
                    return nullptr;
                }
            } else {
                *uniqueValue = value;
                haveUniqueValue = 1;
            }
        } else {
            if (!_ZN6icu_6810UCharsTrie15findUniqueValueEPKDsaRi_nid_postfix(pos + value, haveUniqueValue, uniqueValue)) {
                return nullptr;
            }
            haveUniqueValue = 1;
        }
    } while (--length > 1);
    return pos + 1;
}

std::int8_t APS5_VABI _ZN6icu_6810UCharsTrie15findUniqueValueEPKDsaRi_nid_postfix(
    const char16_t* pos, std::int8_t haveUniqueValue, std::int32_t* uniqueValue) {
    Required(pos);
    Required(uniqueValue);
    std::int32_t node = *pos++;
    for (;;) {
        if (node < UCharsMinLinearMatch) {
            if (node == 0) {
                node = *pos++;
            }
            pos = _ZN6icu_6810UCharsTrie25findUniqueValueFromBranchEPKDsiaRi_nid_postfix(
                pos, node + 1, haveUniqueValue, uniqueValue);
            if (pos == nullptr) {
                return 0;
            }
            haveUniqueValue = 1;
            node = *pos++;
        } else if (node < UCharsMinValueLead) {
            pos += node - UCharsMinLinearMatch + 1;
            node = *pos++;
        } else {
            std::int8_t isFinal = static_cast<std::int8_t>(node >> 15);
            std::int32_t value = isFinal != 0 ?
                UCharsReadValue(pos, node & 0x7fff) :
                UCharsReadNodeValue(pos, node);
            if (haveUniqueValue != 0) {
                if (value != *uniqueValue) {
                    return 0;
                }
            } else {
                *uniqueValue = value;
                haveUniqueValue = 1;
            }
            if (isFinal != 0) {
                return 1;
            }
            pos = UCharsSkipNodeValue(pos, node);
            node &= UCharsNodeTypeMask;
        }
    }
}

std::int32_t APS5_VABI _ZNK6icu_6810UCharsTrie13getNextUCharsERNS_10AppendableE_nid_postfix(
    const Icu::UCharsTrie* self, Icu::Appendable* out) {
    Required(self);
    Required(out);
    const char16_t* pos = self->pos;
    if (pos == nullptr) {
        return 0;
    }
    if (self->remainingMatchLength >= 0) {
        auto appendUnit = ReadVtableSlot<AppendCodeUnitFn>(out, 3);
        appendUnit(out, *pos);
        return 1;
    }
    std::int32_t node = *pos++;
    if (node >= UCharsMinValueLead) {
        if ((node & UCharsValueIsFinal) != 0) {
            return 0;
        }
        pos = UCharsSkipNodeValue(pos, node);
        node &= UCharsNodeTypeMask;
    }
    if (node < UCharsMinLinearMatch) {
        if (node == 0) {
            node = *pos++;
        }
        auto reserve = ReadVtableSlot<ReserveCapacityFn>(out, 6);
        reserve(out, ++node);
        _ZN6icu_6810UCharsTrie19getNextBranchUCharsEPKDsiRNS_10AppendableE_nid_postfix(pos, node, out);
        return node;
    }
    auto appendUnit = ReadVtableSlot<AppendCodeUnitFn>(out, 3);
    appendUnit(out, *pos);
    return 1;
}

void APS5_VABI _ZN6icu_6810UCharsTrie19getNextBranchUCharsEPKDsiRNS_10AppendableE_nid_postfix(
    const char16_t* pos, std::int32_t length, Icu::Appendable* out) {
    Required(pos);
    Required(out);
    while (length > UCharsMaxBranchLinear) {
        ++pos;
        _ZN6icu_6810UCharsTrie19getNextBranchUCharsEPKDsiRNS_10AppendableE_nid_postfix(
            UCharsJumpByDelta(pos), length >> 1, out);
        length = length - (length >> 1);
        pos = UCharsSkipDelta(pos);
    }
    auto appendUnit = ReadVtableSlot<AppendCodeUnitFn>(out, 3);
    do {
        appendUnit(out, *pos++);
        pos = UCharsSkipValueWithLead(pos);
    } while (--length > 1);
    appendUnit(out, *pos);
}

}
