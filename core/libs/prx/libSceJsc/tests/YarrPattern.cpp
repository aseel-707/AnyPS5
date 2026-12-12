#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceJsc/libSceJsc.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using Jsc::WtfAbi::StringImpl;
using Jsc::WtfAbi::StringImplFlag8Bit;
using Jsc::YarrAbi::BuiltInCharacterClassID;
using Jsc::YarrAbi::BytecodePattern;
using Jsc::YarrAbi::BytecodePatternPtr;
using Jsc::YarrAbi::ErrorCode;
using Jsc::YarrAbi::OffsetNoMatch;
using Jsc::YarrAbi::OptionalBuiltInCharacterClassID;
using Jsc::YarrAbi::OptionSetPatternFlags;
using Jsc::YarrAbi::PatternFlags;
using Jsc::YarrAbi::StringReference;
using Jsc::YarrAbi::YarrPattern;
using Jsc::YarrAbi::YarrPatternBitContainsBOL;
using Jsc::YarrAbi::YarrPatternBitContainsBackreferences;

namespace {

const auto ConstructC1 = &_ZN3JSC4Yarr11YarrPatternC1ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE;
const auto ConstructC2 = &_ZN3JSC4Yarr11YarrPatternC2ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE;
const auto ByteCompile = &_ZN3JSC4Yarr11byteCompileERNS0_11YarrPatternEPN3WTF20BumpPointerAllocatorERNS0_9ErrorCodeEPNS3_4LockE;
const auto Interpret = &_ZN3JSC4Yarr9interpretEPNS0_15BytecodePatternERKN3WTF6StringEjPj;
const auto MatchProperty = &_ZN3JSC4Yarr20unicodeMatchPropertyEN3WTF6StringE;
const auto MatchPropertyValue = &_ZN3JSC4Yarr25unicodeMatchPropertyValueEN3WTF6StringES2_;
const auto ReleasePattern = &JscYarrPatternRelease_nid_no_patch;
const auto ReleaseBytecode = &JscYarrBytecodePatternRelease_nid_no_patch;

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "YarrPattern check failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

struct Text {
    std::string narrow;
    std::u16string wide;
    StringImpl impl;
    StringReference reference;

    explicit Text(const std::string& text)
        : narrow(text)
        , impl{2, static_cast<unsigned>(narrow.size()), narrow.data(), StringImplFlag8Bit}
        , reference{&impl} {}

    explicit Text(const std::u16string& text)
        : wide(text)
        , impl{2, static_cast<unsigned>(wide.size()), wide.data(), 0}
        , reference{&impl} {}

    Text(const Text&) = delete;
};

std::u16string Widen(const std::string& text) {
    std::u16string wide;
    for (const unsigned char unit : text) wide.push_back(unit);
    return wide;
}

OptionSetPatternFlags MakeFlags(std::uint8_t bits) {
    return OptionSetPatternFlags{bits};
}

std::uint8_t FlagBit(PatternFlags flag) {
    return static_cast<std::uint8_t>(flag);
}

template<typename TException, typename TCall>
bool Throws(TCall call) {
    try {
        call();
    } catch (const TException&) {
        return true;
    } catch (...) {
        return false;
    }
    return false;
}

struct ScopedPattern {
    YarrPattern value{};
    ErrorCode error = ErrorCode::NoError;

    ScopedPattern(const StringReference& pattern, std::uint8_t flags = 0, bool useC2 = false) {
        if (useC2) ConstructC2(&value, &pattern, MakeFlags(flags), &error);
        else ConstructC1(&value, &pattern, MakeFlags(flags), &error);
    }

    ScopedPattern(const std::string& pattern, std::uint8_t flags = 0, bool useC2 = false) {
        const Text text(pattern);
        if (useC2) ConstructC2(&value, &text.reference, MakeFlags(flags), &error);
        else ConstructC1(&value, &text.reference, MakeFlags(flags), &error);
    }

    ScopedPattern(const ScopedPattern&) = delete;
    ~ScopedPattern() { ReleasePattern(&value); }
};

struct ScopedBytecode {
    BytecodePatternPtr ptr{nullptr};
    ErrorCode error = ErrorCode::NoError;

    ScopedBytecode(YarrPattern& pattern, void* allocator = nullptr, void* lock = nullptr) {
        BytecodePatternPtr* returned = ByteCompile(&ptr, &pattern, allocator, &error, lock);
        Require(returned == &ptr);
    }

