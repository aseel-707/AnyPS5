// Derived from Source/JavaScriptCore/yarr/YarrPattern.cpp@c55364d53f971f63a709976f168d932d558b8909
/*
 * Copyright (C) 2009, 2013-2017 Apple Inc. All rights reserved.
 * Copyright (C) 2010 Peter Varga (pvarga@inf.u-szeged.hu), University of Szeged
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "prx/libSceJsc/include/YarrPatternExports.hpp"
#include "prx/libSceJsc/src/WtfFastMalloc.hpp"
#include "prx/libSceJsc/src/YarrRegExpEngine.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" {
#include "libregexp.h"
}

namespace {

using Jsc::WtfAbi::StringImpl;
using Jsc::WtfAbi::StringImplFlag8Bit;
using EngineState = Jsc::YarrEngine::State;
using Jsc::YarrAbi::BytecodePattern;
using Jsc::YarrAbi::BytecodePatternPtr;
using Jsc::YarrAbi::ErrorCode;
using Jsc::YarrAbi::OffsetNoMatch;
using Jsc::YarrAbi::OptionSetPatternFlags;
using Jsc::YarrAbi::PatternFlags;
using Jsc::YarrAbi::StringReference;
using Jsc::YarrAbi::YarrPattern;
using Jsc::YarrAbi::YarrPatternBitContainsBOL;
using Jsc::YarrAbi::YarrPatternBitContainsBackreferences;

constexpr std::uint8_t ValidPatternFlagMask =
    static_cast<std::uint8_t>(PatternFlags::Global)
    | static_cast<std::uint8_t>(PatternFlags::IgnoreCase)
    | static_cast<std::uint8_t>(PatternFlags::Multiline)
    | static_cast<std::uint8_t>(PatternFlags::Sticky)
    | static_cast<std::uint8_t>(PatternFlags::Unicode)
    | static_cast<std::uint8_t>(PatternFlags::DotAll);

constexpr unsigned MaxPatternLength = 1u << 20;
constexpr std::size_t MaxGuestStringCopyBytes = 64u * 1024u * 1024u;

struct NamedGroupHashEntry {
    StringImpl* key;
    std::uint32_t value;
    std::uint32_t padding;
};

static_assert(sizeof(NamedGroupHashEntry) == 16);
static_assert(offsetof(NamedGroupHashEntry, key) == 0);
static_assert(offsetof(NamedGroupHashEntry, value) == 8);

struct GuestAllocator {
    void* (*allocate)(std::size_t) = nullptr;
    void (*deallocate)(void*) = nullptr;

    void* Allocate(std::size_t size) const {
        void* ptr = allocate ? allocate(size) : malloc_nid_postfix(size);
        if (!ptr) throw std::bad_alloc();
        return ptr;
    }

    void Deallocate(void* ptr) const {
        if (!ptr) return;
        if (deallocate) deallocate(ptr);
        else free_nid_postfix(ptr);
    }
};

GuestAllocator ResolveGuestAllocator() {
    const auto* fast = Jsc::WtfAbi::RegisteredFastMalloc();
    if (fast && fast->allocate && fast->deallocate) {
        return GuestAllocator{fast->allocate, fast->deallocate};
    }
    return GuestAllocator{nullptr, nullptr};
}

struct NamedCaptureStorage {
    GuestAllocator allocator;
    std::vector<StringImpl*> strings;
    StringImpl** vectorBuffer = nullptr;
    void* hashTableRaw = nullptr;

    void Release() {
        if (hashTableRaw) {
            allocator.Deallocate(hashTableRaw);
            hashTableRaw = nullptr;
        }
        if (vectorBuffer) {
            allocator.Deallocate(vectorBuffer);
            vectorBuffer = nullptr;
        }
        for (StringImpl* str : strings) {
            allocator.Deallocate(str);
        }
        strings.clear();
    }
};

struct OwnedUnits {
    std::vector<std::uint8_t> bytes;
    std::vector<char16_t> wide;
    unsigned length = 0;
    bool is8Bit = true;
    bool isNull = false;

    char16_t At(unsigned index) const {
        return is8Bit ? static_cast<char16_t>(bytes[index]) : wide[index];
    }

    const std::uint8_t* RawData() const {
        static const std::uint8_t empty[2] = {};
        if (length == 0) return empty;
        return is8Bit ? bytes.data() : reinterpret_cast<const std::uint8_t*>(wide.data());
    }
};

struct CompiledBytecode {
    std::vector<std::uint8_t> bytecode;
    std::uint32_t numSubpatterns = 0;
    OptionSetPatternFlags flags{};
    ErrorCode errorCode = ErrorCode::NoError;
};

struct PatternEntry {
    std::shared_ptr<CompiledBytecode> compiled;
    NamedCaptureStorage namedCaptures;
};

struct PatternRegistry {
    std::mutex mutex;
    std::unordered_map<const YarrPattern*, PatternEntry> patterns;
    std::unordered_map<const BytecodePattern*, std::shared_ptr<CompiledBytecode>> bytecodes;
};

PatternRegistry& Registry() {
    static PatternRegistry registry;
    return registry;
}

void RequireGuestCopy(bool copied, int savedErrno, const char* message) {
    errno = savedErrno;
    if (!copied) throw std::invalid_argument(message);
}

struct GuestStringHeader {
    const void* data = nullptr;
    unsigned length = 0;
    bool is8Bit = true;
    bool isNull = false;
};

GuestStringHeader ReadGuestStringHeader(const StringReference* reference, const char* context) {
    if (!reference) throw std::invalid_argument(std::string(context) + ": null string reference");
    const int savedErrno = errno;
    StringReference localReference{};
    RequireGuestCopy(GuestCopyIn_nid_no_patch(&localReference, reference, sizeof(localReference)), savedErrno,
        (std::string(context) + ": unreadable string reference").c_str());
    if (!localReference.impl) {
        errno = savedErrno;
        return GuestStringHeader{nullptr, 0, true, true};
    }
    StringImpl impl{};
    RequireGuestCopy(GuestCopyIn_nid_no_patch(&impl, localReference.impl, sizeof(impl)), savedErrno,
        (std::string(context) + ": unreadable StringImpl").c_str());
    if (impl.length != 0 && !impl.data) {
        errno = savedErrno;
        throw std::invalid_argument(std::string(context) + ": string with null characters and a nonzero length");
    }
    errno = savedErrno;
    return GuestStringHeader{impl.data, impl.length, (impl.hashAndFlags & StringImplFlag8Bit) != 0, false};
}

OwnedUnits CopyGuestStringUnits(const GuestStringHeader& header, const char* context) {
    OwnedUnits result;
    result.is8Bit = header.is8Bit;
    result.isNull = header.isNull;
    if (header.length == 0) return result;
    const std::size_t byteLength = static_cast<std::size_t>(header.length) * (header.is8Bit ? 1u : sizeof(char16_t));
    if (header.length > static_cast<unsigned>(INT_MAX) || byteLength > MaxGuestStringCopyBytes) {
        throw std::length_error(std::string(context) + ": string exceeds host copy budget");
    }
    const int savedErrno = errno;
    RequireGuestCopy(GuestReadable_nid_no_patch(header.data, byteLength), savedErrno,
        (std::string(context) + (header.is8Bit ? ": unreadable 8-bit string data" : ": unreadable 16-bit string data")).c_str());
    result.length = header.length;
    if (result.is8Bit) {
        result.bytes.resize(header.length);
        RequireGuestCopy(GuestCopyIn_nid_no_patch(result.bytes.data(), header.data, byteLength), savedErrno,
            (std::string(context) + ": unreadable 8-bit string data").c_str());
    } else {
        result.wide.resize(header.length);
        RequireGuestCopy(GuestCopyIn_nid_no_patch(result.wide.data(), header.data, byteLength), savedErrno,
            (std::string(context) + ": unreadable 16-bit string data").c_str());
    }
    errno = savedErrno;
    return result;
}

int HexValue(char16_t unit) {
    if (unit >= u'0' && unit <= u'9') return unit - u'0';
    if (unit >= u'a' && unit <= u'f') return unit - u'a' + 10;
    if (unit >= u'A' && unit <= u'F') return unit - u'A' + 10;
    return -1;
}

bool ReadEscape(const OwnedUnits& pattern, unsigned& index, unsigned end, char32_t& codePoint) {
    if (index + 1 >= end || pattern.At(index) != u'\\' || pattern.At(index + 1) != u'u') return false;
    unsigned cursor = index + 2;
    char32_t value = 0;
    if (cursor < end && pattern.At(cursor) == u'{') {
        unsigned digits = 0;
        for (++cursor; cursor < end && pattern.At(cursor) != u'}'; ++cursor, ++digits) {
            const int digit = HexValue(pattern.At(cursor));
            if (digit < 0) return false;
            value = value * 16 + static_cast<char32_t>(digit);
            if (value > 0x10FFFF) return false;
        }
        if (!digits || cursor >= end) return false;
        ++cursor;
    } else {
        if (cursor + 4 > end) return false;
        for (unsigned digits = 0; digits < 4; ++digits, ++cursor) {
            const int digit = HexValue(pattern.At(cursor));
            if (digit < 0) return false;
            value = value * 16 + static_cast<char32_t>(digit);
        }
    }
    index = cursor;
    codePoint = value;
    return true;
}

std::u16string GroupName(const OwnedUnits& pattern, unsigned begin, unsigned end) {
    std::u16string name;
    unsigned index = begin;
    while (index < end) {
        char32_t codePoint = 0;
        if (!ReadEscape(pattern, index, end, codePoint)) codePoint = pattern.At(index++);
        if (codePoint > 0xFFFF) {
            const char32_t adjusted = codePoint - 0x10000;
            name.push_back(static_cast<char16_t>(0xD800 + (adjusted >> 10)));
            name.push_back(static_cast<char16_t>(0xDC00 + (adjusted & 0x3FF)));
        } else {
            name.push_back(static_cast<char16_t>(codePoint));
        }
    }
    return name;
}

struct NamedCapture {
    std::uint32_t parenIndex = 0;
    std::u16string name;
};

struct PatternScanResult {
    ErrorCode error = ErrorCode::NoError;
    bool containsBOL = false;
    bool containsBackreferences = false;
    std::vector<NamedCapture> namedCaptures;
};

PatternScanResult ScanPattern(const OwnedUnits& pattern) {
    PatternScanResult result;
    std::unordered_set<std::u16string> seenNames;
    std::uint32_t parenIndex = 0;
    bool inClass = false;
    bool noClosingAngle = false;
    for (unsigned index = 0; index < pattern.length; ++index) {
        const char16_t unit = pattern.At(index);
        if (unit == u'\\') {
            if (index + 1 < pattern.length) {
                const char16_t next = pattern.At(index + 1);
                if (!inClass && ((next >= u'1' && next <= u'9') || next == u'k')) result.containsBackreferences = true;
            }
            ++index;
            continue;
        }
        if (inClass) {
            if (unit == u']') inClass = false;
            continue;
        }
        if (unit == u'[') {
            inClass = true;
            continue;
        }
        if (unit == u'^') {
            result.containsBOL = true;
            continue;
        }
        if (unit != u'(') continue;
        if (index + 1 >= pattern.length || pattern.At(index + 1) != u'?') {
            ++parenIndex;
            continue;
        }
        if (index + 2 >= pattern.length) continue;
        const char16_t kind = pattern.At(index + 2);
        if (kind == u':' || kind == u'=' || kind == u'!') continue;
        if (kind != u'<') {
            result.error = ErrorCode::ParenthesesTypeInvalid;
            return result;
        }
        if (index + 3 < pattern.length && (pattern.At(index + 3) == u'=' || pattern.At(index + 3) == u'!')) {
            result.error = ErrorCode::ParenthesesTypeInvalid;
            return result;
        }
        if (noClosingAngle) continue;
        unsigned end = index + 3;
        while (end < pattern.length && pattern.At(end) != u'>') ++end;
        if (end == pattern.length) {
            noClosingAngle = true;
            continue;
        }
        ++parenIndex;
        std::u16string name = GroupName(pattern, index + 3, end);
        if (!seenNames.insert(name).second) {
            result.error = ErrorCode::DuplicateGroupName;
            return result;
        }
        result.namedCaptures.push_back(NamedCapture{parenIndex, std::move(name)});
        index = end;
    }
    return result;
}

std::uint32_t ComputeStringHash(const std::u16string& units) {
    std::uint32_t hash = 0x9e3779b9u;
    std::size_t index = 0;
    const std::size_t count = units.size();
    while (index + 1 < count) {
        hash += static_cast<std::uint32_t>(units[index]);
        const std::uint32_t tmp = (static_cast<std::uint32_t>(units[index + 1]) << 11) ^ hash;
        hash = (hash << 16) ^ tmp;
        hash += hash >> 11;
        index += 2;
    }
    if (index < count) {
        hash += static_cast<std::uint32_t>(units[index]);
        hash ^= hash << 11;
        hash += hash >> 17;
    }
    hash ^= hash << 3;
    hash += hash >> 5;
    hash ^= hash << 2;
    hash += hash >> 15;
    hash ^= hash << 10;
    hash &= 0x00FFFFFFu;
    if (hash == 0) hash = 0x00800000u;
    return hash;
}

std::uint32_t DoubleHash(std::uint32_t key) {
    key = ~key + (key >> 23);
    key ^= (key << 12);
    key ^= (key >> 7);
    key ^= (key << 2);
    key ^= (key >> 20);
    return key;
}

StringImpl* AllocateGuestStringImpl(const GuestAllocator& allocator, const std::u16string& units, std::uint32_t hash, std::uint32_t refCount) {
    bool is8Bit = true;
    for (const char16_t unit : units) {
        if (unit > 0xFF) {
            is8Bit = false;
            break;
        }
    }
    constexpr std::size_t charactersOffset = offsetof(StringImpl, hashAndFlags) + sizeof(StringImpl::hashAndFlags);
    const std::size_t byteLength = units.size() * (is8Bit ? 1u : sizeof(char16_t));
    void* storage = allocator.Allocate(std::max<std::size_t>(sizeof(StringImpl), charactersOffset + byteLength));
    auto* characters = static_cast<std::uint8_t*>(storage) + charactersOffset;
    const unsigned hashAndFlags = (hash << 8) | (is8Bit ? StringImplFlag8Bit : 0u);
    auto* impl = new (storage) StringImpl{refCount, static_cast<unsigned>(units.size()), characters, hashAndFlags};
    if (is8Bit) {
        for (std::size_t i = 0; i < units.size(); ++i) characters[i] = static_cast<std::uint8_t>(units[i]);
    } else if (byteLength != 0) {
        std::memcpy(characters, units.data(), byteLength);
    }
    return impl;
}

void BuildNamedCaptureMetadata(const std::vector<NamedCapture>& namedCaptures, YarrPattern& localPattern, NamedCaptureStorage& storage) {
    if (namedCaptures.empty()) return;
    storage.allocator = ResolveGuestAllocator();
    struct StorageGuard {
        NamedCaptureStorage* storage = nullptr;
        ~StorageGuard() {
            if (storage) storage->Release();
        }
    } guard{&storage};

    const std::uint32_t maxParenIndex = namedCaptures.back().parenIndex;
    const std::uint32_t namesSize = maxParenIndex + 1;
    const std::size_t vectorBytes = static_cast<std::size_t>(namesSize) * sizeof(StringImpl*);
    storage.vectorBuffer = static_cast<StringImpl**>(storage.allocator.Allocate(vectorBytes));
    std::memset(storage.vectorBuffer, 0, vectorBytes);

    std::uint32_t tableSize = 8;
    while (tableSize <= namedCaptures.size() * 2) tableSize <<= 1;
    constexpr std::size_t metadataSize = 4 * sizeof(std::uint32_t);
    const std::size_t tableBytes = metadataSize + static_cast<std::size_t>(tableSize) * sizeof(NamedGroupHashEntry);
    storage.hashTableRaw = storage.allocator.Allocate(tableBytes);
    std::memset(storage.hashTableRaw, 0, tableBytes);

    auto* metadata = static_cast<std::uint32_t*>(storage.hashTableRaw);
    metadata[0] = 0;
    metadata[1] = static_cast<std::uint32_t>(namedCaptures.size());
    metadata[2] = tableSize - 1;
    metadata[3] = tableSize;
    auto* table = reinterpret_cast<NamedGroupHashEntry*>(static_cast<std::uint8_t*>(storage.hashTableRaw) + metadataSize);

    storage.strings.reserve(namedCaptures.size());
    const std::uint32_t sizeMask = tableSize - 1;
    for (const NamedCapture& entry : namedCaptures) {
        const std::uint32_t hash = ComputeStringHash(entry.name);
        StringImpl* impl = AllocateGuestStringImpl(storage.allocator, entry.name, hash, 4u);
        storage.strings.push_back(impl);
        storage.vectorBuffer[entry.parenIndex] = impl;
        std::uint32_t slot = hash & sizeMask;
        std::uint32_t step = 0;
        while (table[slot].key != nullptr) {
            if (step == 0) step = 1u | DoubleHash(hash);
            slot = (slot + step) & sizeMask;
        }
        table[slot].key = impl;
        table[slot].value = entry.parenIndex;
    }

    localPattern.captureGroupNames.buffer = storage.vectorBuffer;
    localPattern.captureGroupNames.capacity = namesSize;
    localPattern.captureGroupNames.size = namesSize;
    localPattern.namedGroupToParenIndex.table = table;
    guard.storage = nullptr;
}

void AppendUtf8(std::string& out, std::uint32_t codePoint) {
    if (codePoint < 0x80) {
        out.push_back(static_cast<char>(codePoint));
    } else if (codePoint < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 63)));
    } else if (codePoint < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 63)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 63)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 63)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 63)));
    }
}

std::string EncodePattern(const OwnedUnits& pattern, bool unicode) {
    std::string out;
    out.reserve(pattern.length);
    for (unsigned index = 0; index < pattern.length; ++index) {
        std::uint32_t codePoint = pattern.At(index);
        if (unicode && codePoint >= 0xD800 && codePoint <= 0xDBFF && index + 1 < pattern.length) {
            const std::uint32_t next = pattern.At(index + 1);
            if (next >= 0xDC00 && next <= 0xDFFF) {
                codePoint = 0x10000 + ((codePoint - 0xD800) << 10) + (next - 0xDC00);
                ++index;
            }
        }
        AppendUtf8(out, codePoint);
    }
    return out;
}

int ToLreFlags(OptionSetPatternFlags flags) {
    int lreFlags = 0;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::Global)) lreFlags |= LRE_FLAG_GLOBAL;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::IgnoreCase)) lreFlags |= LRE_FLAG_IGNORECASE;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::Multiline)) lreFlags |= LRE_FLAG_MULTILINE;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::Sticky)) lreFlags |= LRE_FLAG_STICKY;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::Unicode)) lreFlags |= LRE_FLAG_UNICODE;
    if (flags.storage & static_cast<std::uint8_t>(PatternFlags::DotAll)) lreFlags |= LRE_FLAG_DOTALL;
    return lreFlags;
}

bool IsValidUnicodeSingleEscape(char16_t next, bool inClass) {
    switch (next) {
    case u'^': case u'$': case u'\\': case u'.': case u'*': case u'+': case u'?':
    case u'(': case u')': case u'[': case u']': case u'{': case u'}': case u'|': case u'/':
    case u'f': case u'n': case u'r': case u't': case u'v':
    case u'd': case u'D': case u's': case u'S': case u'w': case u'W':
    case u'b': case u'B': case u'k':
    case u'0': case u'1': case u'2': case u'3': case u'4':
    case u'5': case u'6': case u'7': case u'8': case u'9':
        return true;
    case u'-':
        return inClass;
    default:
        return false;
    }
}

ErrorCode ClassifyInvalidEscape(const OwnedUnits& pattern) {
    bool inClass = false;
    for (unsigned index = 0; index < pattern.length; ++index) {
        const char16_t unit = pattern.At(index);
        if (unit != u'\\') {
            if (inClass) {
                if (unit == u']') inClass = false;
            } else if (unit == u'[') {
                inClass = true;
            }
            continue;
        }
        if (index + 1 >= pattern.length) return ErrorCode::EscapeUnterminated;
        const char16_t next = pattern.At(index + 1);
        if (next == u'u') {
            unsigned cursor = index;
            char32_t codePoint = 0;
            if (ReadEscape(pattern, cursor, pattern.length, codePoint)) {
                index = cursor - 1;
                continue;
            }
            if (index + 2 < pattern.length && pattern.At(index + 2) == u'{') return ErrorCode::InvalidUnicodeCodePointEscape;
            return ErrorCode::InvalidUnicodeEscape;
        }
        if (next == u'c') {
            if (index + 2 < pattern.length) {
                const char16_t letter = pattern.At(index + 2);
                if ((letter >= u'a' && letter <= u'z') || (letter >= u'A' && letter <= u'Z')) {
                    index += 2;
                    continue;
                }
            }
            return ErrorCode::InvalidControlLetterEscape;
        }
        if (next == u'x') {
            if (index + 3 < pattern.length && HexValue(pattern.At(index + 2)) >= 0 && HexValue(pattern.At(index + 3)) >= 0) {
                index += 3;
                continue;
            }
            return ErrorCode::InvalidIdentityEscape;
        }
        if (next == u'p' || next == u'P') {
            if (index + 2 < pattern.length && pattern.At(index + 2) == u'{') {
                unsigned end = index + 3;
                while (end < pattern.length && pattern.At(end) != u'}') ++end;
                if (end < pattern.length) {
                    index = end;
                    continue;
                }
            }
            return ErrorCode::InvalidUnicodePropertyExpression;
        }
        if (IsValidUnicodeSingleEscape(next, inClass)) {
            ++index;
            continue;
        }
        return ErrorCode::InvalidIdentityEscape;
    }
    return ErrorCode::InvalidIdentityEscape;
}

ErrorCode MapLreError(std::string_view message, const OwnedUnits& pattern) {
    if (message == "expecting ')'") return ErrorCode::MissingParentheses;
    if (message == "expecting ']'") return ErrorCode::CharacterClassUnmatched;
    if (message == "extraneous characters at the end") return ErrorCode::ParenthesesUnmatched;
    if (message == "nothing to repeat") return ErrorCode::QuantifierWithoutAtom;
    if (message == "invalid repetition count") return ErrorCode::QuantifierOutOfOrder;
    if (message == "invalid class range") return ErrorCode::CharacterClassRangeOutOfOrder;
    if (message == "invalid group" || message == "invalid modifiers") return ErrorCode::ParenthesesTypeInvalid;
    if (message == "invalid group name" || message == "expecting group name") return ErrorCode::InvalidGroupName;
    if (message == "duplicate group name") return ErrorCode::DuplicateGroupName;
    if (message == "group name not defined") return ErrorCode::InvalidNamedBackReference;
    if (message == "back reference out of range in regular expression") return ErrorCode::InvalidBackreference;
    if (message == "invalid decimal escape in regular expression") return ErrorCode::InvalidOctalEscape;
    if (message == "expecting '{' after \\p"
        || message == "unknown unicode property value"
        || message == "unknown unicode script"
        || message == "unknown unicode general category"
        || message == "unknown unicode property name"
        || message == "expecting '}'") {
        return ErrorCode::InvalidUnicodePropertyExpression;
    }
    if (message == "unexpected end") {
        if (pattern.length > 0 && pattern.At(pattern.length - 1) == u'\\') return ErrorCode::EscapeUnterminated;
        return ErrorCode::CharacterClassUnmatched;
    }
    if (message == "invalid escape sequence in regular expression") {
        return ClassifyInvalidEscape(pattern);
    }
    if (message == "stack overflow") return ErrorCode::TooManyDisjunctions;
    if (message == "too many ranges"
        || message == "too many imbricated quantifiers") {
        return ErrorCode::PatternTooLarge;
    }
    return ErrorCode::ParenthesesTypeInvalid;
}

struct PatternRegistryRollback {
    const YarrPattern* key = nullptr;
    PatternEntry previous;
    bool hadPrevious = false;
    bool committed = false;

    ~PatternRegistryRollback() {
        if (committed || !key) return;
        NamedCaptureStorage newStorage;
        {
            PatternRegistry& registry = Registry();
            std::lock_guard<std::mutex> guard(registry.mutex);
            const auto it = registry.patterns.find(key);
            if (it != registry.patterns.end()) {
                newStorage = std::move(it->second.namedCaptures);
                if (hadPrevious) it->second = std::move(previous);
                else registry.patterns.erase(it);
            }
        }
        newStorage.Release();
    }
};

struct BytecodeRegistryRollback {
    BytecodePattern* pointer = nullptr;
    bool registered = false;
    bool committed = false;

    ~BytecodeRegistryRollback() {
        if (committed || !pointer) return;
        if (registered) {
            PatternRegistry& registry = Registry();
            std::lock_guard<std::mutex> guard(registry.mutex);
            registry.bytecodes.erase(pointer);
        }
        free_nid_postfix(pointer);
    }
};

void ConstructYarrPattern(YarrPattern* self, const StringReference* patternRef, OptionSetPatternFlags flags, ErrorCode* errorCodeOut) {
    if (!self) throw std::invalid_argument("JSC::Yarr::YarrPattern: null this");
    if (!errorCodeOut) throw std::invalid_argument("JSC::Yarr::YarrPattern: null errorCode reference");
    const int savedErrno = errno;
    RequireGuestCopy(GuestWritable_nid_no_patch(self, sizeof(*self)), savedErrno, "JSC::Yarr::YarrPattern: unwritable this");
    RequireGuestCopy(GuestWritable_nid_no_patch(errorCodeOut, sizeof(*errorCodeOut)), savedErrno, "JSC::Yarr::YarrPattern: unwritable errorCode");

    const GuestStringHeader patternHeader = ReadGuestStringHeader(patternRef, "JSC::Yarr::YarrPattern");

    YarrPattern localPattern{};
    localPattern.flags = flags;
    localPattern.disjunctions.buffer = &self->disjunctions.inlineBuffer[0];
    localPattern.disjunctions.capacity = 4;

    auto compiled = std::make_shared<CompiledBytecode>();
    compiled->flags = flags;
    NamedCaptureStorage namedCaptureStorage;

    ErrorCode error = ErrorCode::NoError;
    if ((flags.storage & ~ValidPatternFlagMask) != 0) {
        error = ErrorCode::InvalidRegularExpressionFlags;
    } else if (patternHeader.length > MaxPatternLength) {
        error = ErrorCode::PatternTooLarge;
    } else {
        const OwnedUnits patternUnits = CopyGuestStringUnits(patternHeader, "JSC::Yarr::YarrPattern");
        const PatternScanResult scan = ScanPattern(patternUnits);
        if (scan.containsBackreferences) localPattern.bitfields |= YarrPatternBitContainsBackreferences;
        if (scan.containsBOL) localPattern.bitfields |= YarrPatternBitContainsBOL;
        if (scan.error != ErrorCode::NoError) {
            error = scan.error;
        } else {
            const bool unicode = (flags.storage & static_cast<std::uint8_t>(PatternFlags::Unicode)) != 0;
            const std::string encoded = EncodePattern(patternUnits, unicode);
            EngineState state{static_cast<const char*>(__builtin_frame_address(0)), 0};
            char message[128] = "";
            int bytecodeLength = 0;
            std::unique_ptr<std::uint8_t, decltype(&std::free)> rawBytecode(
                lre_compile(&bytecodeLength, message, sizeof(message), encoded.c_str(), encoded.size(), ToLreFlags(flags), &state),
                &std::free);
            if (!rawBytecode) {
                const std::string_view messageView(message);
                if (messageView == "out of memory") throw std::bad_alloc();
                if (messageView == "too many captures" || messageView == "too many named groups") {
                    errno = savedErrno;
                    NotImplemented_nid_no_patch("JSC::Yarr::YarrPattern: QuickJS libregexp backend supports at most 254 capturing groups");
                }
                error = MapLreError(messageView, patternUnits);
            } else {
                compiled->bytecode.assign(rawBytecode.get(), rawBytecode.get() + bytecodeLength);
                compiled->numSubpatterns = static_cast<std::uint32_t>(lre_get_capture_count(rawBytecode.get()) - 1);
                localPattern.numSubpatterns = compiled->numSubpatterns;
                localPattern.body = self;
                BuildNamedCaptureMetadata(scan.namedCaptures, localPattern, namedCaptureStorage);
            }
        }
    }

    compiled->errorCode = error;

    PatternRegistryRollback rollback;
    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        const auto existing = registry.patterns.find(self);
        if (existing != registry.patterns.end()) {
            rollback.previous = std::move(existing->second);
            rollback.hadPrevious = true;
            existing->second = PatternEntry{std::move(compiled), std::move(namedCaptureStorage)};
        } else {
            registry.patterns.emplace(self, PatternEntry{std::move(compiled), std::move(namedCaptureStorage)});
        }
        rollback.key = self;
    }

    const bool wrotePattern = GuestCopyOut_nid_no_patch(self, &localPattern, sizeof(localPattern));
    RequireGuestCopy(wrotePattern, savedErrno, "JSC::Yarr::YarrPattern: unwritable this");
    const bool wroteError = GuestCopyOut_nid_no_patch(errorCodeOut, &error, sizeof(error));
    RequireGuestCopy(wroteError, savedErrno, "JSC::Yarr::YarrPattern: unwritable errorCode");
    rollback.committed = true;
    if (rollback.hadPrevious) rollback.previous.namedCaptures.Release();
}

} // namespace

extern "C" {

void APS5_VABI _ZN3JSC4Yarr11YarrPatternC1ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE(YarrPattern* self, const StringReference* pattern, OptionSetPatternFlags flags, ErrorCode* errorCode) {
    ConstructYarrPattern(self, pattern, flags, errorCode);
}

void APS5_VABI _ZN3JSC4Yarr11YarrPatternC2ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE(YarrPattern* self, const StringReference* pattern, OptionSetPatternFlags flags, ErrorCode* errorCode) {
    ConstructYarrPattern(self, pattern, flags, errorCode);
}

BytecodePatternPtr* APS5_VABI _ZN3JSC4Yarr11byteCompileERNS0_11YarrPatternEPN3WTF20BumpPointerAllocatorERNS0_9ErrorCodeEPNS3_4LockE(BytecodePatternPtr* result, YarrPattern* pattern, void* allocator, ErrorCode* errorCode, void* lock) {
    if (!result) throw std::invalid_argument("JSC::Yarr::byteCompile: null result");
    if (!pattern) throw std::invalid_argument("JSC::Yarr::byteCompile: null pattern reference");
    if (!errorCode) throw std::invalid_argument("JSC::Yarr::byteCompile: null errorCode reference");
    const int savedErrno = errno;
    RequireGuestCopy(GuestWritable_nid_no_patch(result, sizeof(*result)), savedErrno, "JSC::Yarr::byteCompile: unwritable result");
    RequireGuestCopy(GuestWritable_nid_no_patch(errorCode, sizeof(*errorCode)), savedErrno, "JSC::Yarr::byteCompile: unwritable errorCode");

    YarrPattern localPattern{};
    RequireGuestCopy(GuestCopyIn_nid_no_patch(&localPattern, pattern, sizeof(localPattern)), savedErrno, "JSC::Yarr::byteCompile: unreadable pattern");

    std::shared_ptr<CompiledBytecode> compiled;
    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        const auto it = registry.patterns.find(pattern);
        if (it != registry.patterns.end()) compiled = it->second.compiled;
    }

    if (!compiled) {
        errno = savedErrno;
        throw std::invalid_argument("JSC::Yarr::byteCompile: pattern was not constructed by YarrPattern");
    }

    if (compiled->errorCode != ErrorCode::NoError || compiled->bytecode.empty()) {
        const ErrorCode failure = compiled->errorCode != ErrorCode::NoError ? compiled->errorCode : ErrorCode::ParenthesesTypeInvalid;
        const BytecodePatternPtr empty{nullptr};
        RequireGuestCopy(GuestCopyOut_nid_no_patch(errorCode, &failure, sizeof(failure)), savedErrno, "JSC::Yarr::byteCompile: unwritable errorCode");
        RequireGuestCopy(GuestCopyOut_nid_no_patch(result, &empty, sizeof(empty)), savedErrno, "JSC::Yarr::byteCompile: unwritable result");
        return result;
    }

    auto* bytecodePattern = static_cast<BytecodePattern*>(malloc_nid_postfix(sizeof(BytecodePattern)));
    if (!bytecodePattern) {
        errno = savedErrno;
        throw std::bad_alloc();
    }
    BytecodeRegistryRollback rollback{bytecodePattern, false, false};
    std::memset(bytecodePattern, 0, sizeof(*bytecodePattern));
    bytecodePattern->body = bytecodePattern;
    bytecodePattern->flags = localPattern.flags;
    bytecodePattern->allocator = allocator;
    bytecodePattern->lock = lock;

    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        registry.bytecodes[bytecodePattern] = std::move(compiled);
        rollback.registered = true;
    }

    const ErrorCode ok = ErrorCode::NoError;
    const BytecodePatternPtr outPtr{bytecodePattern};
    const bool wroteError = GuestCopyOut_nid_no_patch(errorCode, &ok, sizeof(ok));
    const bool wroteResult = wroteError && GuestCopyOut_nid_no_patch(result, &outPtr, sizeof(outPtr));
    RequireGuestCopy(wroteResult, savedErrno, "JSC::Yarr::byteCompile: unwritable output");
    rollback.committed = true;

    errno = savedErrno;
    return result;
}

unsigned APS5_VABI _ZN3JSC4Yarr9interpretEPNS0_15BytecodePatternERKN3WTF6StringEjPj(BytecodePattern* bytecode, const StringReference* inputRef, unsigned start, unsigned* output) {
    if (!bytecode) throw std::invalid_argument("JSC::Yarr::interpret: null BytecodePattern");
    const int savedErrno = errno;

    std::shared_ptr<CompiledBytecode> compiled;
    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        const auto it = registry.bytecodes.find(bytecode);
        if (it != registry.bytecodes.end()) compiled = it->second;
    }

    if (!compiled || compiled->bytecode.empty()) {
        errno = savedErrno;
        throw std::invalid_argument("JSC::Yarr::interpret: invalid BytecodePattern");
    }

    const GuestStringHeader inputHeader = ReadGuestStringHeader(inputRef, "JSC::Yarr::interpret");
    if (start > inputHeader.length || inputHeader.length > static_cast<unsigned>(INT_MAX)) {
        errno = savedErrno;
        return OffsetNoMatch;
    }

    const std::size_t inputBytes = static_cast<std::size_t>(inputHeader.length) * (inputHeader.is8Bit ? 1u : sizeof(char16_t));
    if (inputBytes > MaxGuestStringCopyBytes) {
        errno = savedErrno;
        throw std::length_error("JSC::Yarr::interpret: input exceeds host copy budget");
    }

    if (!output) {
        errno = savedErrno;
        throw std::invalid_argument("JSC::Yarr::interpret: null output buffer");
    }

    const std::size_t captureSlots = static_cast<std::size_t>(compiled->numSubpatterns + 1) * 2;
    const std::size_t outputBytes = captureSlots * sizeof(unsigned);
    std::vector<unsigned> localOutput(captureSlots, OffsetNoMatch);
    RequireGuestCopy(GuestCopyIn_nid_no_patch(localOutput.data(), output, outputBytes), savedErrno, "JSC::Yarr::interpret: unreadable output buffer");
    for (std::uint32_t i = 0; i <= compiled->numSubpatterns; ++i) localOutput[static_cast<std::size_t>(i) * 2] = OffsetNoMatch;

    const OwnedUnits input = CopyGuestStringUnits(inputHeader, "JSC::Yarr::interpret");

    bool matched = false;
    std::uint8_t* captures[2 * 255] = {};
    const std::uint8_t* buffer = input.RawData();
    {
        EngineState state{static_cast<const char*>(__builtin_frame_address(0)), 0};
        const int type = input.is8Bit ? 0 : 1;
        const int execResult = lre_exec(captures, compiled->bytecode.data(), buffer, static_cast<int>(start), static_cast<int>(input.length), type, &state);
        if (execResult == LRE_RET_MEMORY_ERROR) {
            errno = savedErrno;
            throw std::bad_alloc();
        }
        if (execResult == 1) {
            matched = true;
        } else if (execResult != 0 && execResult != LRE_RET_TIMEOUT) {
            errno = savedErrno;
            throw std::logic_error("JSC::Yarr::interpret: unknown libregexp result " + std::to_string(execResult));
        }
    }

    if (matched) {
        const unsigned shift = input.is8Bit ? 0 : 1;
        const std::uint32_t groupCount = compiled->numSubpatterns + 1;
        for (std::uint32_t i = 0; i < groupCount && i < 255; ++i) {
            if (captures[2 * i] && captures[2 * i + 1]) {
                localOutput[static_cast<std::size_t>(i) * 2] = static_cast<unsigned>((captures[2 * i] - buffer) >> shift);
                localOutput[static_cast<std::size_t>(i) * 2 + 1] = static_cast<unsigned>((captures[2 * i + 1] - buffer) >> shift);
            } else {
                localOutput[static_cast<std::size_t>(i) * 2] = OffsetNoMatch;
            }
        }
    }

    RequireGuestCopy(GuestCopyOut_nid_no_patch(output, localOutput.data(), outputBytes), savedErrno, "JSC::Yarr::interpret: unwritable output buffer");
    errno = savedErrno;
    return localOutput[0];
}

void APS5_VABI JscYarrPatternRelease_nid_no_patch(YarrPattern* pattern) {
    if (!pattern) return;
    NamedCaptureStorage namedCaptures;
    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        const auto it = registry.patterns.find(pattern);
        if (it != registry.patterns.end()) {
            namedCaptures = std::move(it->second.namedCaptures);
            registry.patterns.erase(it);
        }
    }
    namedCaptures.Release();
}

void APS5_VABI JscYarrBytecodePatternRelease_nid_no_patch(BytecodePattern* bytecode) {
    if (!bytecode) return;
    {
        PatternRegistry& registry = Registry();
        std::lock_guard<std::mutex> guard(registry.mutex);
        registry.bytecodes.erase(bytecode);
    }
    free_nid_postfix(bytecode);
}

}
