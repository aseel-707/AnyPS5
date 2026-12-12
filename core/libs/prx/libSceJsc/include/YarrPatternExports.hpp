#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceJsc/include/YarrRegularExpressionExports.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace Jsc::YarrAbi {

enum class PatternFlags : std::uint8_t {
    Global = 1 << 0,
    IgnoreCase = 1 << 1,
    Multiline = 1 << 2,
    Sticky = 1 << 3,
    Unicode = 1 << 4,
    DotAll = 1 << 5,
    DeletedValue = 1 << 6,
};

struct OptionSetPatternFlags {
    std::uint8_t storage{};
};

enum class ErrorCode : std::uint8_t {
    NoError = 0,
    PatternTooLarge,
    QuantifierOutOfOrder,
    QuantifierWithoutAtom,
    QuantifierTooLarge,
    QuantifierIncomplete,
    MissingParentheses,
    BracketUnmatched,
    ParenthesesUnmatched,
    ParenthesesTypeInvalid,
    InvalidGroupName,
    DuplicateGroupName,
    CharacterClassUnmatched,
    CharacterClassRangeOutOfOrder,
    CharacterClassRangeInvalid,
    EscapeUnterminated,
    InvalidUnicodeEscape,
    InvalidUnicodeCodePointEscape,
    InvalidBackreference,
    InvalidNamedBackReference,
    InvalidIdentityEscape,
    InvalidOctalEscape,
    InvalidControlLetterEscape,
    InvalidUnicodePropertyExpression,
    TooManyDisjunctions,
    OffsetTooLarge,
    InvalidRegularExpressionFlags,
};

enum class BuiltInCharacterClassID : std::uint32_t {
    DigitClassID = 0,
    SpaceClassID = 1,
    WordClassID = 2,
    DotClassID = 3,
    BaseUnicodePropertyID = 4,
};

struct OptionalBuiltInCharacterClassID {
    bool hasValue{};
    BuiltInCharacterClassID value{};

    OptionalBuiltInCharacterClassID() = default;
    OptionalBuiltInCharacterClassID(bool engaged, BuiltInCharacterClassID id) : hasValue(engaged), value(id) {}
    OptionalBuiltInCharacterClassID(const OptionalBuiltInCharacterClassID& other) : hasValue(other.hasValue), value(other.value) {}
    OptionalBuiltInCharacterClassID& operator=(const OptionalBuiltInCharacterClassID& other) = default;
};

struct VectorBuffer {
    void* buffer;
    std::uint32_t capacity;
    std::uint32_t size;
};

struct InlinePointerVector4 {
    void* buffer;
    std::uint32_t capacity;
    std::uint32_t size;
    void* inlineBuffer[4];
};

struct HashMapBuffer {
    void* table;
};

struct YarrPattern {
    std::uint8_t bitfields;
    OptionSetPatternFlags flags;
    std::uint32_t numSubpatterns;
    std::uint32_t initialStartValueFrameLocation;
    void* body;
    InlinePointerVector4 disjunctions;
    VectorBuffer userCharacterClasses;
    VectorBuffer captureGroupNames;
    HashMapBuffer namedGroupToParenIndex;
    void* anycharCached;
    void* newlineCached;
    void* digitsCached;
    void* spacesCached;
    void* wordcharCached;
    void* wordUnicodeIgnoreCaseCharCached;
    void* nondigitsCached;
    void* nonspacesCached;
    void* nonwordcharCached;
    void* nonwordUnicodeIgnoreCasecharCached;
    HashMapBuffer unicodePropertiesCached;
};

struct BytecodePattern {
    void* body;
    OptionSetPatternFlags flags;
    void* allocator;
    void* lock;
    void* newlineCharacterClass;
    void* wordcharCharacterClass;
    VectorBuffer allParenthesesInfo;
    VectorBuffer userCharacterClasses;
};

struct BytecodePatternPtr {
    BytecodePattern* pointer;
};

inline constexpr std::uint32_t OffsetNoMatch = std::numeric_limits<std::uint32_t>::max();
inline constexpr std::uint8_t YarrPatternBitContainsBackreferences = 1u << 0;
inline constexpr std::uint8_t YarrPatternBitContainsBOL = 1u << 1;