    ScopedBytecode(const ScopedBytecode&) = delete;
    ~ScopedBytecode() {
        if (ptr.pointer) ReleaseBytecode(ptr.pointer);
    }
};

void TestPatternConstructionAndMetadata() {
    for (const bool useC2 : {false, true}) {
        ScopedPattern simple("^(foo)(bar)?\\1", FlagBit(PatternFlags::IgnoreCase) | FlagBit(PatternFlags::Multiline), useC2);
        Require(simple.error == ErrorCode::NoError);
        Require(simple.value.numSubpatterns == 2);
        Require(simple.value.body == &simple.value);
        Require(simple.value.flags.storage == (FlagBit(PatternFlags::IgnoreCase) | FlagBit(PatternFlags::Multiline)));
        Require((simple.value.bitfields & YarrPatternBitContainsBOL) != 0);
        Require((simple.value.bitfields & YarrPatternBitContainsBackreferences) != 0);
        Require(simple.value.disjunctions.buffer == &simple.value.disjunctions.inlineBuffer[0]);
        Require(simple.value.disjunctions.capacity == 4);
        Require(simple.value.disjunctions.size == 0);
        Require(simple.value.userCharacterClasses.buffer == nullptr);
        Require(simple.value.captureGroupNames.buffer == nullptr);
        Require(simple.value.namedGroupToParenIndex.table == nullptr);
        Require(simple.value.unicodePropertiesCached.table == nullptr);

        const Text widePattern(Widen("a+b"));
        ScopedPattern wide(widePattern.reference, FlagBit(PatternFlags::Global), useC2);
        Require(wide.error == ErrorCode::NoError);
        Require(wide.value.numSubpatterns == 0);
        Require((wide.value.bitfields & YarrPatternBitContainsBOL) == 0);
        Require((wide.value.bitfields & YarrPatternBitContainsBackreferences) == 0);

        const StringReference nullString{nullptr};
        ScopedPattern emptyNull(nullString, 0, useC2);
        Require(emptyNull.error == ErrorCode::NoError);
        Require(emptyNull.value.numSubpatterns == 0);
    }
}

struct NamedGroupHashEntry {
    StringImpl* key;
    std::uint32_t value;
    std::uint32_t padding;
};

std::u16string ReadGuestString(const StringImpl* impl) {
    Require(impl != nullptr);
    std::u16string out;
    out.reserve(impl->length);
    if ((impl->hashAndFlags & StringImplFlag8Bit) != 0) {
        const auto* bytes = static_cast<const std::uint8_t*>(impl->data);
        for (unsigned i = 0; i < impl->length; ++i) out.push_back(bytes[i]);
    } else {
        const auto* units = static_cast<const char16_t*>(impl->data);
        for (unsigned i = 0; i < impl->length; ++i) out.push_back(units[i]);
    }
    return out;
}

std::uint32_t LookupNamedGroup(const YarrPattern& pattern, const std::u16string& expectedName, const StringImpl*& foundKeyOut) {
    Require(pattern.namedGroupToParenIndex.table != nullptr);
    const auto* table = static_cast<const NamedGroupHashEntry*>(pattern.namedGroupToParenIndex.table);
    const auto* metadata = reinterpret_cast<const std::uint32_t*>(table) - 4;
    const std::uint32_t deletedCount = metadata[0];
    const std::uint32_t keyCount = metadata[1];
    const std::uint32_t sizeMask = metadata[2];
    const std::uint32_t tableSize = metadata[3];
    Require(deletedCount == 0);
    Require(tableSize >= 8 && (tableSize & (tableSize - 1)) == 0);
    Require(sizeMask == tableSize - 1);
    Require(keyCount > 0 && keyCount * 2 < tableSize);

    for (std::uint32_t i = 0; i < tableSize; ++i) {
        if (table[i].key != nullptr && ReadGuestString(table[i].key) == expectedName) {
            foundKeyOut = table[i].key;
            return table[i].value;
        }
    }
    Require(false);
    return 0;
}

void TestNamedCaptureMetadata() {
    {
        ScopedPattern single("(?<word>a)");
        Require(single.error == ErrorCode::NoError);
        Require(single.value.numSubpatterns == 1);
        Require(single.value.captureGroupNames.buffer != nullptr);
        Require(single.value.captureGroupNames.size == 2);
        Require(single.value.captureGroupNames.capacity >= 2);
        const auto* const* names = static_cast<StringImpl* const*>(single.value.captureGroupNames.buffer);
        Require(names[0] == nullptr);
        Require(names[1] != nullptr);
        Require(names[1]->refCount == 4);
        Require((names[1]->hashAndFlags & StringImplFlag8Bit) != 0);
        Require((names[1]->hashAndFlags >> 8) != 0);
        Require(ReadGuestString(names[1]) == u"word");
        const StringImpl* mapKey = nullptr;
        Require(LookupNamedGroup(single.value, u"word", mapKey) == 1);
        Require(mapKey == names[1]);
    }
    {
        ScopedPattern mixed("(x)(?<first>y)(?:z)(?<second>w)(q)");
        Require(mixed.error == ErrorCode::NoError);
        Require(mixed.value.numSubpatterns == 4);
        Require(mixed.value.captureGroupNames.buffer != nullptr);
        Require(mixed.value.captureGroupNames.size == 4);
        const auto* const* names = static_cast<StringImpl* const*>(mixed.value.captureGroupNames.buffer);
        Require(names[0] == nullptr);
        Require(names[1] == nullptr);
        Require(names[2] != nullptr && ReadGuestString(names[2]) == u"first");
        Require(names[3] != nullptr && ReadGuestString(names[3]) == u"second");
        const auto* metadata = reinterpret_cast<const std::uint32_t*>(mixed.value.namedGroupToParenIndex.table) - 4;
        Require(metadata[1] == 2);
        const StringImpl* firstKey = nullptr;
        const StringImpl* secondKey = nullptr;
        Require(LookupNamedGroup(mixed.value, u"first", firstKey) == 2);
        Require(LookupNamedGroup(mixed.value, u"second", secondKey) == 3);
        Require(firstKey == names[2]);
        Require(secondKey == names[3]);
    }
    {
        const Text wideNamed(std::u16string(u"(?<\u03B1>x)"));
        ScopedPattern unicodeName(wideNamed.reference, FlagBit(PatternFlags::Unicode));
        Require(unicodeName.error == ErrorCode::NoError);
        Require(unicodeName.value.captureGroupNames.size == 2);
        const auto* const* names = static_cast<StringImpl* const*>(unicodeName.value.captureGroupNames.buffer);
        Require(names[1] != nullptr);
        Require((names[1]->hashAndFlags & StringImplFlag8Bit) == 0);
        Require(ReadGuestString(names[1]) == u"\u03B1");
        const StringImpl* mapKey = nullptr;
        Require(LookupNamedGroup(unicodeName.value, u"\u03B1", mapKey) == 1);
        Require(mapKey == names[1]);
    }
    {
        ScopedPattern escaped("(?<a\\u0062>x)", FlagBit(PatternFlags::Unicode));
        Require(escaped.error == ErrorCode::NoError);
        const auto* const* names = static_cast<StringImpl* const*>(escaped.value.captureGroupNames.buffer);
        Require(names[1] != nullptr && ReadGuestString(names[1]) == u"ab");
        const StringImpl* mapKey = nullptr;
        Require(LookupNamedGroup(escaped.value, u"ab", mapKey) == 1);
        Require(mapKey == names[1]);
    }
    {
        static std::set<void*> fastLive;
        const Jsc::WtfAbi::PersistenceAllocator fastAllocator{
            [](std::size_t size) -> void* {
                void* p = std::malloc(size ? size : 1);
                if (p) fastLive.insert(p);
                return p;
            },
            [](void* p) {
                if (!p) return;
                Require(fastLive.erase(p) == 1);
                std::free(p);
            },
        };
        RegisterPersistenceAllocator_nid_no_patch(&fastAllocator);
        {
            ScopedPattern fastPattern("(?<fast>a)");
            Require(fastPattern.error == ErrorCode::NoError);
            Require(fastLive.size() == 3);
            const StringImpl* mapKey = nullptr;
            Require(LookupNamedGroup(fastPattern.value, u"fast", mapKey) == 1);

            const Text replacement("(?<next>b)(?<tail>c)");
            ErrorCode replaceError = ErrorCode::NoError;
            ConstructC2(&fastPattern.value, &replacement.reference, MakeFlags(0), &replaceError);
            Require(replaceError == ErrorCode::NoError);
            Require(fastLive.size() == 4);
            Require(fastPattern.value.captureGroupNames.size == 3);
            const StringImpl* nextKey = nullptr;
            const StringImpl* tailKey = nullptr;
            Require(LookupNamedGroup(fastPattern.value, u"next", nextKey) == 1);
            Require(LookupNamedGroup(fastPattern.value, u"tail", tailKey) == 2);

            const Text unnamed("abc");
            ConstructC1(&fastPattern.value, &unnamed.reference, MakeFlags(0), &replaceError);
            Require(replaceError == ErrorCode::NoError);
            Require(fastLive.empty());
            Require(fastPattern.value.captureGroupNames.buffer == nullptr);
            Require(fastPattern.value.namedGroupToParenIndex.table == nullptr);
        }
        RegisterPersistenceAllocator_nid_no_patch(nullptr);
        Require(fastLive.empty());
    }
    {
        ScopedPattern reused("(?<first>a)");
        Require(reused.error == ErrorCode::NoError);
        const Text second("(?<second>b)");
        ErrorCode err = ErrorCode::NoError;
        ConstructC2(&reused.value, &second.reference, MakeFlags(0), &err);
        Require(err == ErrorCode::NoError);
        const StringImpl* mapKey = nullptr;
        Require(LookupNamedGroup(reused.value, u"second", mapKey) == 1);
    }
}

void TestPatternErrors() {
    {
        ScopedPattern p("(abc");
        Require(p.error == ErrorCode::MissingParentheses);
        Require(p.value.body == nullptr);
    }
    {
        ScopedPattern p("abc)");
        Require(p.error == ErrorCode::ParenthesesUnmatched);
    }
    {
        ScopedPattern p("[abc");
        Require(p.error == ErrorCode::CharacterClassUnmatched);
    }
    {
        ScopedPattern p("[z-a]");
        Require(p.error == ErrorCode::CharacterClassRangeOutOfOrder);
    }
    {
        ScopedPattern p("*abc");
        Require(p.error == ErrorCode::QuantifierWithoutAtom);
    }
    {
        ScopedPattern p("a{5,2}");
        Require(p.error == ErrorCode::QuantifierOutOfOrder);
    }
    {
        ScopedPattern p("(?x)abc");
        Require(p.error == ErrorCode::ParenthesesTypeInvalid);
    }
    {
        ScopedPattern p("(?<=a)b");
        Require(p.error == ErrorCode::ParenthesesTypeInvalid);
    }
    {
        ScopedPattern p("(?<a>x)(?<a>y)");
        Require(p.error == ErrorCode::DuplicateGroupName);
    }
    {
        ScopedPattern p("(?<a>x)|(?<a>y)");
        Require(p.error == ErrorCode::DuplicateGroupName);
    }
    {
        ScopedPattern p("\\p{NotAProperty}", FlagBit(PatternFlags::Unicode));
        Require(p.error == ErrorCode::InvalidUnicodePropertyExpression);
    }
    {
        ScopedPattern p("abc\\");
        Require(p.error == ErrorCode::EscapeUnterminated);
    }
    {
        ScopedPattern p("abc", FlagBit(PatternFlags::DeletedValue));
        Require(p.error == ErrorCode::InvalidRegularExpressionFlags);
    }
    {
        ScopedPattern invalid("(unclosed");
        Require(invalid.error == ErrorCode::MissingParentheses);
        ScopedBytecode compiled(invalid.value);
        Require(compiled.ptr.pointer == nullptr);
        Require(compiled.error == ErrorCode::MissingParentheses);
    }
    {
        ScopedPattern p("\\u0041\\q", FlagBit(PatternFlags::Unicode));
        Require(p.error == ErrorCode::InvalidIdentityEscape);
    }
    {
        ScopedPattern p("\\u0041\\u12", FlagBit(PatternFlags::Unicode));
        Require(p.error == ErrorCode::InvalidUnicodeEscape);
    }
    {
        ScopedPattern p("\\u0041\\u{110000}", FlagBit(PatternFlags::Unicode));
        Require(p.error == ErrorCode::InvalidUnicodeCodePointEscape);
    }
    {
        ScopedPattern p("\\u0041\\c1", FlagBit(PatternFlags::Unicode));
        Require(p.error == ErrorCode::InvalidControlLetterEscape);
    }
    {
        std::string manyCaptures;
        manyCaptures.reserve(255 * 3);
        for (int i = 0; i < 255; ++i) manyCaptures += "(a)";
        const Text text(manyCaptures);
        YarrPattern target{};
        ErrorCode err = ErrorCode::NoError;
        Require(Throws<std::runtime_error>([&]() { ConstructC1(&target, &text.reference, MakeFlags(0), &err); }));
    }
    {
        const std::string maxValid(1u << 20, 'a');
        ScopedPattern atLimit(maxValid);
        Require(atLimit.error == ErrorCode::NoError);
        Require(atLimit.value.body == &atLimit.value);
    }
    {
        auto* invalidPtr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1000));
        StringImpl overLimitImpl{2, (1u << 20) + 1u, invalidPtr, StringImplFlag8Bit};
        StringReference overLimitRef{&overLimitImpl};
        ScopedPattern overLimit(overLimitRef);
        Require(overLimit.error == ErrorCode::PatternTooLarge);
        Require(overLimit.value.body == nullptr);
    }
    {
        std::string unterminated;
        unterminated.reserve(300000);
        for (int i = 0; i < 100000; ++i) unterminated += "(?<";
        ScopedPattern p(unterminated);
        Require(p.error != ErrorCode::NoError);
        Require(p.value.body == nullptr);
    }
}

void TestByteCompileAndInterpret() {
    int dummyAllocator = 0;
    int dummyLock = 0;
    ScopedPattern pattern("(ab)(c)?(d+)", FlagBit(PatternFlags::IgnoreCase));
    Require(pattern.error == ErrorCode::NoError);
    ScopedBytecode compiled(pattern.value, &dummyAllocator, &dummyLock);
    Require(compiled.error == ErrorCode::NoError);
    Require(compiled.ptr.pointer != nullptr);
    Require(compiled.ptr.pointer->body == compiled.ptr.pointer);
    Require(compiled.ptr.pointer->allocator == &dummyAllocator);
    Require(compiled.ptr.pointer->lock == &dummyLock);
    Require(compiled.ptr.pointer->flags.storage == FlagBit(PatternFlags::IgnoreCase));

    for (const bool wide : {false, true}) {
        const Text narrowInput(std::string("xxABddd yyABcD"));
        const Text wideInput(Widen("xxABddd yyABcD"));
        const StringReference& input = wide ? wideInput.reference : narrowInput.reference;

        std::array<unsigned, 8> output = {11, 22, 33, 44, 55, 66, 77, 88};
        Require(Interpret(compiled.ptr.pointer, &input, 0, output.data()) == 2);
        Require(output[0] == 2 && output[1] == 7);
        Require(output[2] == 2 && output[3] == 4);
        Require(output[4] == OffsetNoMatch);
        Require(output[6] == 4 && output[7] == 7);

        output.fill(99);
        Require(Interpret(compiled.ptr.pointer, &input, 5, output.data()) == 10);
        Require(output[0] == 10 && output[1] == 14);
        Require(output[2] == 10 && output[3] == 12);
        Require(output[4] == 12 && output[5] == 13);
        Require(output[6] == 13 && output[7] == 14);

        output.fill(99);
        Require(Interpret(compiled.ptr.pointer, &input, 12, output.data()) == OffsetNoMatch);
        Require(output[0] == OffsetNoMatch);
        Require(output[2] == OffsetNoMatch);
        Require(output[4] == OffsetNoMatch);
        Require(output[6] == OffsetNoMatch);

        output.fill(123);
        Require(Interpret(compiled.ptr.pointer, &input, 15, output.data()) == OffsetNoMatch);
        Require(output[0] == 123);
        Require(Interpret(compiled.ptr.pointer, &input, 15, nullptr) == OffsetNoMatch);
    }
}