static_assert(sizeof(OptionSetPatternFlags) == 1);
static_assert(std::is_trivially_copyable_v<OptionSetPatternFlags>);
static_assert(sizeof(ErrorCode) == 1);
static_assert(sizeof(BuiltInCharacterClassID) == 4);
static_assert(sizeof(OptionalBuiltInCharacterClassID) == 8);
static_assert(alignof(OptionalBuiltInCharacterClassID) == 4);
static_assert(offsetof(OptionalBuiltInCharacterClassID, hasValue) == 0);
static_assert(offsetof(OptionalBuiltInCharacterClassID, value) == 4);
static_assert(!std::is_trivially_copyable_v<OptionalBuiltInCharacterClassID>);
static_assert(sizeof(VectorBuffer) == 16);
static_assert(sizeof(InlinePointerVector4) == 48);
static_assert(sizeof(YarrPattern) == 200);
static_assert(offsetof(YarrPattern, bitfields) == 0);
static_assert(offsetof(YarrPattern, flags) == 1);
static_assert(offsetof(YarrPattern, numSubpatterns) == 4);
static_assert(offsetof(YarrPattern, initialStartValueFrameLocation) == 8);
static_assert(offsetof(YarrPattern, body) == 16);
static_assert(offsetof(YarrPattern, disjunctions) == 24);
static_assert(offsetof(YarrPattern, userCharacterClasses) == 72);
static_assert(offsetof(YarrPattern, captureGroupNames) == 88);
static_assert(offsetof(YarrPattern, namedGroupToParenIndex) == 104);
static_assert(offsetof(YarrPattern, anycharCached) == 112);
static_assert(offsetof(YarrPattern, unicodePropertiesCached) == 192);
static_assert(sizeof(BytecodePattern) == 80);
static_assert(offsetof(BytecodePattern, body) == 0);
static_assert(offsetof(BytecodePattern, flags) == 8);
static_assert(offsetof(BytecodePattern, allocator) == 16);
static_assert(offsetof(BytecodePattern, lock) == 24);
static_assert(offsetof(BytecodePattern, newlineCharacterClass) == 32);
static_assert(offsetof(BytecodePattern, wordcharCharacterClass) == 40);
static_assert(offsetof(BytecodePattern, allParenthesesInfo) == 48);
static_assert(offsetof(BytecodePattern, userCharacterClasses) == 64);
static_assert(sizeof(BytecodePatternPtr) == 8);

} // namespace Jsc::YarrAbi

extern "C" {

void APS5_VABI _ZN3JSC4Yarr11YarrPatternC1ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE(Jsc::YarrAbi::YarrPattern* self, const Jsc::YarrAbi::StringReference* pattern, Jsc::YarrAbi::OptionSetPatternFlags flags, Jsc::YarrAbi::ErrorCode* errorCode);
void APS5_VABI _ZN3JSC4Yarr11YarrPatternC2ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE(Jsc::YarrAbi::YarrPattern* self, const Jsc::YarrAbi::StringReference* pattern, Jsc::YarrAbi::OptionSetPatternFlags flags, Jsc::YarrAbi::ErrorCode* errorCode);
Jsc::YarrAbi::BytecodePatternPtr* APS5_VABI _ZN3JSC4Yarr11byteCompileERNS0_11YarrPatternEPN3WTF20BumpPointerAllocatorERNS0_9ErrorCodeEPNS3_4LockE(Jsc::YarrAbi::BytecodePatternPtr* result, Jsc::YarrAbi::YarrPattern* pattern, void* allocator, Jsc::YarrAbi::ErrorCode* errorCode, void* lock);
unsigned APS5_VABI _ZN3JSC4Yarr9interpretEPNS0_15BytecodePatternERKN3WTF6StringEjPj(Jsc::YarrAbi::BytecodePattern* bytecode, const Jsc::YarrAbi::StringReference* input, unsigned start, unsigned* output);
Jsc::YarrAbi::OptionalBuiltInCharacterClassID APS5_VABI _ZN3JSC4Yarr20unicodeMatchPropertyEN3WTF6StringE(const Jsc::YarrAbi::StringReference* unicodePropertyValue);
Jsc::YarrAbi::OptionalBuiltInCharacterClassID APS5_VABI _ZN3JSC4Yarr25unicodeMatchPropertyValueEN3WTF6StringES2_(const Jsc::YarrAbi::StringReference* unicodePropertyName, const Jsc::YarrAbi::StringReference* unicodePropertyValue);
void APS5_VABI JscYarrPatternRelease_nid_no_patch(Jsc::YarrAbi::YarrPattern* pattern);
void APS5_VABI JscYarrBytecodePatternRelease_nid_no_patch(Jsc::YarrAbi::BytecodePattern* bytecode);

}