void TestFlagsAndUnicodeExecution() {
    {
        ScopedPattern sticky("foo", FlagBit(PatternFlags::Sticky));
        Require(sticky.error == ErrorCode::NoError);
        ScopedBytecode compiled(sticky.value);
        Require(compiled.error == ErrorCode::NoError);
        const Text input(std::string("xxfoo"));
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 0, output.data()) == OffsetNoMatch);
        Require(Interpret(compiled.ptr.pointer, &input.reference, 2, output.data()) == 2);
        Require(output[0] == 2 && output[1] == 5);
    }
    {
        ScopedPattern dotAll("a.b", FlagBit(PatternFlags::DotAll));
        Require(dotAll.error == ErrorCode::NoError);
        ScopedBytecode compiled(dotAll.value);
        const Text input(std::string("a\nb"));
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 0, output.data()) == 0);
        Require(output[0] == 0 && output[1] == 3);
    }
    {
        ScopedPattern noDotAll("a.b", 0);
        Require(noDotAll.error == ErrorCode::NoError);
        ScopedBytecode compiled(noDotAll.value);
        const Text input(std::string("a\nb"));
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 0, output.data()) == OffsetNoMatch);
    }
    {
        ScopedPattern multiline("^bar$", FlagBit(PatternFlags::Multiline));
        Require(multiline.error == ErrorCode::NoError);
        ScopedBytecode compiled(multiline.value);
        const Text input(std::string("foo\nbar\nbaz"));
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 0, output.data()) == 4);
        Require(output[0] == 4 && output[1] == 7);
    }
    {
        ScopedPattern unicodeProp("\\p{Script=Greek}+", FlagBit(PatternFlags::Unicode));
        Require(unicodeProp.error == ErrorCode::NoError);
        ScopedBytecode compiled(unicodeProp.value);
        const std::u16string text16 = u"abc\u03B1\u03B2\u03B3xyz";
        const Text input(text16);
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 0, output.data()) == 3);
        Require(output[0] == 3 && output[1] == 6);
    }
    {
        ScopedPattern emptyPattern("", 0);
        Require(emptyPattern.error == ErrorCode::NoError);
        ScopedBytecode compiled(emptyPattern.value);
        const Text input(std::string("abc"));
        std::array<unsigned, 2> output{};
        Require(Interpret(compiled.ptr.pointer, &input.reference, 3, output.data()) == 3);
        Require(output[0] == 3 && output[1] == 3);
        const StringReference nullInput{nullptr};
        Require(Interpret(compiled.ptr.pointer, &nullInput, 0, output.data()) == 0);
        Require(output[0] == 0 && output[1] == 0);
    }
}

void TestUnicodeMatchProperty() {
    const auto match8 = [](const std::string& s) {
        const Text text(s);
        return MatchProperty(&text.reference);
    };
    const auto match16 = [](const std::string& s) {
        const Text text(Widen(s));
        return MatchProperty(&text.reference);
    };

    const auto idOf = [](const OptionalBuiltInCharacterClassID& entry) -> std::uint32_t {
        Require(entry.hasValue);
        return static_cast<std::uint32_t>(entry.value);
    };

    const auto alpha = match8("Alphabetic");
    const auto alphaAlias = match16("Alpha");
    Require(idOf(alpha) == 47 && idOf(alphaAlias) == 47);

    const auto ws1 = match8("White_Space");
    const auto ws2 = match8("WSpace");
    const auto ws3 = match16("space");
    Require(ws1.hasValue && ws2.hasValue && ws3.hasValue);
    Require(ws1.value == ws2.value && ws2.value == ws3.value);
    Require(ws1.value != alpha.value);

    const auto ascii = match8("ASCII");
    const auto any = match8("Any");
    const auto assigned = match8("Assigned");
    const auto bidiMirrored = match8("Bidi_Mirrored");
    const auto emoji = match8("Emoji");
    const auto extPict = match8("Extended_Pictographic");
    const auto extPictAlias = match8("ExtPict");
    Require(idOf(any) == 4);
    Require(idOf(ascii) == 5);
    Require(idOf(assigned) == 6);
    Require(idOf(bidiMirrored) == 45);
    Require(emoji.hasValue);
    Require(idOf(extPict) == 94 && idOf(extPictAlias) == 94);

    Require(idOf(match8("Other")) == 7 && idOf(match8("C")) == 7);
    Require(idOf(match8("Unassigned")) == 8 && idOf(match8("Cn")) == 8);
    Require(idOf(match8("Letter")) == 9 && idOf(match8("L")) == 9);
    Require(idOf(match8("Cased_Letter")) == 10 && idOf(match8("LC")) == 10);

    const auto lu = match8("Lu");
    const auto upperLetter = match16("Uppercase_Letter");
    Require(lu.hasValue && upperLetter.hasValue && lu.value == upperLetter.value);

    const auto nd = match8("Nd");
    const auto decNum = match8("Decimal_Number");
    const auto digit = match8("digit");
    Require(nd.hasValue && decNum.hasValue && digit.hasValue);
    Require(nd.value == decNum.value && decNum.value == digit.value);

    const auto cc = match8("Cc");
    const auto ctrl = match8("Control");
    const auto cntrl = match8("cntrl");
    Require(idOf(cc) == 11 && idOf(ctrl) == 11 && idOf(cntrl) == 11);

    const auto mark = match8("M");
    const auto markLong = match8("Mark");
    const auto combMark = match8("Combining_Mark");
    Require(mark.hasValue && markLong.hasValue && combMark.hasValue);
    Require(mark.value == markLong.value && markLong.value == combMark.value);

    Require(!match8("ascii").hasValue);
    Require(!match8("lu").hasValue);
    Require(!match8("General_Category").hasValue);
    Require(!match8("Script").hasValue);
    Require(!match8("Latin").hasValue);
    Require(!match8("").hasValue);
    Require(!match8("UnknownProperty").hasValue);

    const StringReference nullString{nullptr};
    Require(!MatchProperty(&nullString).hasValue);

    const Text nonAscii(std::u16string(u"Alphabetic\u00E9"));
    Require(!MatchProperty(&nonAscii.reference).hasValue);
}

void TestUnicodeMatchPropertyValue() {
    const auto matchPV8 = [](const std::string& name, const std::string& value) {
        const Text nameText(name);
        const Text valueText(value);
        return MatchPropertyValue(&nameText.reference, &valueText.reference);
    };
    const auto matchPV16 = [](const std::string& name, const std::string& value) {
        const Text nameText(Widen(name));
        const Text valueText(Widen(value));
        return MatchPropertyValue(&nameText.reference, &valueText.reference);
    };

    const auto gcLu = matchPV8("General_Category", "Uppercase_Letter");
    const auto gcLuShort = matchPV16("gc", "Lu");
    const Text luText(std::string("Lu"));
    const auto loneLu = MatchProperty(&luText.reference);
    Require(gcLu.hasValue && gcLuShort.hasValue && loneLu.hasValue);
    Require(gcLu.value == gcLuShort.value && gcLu.value == loneLu.value);

    Require(!matchPV8("General_Category", "ASCII").hasValue);
    Require(!matchPV8("gc", "Emoji").hasValue);
    Require(!matchPV8("general_category", "Lu").hasValue);

    const auto idOf = [](const OptionalBuiltInCharacterClassID& entry) -> std::uint32_t {
        Require(entry.hasValue);
        return static_cast<std::uint32_t>(entry.value);
    };

    const auto scLatin = matchPV8("Script", "Latin");
    const auto scLatn = matchPV16("sc", "Latn");
    Require(idOf(scLatin) == 97 && idOf(scLatn) == 97);

    const auto scxLatin = matchPV8("Script_Extensions", "Latin");
    const auto scxLatn = matchPV16("scx", "Latn");
    Require(idOf(scxLatin) == 251 && idOf(scxLatn) == 251);
    Require(scLatin.value != scxLatin.value);

    const auto scGreek = matchPV8("Script", "Greek");
    const auto scGrek = matchPV8("sc", "Grek");
    Require(idOf(scGreek) == 98 && idOf(scGrek) == 98);
    Require(scGreek.value != scLatin.value);

    const auto scHan = matchPV8("Script", "Han");
    const auto scHani = matchPV8("sc", "Hani");
    const auto scxHan = matchPV8("Script_Extensions", "Han");
    const auto scxHani = matchPV8("scx", "Hani");
    Require(idOf(scHan) == 131 && idOf(scHani) == 131);
    Require(idOf(scxHan) == 250 && idOf(scxHani) == 250);

    const auto scCommon = matchPV8("Script", "Common");
    const auto scZyyy = matchPV8("sc", "Zyyy");
    const auto scxCommon = matchPV8("scx", "Common");
    Require(idOf(scCommon) == 96 && idOf(scZyyy) == 96);
    Require(idOf(scxCommon) == 244);

    const auto scInherited = matchPV8("Script", "Inherited");
    const auto scZinh = matchPV8("sc", "Zinh");
    const auto scQaai = matchPV8("sc", "Qaai");
    const auto scxQaai = matchPV8("scx", "Qaai");
    Require(idOf(scInherited) == 136 && idOf(scZinh) == 136 && idOf(scQaai) == 136);
    Require(idOf(scxQaai) == 245);

    Require(!matchPV8("Script", "Unknown").hasValue);
    Require(!matchPV8("sc", "Unknown").hasValue);
    Require(!matchPV8("Script", "Zzzz").hasValue);
    Require(!matchPV8("sc", "Zzzz").hasValue);
    Require(!matchPV8("Script_Extensions", "Unknown").hasValue);
    Require(!matchPV8("scx", "Unknown").hasValue);
    Require(!matchPV8("Script_Extensions", "Zzzz").hasValue);
    Require(!matchPV8("scx", "Zzzz").hasValue);

    for (const char* icuOnly : {"Jpan", "Hans", "Hant", "Kore", "Hrkt"}) {
        Require(!matchPV8("Script", icuOnly).hasValue);
        Require(!matchPV8("sc", icuOnly).hasValue);
        Require(!matchPV8("Script_Extensions", icuOnly).hasValue);
        Require(!matchPV8("scx", icuOnly).hasValue);
    }

    Require(!matchPV8("Script", "latin").hasValue);
    Require(!matchPV8("Script", "latn").hasValue);
    Require(!matchPV8("script", "Latin").hasValue);
    Require(!matchPV8("Script", "NotAScript").hasValue);
    Require(!matchPV8("Block", "Basic_Latin").hasValue);
    Require(!matchPV8("", "Latin").hasValue);
    Require(!matchPV8("Script", "").hasValue);

    const StringReference nullString{nullptr};
    const Text scriptText(std::string("Script"));
    Require(!MatchPropertyValue(&nullString, &scriptText.reference).hasValue);
    Require(!MatchPropertyValue(&scriptText.reference, &nullString).hasValue);
}

void TestInvalidPointersAndErrnoPreservation() {
    const Text validPattern(std::string("a+"));
    YarrPattern pattern{};
    ErrorCode error = ErrorCode::NoError;
    BytecodePatternPtr ptr{nullptr};
    auto* invalidPtr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1000));

    errno = EAGAIN;
    Require(Throws<std::invalid_argument>([&]() { ConstructC1(nullptr, &validPattern.reference, MakeFlags(0), &error); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ConstructC2(static_cast<YarrPattern*>(invalidPtr), &validPattern.reference, MakeFlags(0), &error); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ConstructC1(&pattern, nullptr, MakeFlags(0), &error); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ConstructC1(&pattern, &validPattern.reference, MakeFlags(0), nullptr); }));
    Require(errno == EAGAIN);

    StringImpl badImpl{2, 3, nullptr, StringImplFlag8Bit};
    StringReference badRef{&badImpl};
    Require(Throws<std::invalid_argument>([&]() { ConstructC1(&pattern, &badRef, MakeFlags(0), &error); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ByteCompile(nullptr, &pattern, nullptr, &error, nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ByteCompile(&ptr, nullptr, nullptr, &error, nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ByteCompile(&ptr, &pattern, nullptr, nullptr, nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { ByteCompile(&ptr, &pattern, nullptr, &error, nullptr); }));
    Require(errno == EAGAIN);

    ScopedPattern good("a+");
    ScopedBytecode compiled(good.value);
    std::array<unsigned, 2> output{};
    Require(Throws<std::invalid_argument>([&]() { Interpret(nullptr, &validPattern.reference, 0, output.data()); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { Interpret(static_cast<BytecodePattern*>(invalidPtr), &validPattern.reference, 0, output.data()); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { Interpret(compiled.ptr.pointer, nullptr, 0, output.data()); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { Interpret(compiled.ptr.pointer, &validPattern.reference, 0, nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { Interpret(compiled.ptr.pointer, &validPattern.reference, 0, static_cast<unsigned*>(invalidPtr)); }));
    Require(errno == EAGAIN);

    StringImpl outOfRangeImpl{2, 4, invalidPtr, StringImplFlag8Bit};
    StringReference outOfRangeRef{&outOfRangeImpl};
    Require(Interpret(compiled.ptr.pointer, &outOfRangeRef, 5, output.data()) == OffsetNoMatch);
    Require(errno == EAGAIN);

    StringImpl oversizedImpl{2, 0x80000001u, invalidPtr, StringImplFlag8Bit};
    StringReference oversizedRef{&oversizedImpl};
    Require(Interpret(compiled.ptr.pointer, &oversizedRef, 0, output.data()) == OffsetNoMatch);
    Require(errno == EAGAIN);

    StringImpl overBudget8Impl{2, (64u * 1024u * 1024u) + 1u, invalidPtr, StringImplFlag8Bit};
    StringReference overBudget8Ref{&overBudget8Impl};
    Require(Throws<std::length_error>([&]() { Interpret(compiled.ptr.pointer, &overBudget8Ref, 0, output.data()); }));
    Require(errno == EAGAIN);

    StringImpl overBudget16Impl{2, (32u * 1024u * 1024u) + 1u, invalidPtr, 0};
    StringReference overBudget16Ref{&overBudget16Impl};
    Require(Throws<std::length_error>([&]() { Interpret(compiled.ptr.pointer, &overBudget16Ref, 0, output.data()); }));
    Require(errno == EAGAIN);

    StringImpl smallUnreadableImpl{2, 1024u, invalidPtr, StringImplFlag8Bit};
    StringReference smallUnreadableRef{&smallUnreadableImpl};
    Require(Throws<std::invalid_argument>([&]() { Interpret(compiled.ptr.pointer, &smallUnreadableRef, 0, output.data()); }));
    Require(errno == EAGAIN);
    Require(Throws<std::invalid_argument>([&]() { ConstructC1(&pattern, &smallUnreadableRef, MakeFlags(0), &error); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchProperty(nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchProperty(static_cast<const StringReference*>(invalidPtr)); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchProperty(&badRef); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchPropertyValue(nullptr, &validPattern.reference); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchPropertyValue(&validPattern.reference, nullptr); }));
    Require(errno == EAGAIN);

    Require(Throws<std::invalid_argument>([&]() { MatchPropertyValue(&validPattern.reference, &badRef); }));
    Require(errno == EAGAIN);
}

std::set<void*> live;

void* APS5_VABI TestAllocate(std::size_t size) {
    void* pointer = std::malloc(size ? size : 1);
    if (pointer) live.insert(pointer);
    return pointer;
}

void APS5_VABI TestFree(void* pointer) {
    if (!pointer) return;
    if (live.erase(pointer) != 1) std::abort();
    std::free(pointer);
}

void* APS5_VABI TestCalloc(std::size_t count, std::size_t size) {
    void* pointer = TestAllocate(count * size);
    if (pointer) std::memset(pointer, 0, count * size);
    return pointer;
}

void* APS5_VABI TestReallocate(void*, std::size_t) { std::abort(); }
void* APS5_VABI TestAlign(std::size_t, std::size_t size) { return TestAllocate(size); }
void* APS5_VABI TestRealign(void*, std::size_t, std::size_t) { std::abort(); }
int APS5_VABI TestPosixAlign(void** pointer, std::size_t, std::size_t size) {
    *pointer = TestAllocate(size);
    return *pointer ? 0 : 12;
}

} // namespace

int main() {
    const std::array<void*, 10> api{
        reinterpret_cast<void*>(&TestAllocate), reinterpret_cast<void*>(&TestFree),
        reinterpret_cast<void*>(&TestCalloc), reinterpret_cast<void*>(&TestReallocate),
        reinterpret_cast<void*>(&TestAlign), reinterpret_cast<void*>(&TestRealign),
        reinterpret_cast<void*>(&TestPosixAlign), nullptr, nullptr, nullptr};
    ApplicationHeapRegister_nid_no_patch(api.data());
    TestPatternConstructionAndMetadata();
    TestNamedCaptureMetadata();
    TestPatternErrors();
    TestByteCompileAndInterpret();
    TestFlagsAndUnicodeExecution();
    TestUnicodeMatchProperty();
    TestUnicodeMatchPropertyValue();
    TestInvalidPointersAndErrnoPreservation();
    Require(live.empty());
    return 0;
}
