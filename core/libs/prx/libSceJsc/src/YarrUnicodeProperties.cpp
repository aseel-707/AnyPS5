// Derived from Source/JavaScriptCore/yarr/YarrUnicodeProperties.cpp@c55364d53f971f63a709976f168d932d558b8909
/*
 * Copyright (C) 2017 Apple Inc. All rights reserved.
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
#include "prx/libc/include/General.hpp"

#include <unicode/uchar.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Jsc::WtfAbi::StringImpl;
using Jsc::WtfAbi::StringImplFlag8Bit;
using Jsc::YarrAbi::BuiltInCharacterClassID;
using Jsc::YarrAbi::OptionalBuiltInCharacterClassID;
using Jsc::YarrAbi::StringReference;

struct PropertyEntry {
    std::string_view name;
    std::uint32_t index;
};

constexpr std::uint32_t BaseUnicodeId = static_cast<std::uint32_t>(BuiltInCharacterClassID::BaseUnicodePropertyID);
constexpr std::uint32_t GeneralCategoryOffset = 64;
constexpr std::uint32_t ScriptOffset = 1000;
constexpr std::uint32_t ScriptExtensionOffset = 2000;
constexpr unsigned MaxPropertyNameLength = 64;

constexpr PropertyEntry BinaryProperties[] = {
    {"Alphabetic", 0}, {"Alpha", 0},
    {"Any", 1},
    {"ASCII", 2},
    {"ASCII_Hex_Digit", 3}, {"AHex", 3},
    {"Assigned", 4},
    {"Bidi_Control", 5}, {"Bidi_C", 5},
    {"Bidi_Mirrored", 6}, {"Bidi_M", 6},
    {"Case_Ignorable", 7}, {"CI", 7},
    {"Cased", 8},
    {"Changes_When_Casefolded", 9}, {"CWCF", 9},
    {"Changes_When_Casemapped", 10}, {"CWCM", 10},
    {"Changes_When_Lowercased", 11}, {"CWL", 11},
    {"Changes_When_NFKC_Casefolded", 12}, {"CWKCF", 12},
    {"Changes_When_Titlecased", 13}, {"CWT", 13},
    {"Changes_When_Uppercased", 14}, {"CWU", 14},
    {"Dash", 15},
    {"Default_Ignorable_Code_Point", 16}, {"DI", 16},
    {"Deprecated", 17}, {"Dep", 17},
    {"Diacritic", 18}, {"Dia", 18},
    {"Emoji", 19},
    {"Emoji_Component", 20}, {"EComp", 20},
    {"Emoji_Modifier_Base", 21}, {"EBase", 21},
    {"Emoji_Modifier", 22}, {"EMod", 22},
    {"Emoji_Presentation", 23}, {"EPres", 23},
    {"Extended_Pictographic", 24}, {"ExtPict", 24},
    {"Extender", 25}, {"Ext", 25},
    {"Grapheme_Base", 26}, {"Gr_Base", 26},
    {"Grapheme_Extend", 27}, {"Gr_Ext", 27},
    {"Hex_Digit", 28}, {"Hex", 28},
    {"ID_Continue", 29}, {"IDC", 29},
    {"ID_Start", 30}, {"IDS", 30},
    {"Ideographic", 31}, {"Ideo", 31},
    {"IDS_Binary_Operator", 32}, {"IDSB", 32},
    {"IDS_Trinary_Operator", 33}, {"IDST", 33},
    {"Join_Control", 34}, {"Join_C", 34},
    {"Logical_Order_Exception", 35}, {"LOE", 35},
    {"Lowercase", 36}, {"Lower", 36},
    {"Math", 37},
    {"Noncharacter_Code_Point", 38}, {"NChar", 38},
    {"Pattern_Syntax", 39}, {"Pat_Syn", 39},
    {"Pattern_White_Space", 40}, {"Pat_WS", 40},
    {"Quotation_Mark", 41}, {"QMark", 41},
    {"Radical", 42},
    {"Regional_Indicator", 43}, {"RI", 43},
    {"Sentence_Terminal", 44}, {"STerm", 44},
    {"Soft_Dotted", 45}, {"SD", 45},
    {"Terminal_Punctuation", 46}, {"Term", 46},
    {"Unified_Ideograph", 47}, {"UIdeo", 47},
    {"Uppercase", 48}, {"Upper", 48},
    {"Variation_Selector", 49}, {"VS", 49},
    {"White_Space", 50}, {"WSpace", 50}, {"space", 50},
    {"XID_Continue", 51}, {"XIDC", 51},
    {"XID_Start", 52}, {"XIDS", 52},
};

constexpr PropertyEntry GeneralCategories[] = {
    {"C", GeneralCategoryOffset + 0}, {"Other", GeneralCategoryOffset + 0},
    {"Cc", GeneralCategoryOffset + 1}, {"Control", GeneralCategoryOffset + 1}, {"cntrl", GeneralCategoryOffset + 1},
    {"Cf", GeneralCategoryOffset + 2}, {"Format", GeneralCategoryOffset + 2},
    {"Cn", GeneralCategoryOffset + 3}, {"Unassigned", GeneralCategoryOffset + 3},
    {"Co", GeneralCategoryOffset + 4}, {"Private_Use", GeneralCategoryOffset + 4},
    {"Cs", GeneralCategoryOffset + 5}, {"Surrogate", GeneralCategoryOffset + 5},
    {"L", GeneralCategoryOffset + 6}, {"Letter", GeneralCategoryOffset + 6},
    {"LC", GeneralCategoryOffset + 7}, {"Cased_Letter", GeneralCategoryOffset + 7},
    {"Ll", GeneralCategoryOffset + 8}, {"Lowercase_Letter", GeneralCategoryOffset + 8},
    {"Lm", GeneralCategoryOffset + 9}, {"Modifier_Letter", GeneralCategoryOffset + 9},
    {"Lo", GeneralCategoryOffset + 10}, {"Other_Letter", GeneralCategoryOffset + 10},
    {"Lt", GeneralCategoryOffset + 11}, {"Titlecase_Letter", GeneralCategoryOffset + 11},
    {"Lu", GeneralCategoryOffset + 12}, {"Uppercase_Letter", GeneralCategoryOffset + 12},
    {"M", GeneralCategoryOffset + 13}, {"Mark", GeneralCategoryOffset + 13}, {"Combining_Mark", GeneralCategoryOffset + 13},
    {"Mc", GeneralCategoryOffset + 14}, {"Spacing_Mark", GeneralCategoryOffset + 14},
    {"Me", GeneralCategoryOffset + 15}, {"Enclosing_Mark", GeneralCategoryOffset + 15},
    {"Mn", GeneralCategoryOffset + 16}, {"Nonspacing_Mark", GeneralCategoryOffset + 16},
    {"N", GeneralCategoryOffset + 17}, {"Number", GeneralCategoryOffset + 17},
    {"Nd", GeneralCategoryOffset + 18}, {"Decimal_Number", GeneralCategoryOffset + 18}, {"digit", GeneralCategoryOffset + 18},
    {"Nl", GeneralCategoryOffset + 19}, {"Letter_Number", GeneralCategoryOffset + 19},
    {"No", GeneralCategoryOffset + 20}, {"Other_Number", GeneralCategoryOffset + 20},
    {"P", GeneralCategoryOffset + 21}, {"Punctuation", GeneralCategoryOffset + 21}, {"punct", GeneralCategoryOffset + 21},
    {"Pc", GeneralCategoryOffset + 22}, {"Connector_Punctuation", GeneralCategoryOffset + 22},
    {"Pd", GeneralCategoryOffset + 23}, {"Dash_Punctuation", GeneralCategoryOffset + 23},
    {"Pe", GeneralCategoryOffset + 24}, {"Close_Punctuation", GeneralCategoryOffset + 24},
    {"Pf", GeneralCategoryOffset + 25}, {"Final_Punctuation", GeneralCategoryOffset + 25},
    {"Pi", GeneralCategoryOffset + 26}, {"Initial_Punctuation", GeneralCategoryOffset + 26},
    {"Po", GeneralCategoryOffset + 27}, {"Other_Punctuation", GeneralCategoryOffset + 27},
    {"Ps", GeneralCategoryOffset + 28}, {"Open_Punctuation", GeneralCategoryOffset + 28},
    {"S", GeneralCategoryOffset + 29}, {"Symbol", GeneralCategoryOffset + 29},
    {"Sc", GeneralCategoryOffset + 30}, {"Currency_Symbol", GeneralCategoryOffset + 30},
    {"Sk", GeneralCategoryOffset + 31}, {"Modifier_Symbol", GeneralCategoryOffset + 31},
    {"Sm", GeneralCategoryOffset + 32}, {"Math_Symbol", GeneralCategoryOffset + 32},
    {"So", GeneralCategoryOffset + 33}, {"Other_Symbol", GeneralCategoryOffset + 33},
    {"Z", GeneralCategoryOffset + 34}, {"Separator", GeneralCategoryOffset + 34},
    {"Zl", GeneralCategoryOffset + 35}, {"Line_Separator", GeneralCategoryOffset + 35},
    {"Zp", GeneralCategoryOffset + 36}, {"Paragraph_Separator", GeneralCategoryOffset + 36},
    {"Zs", GeneralCategoryOffset + 37}, {"Space_Separator", GeneralCategoryOffset + 37},
};

void RequireGuestCopy(bool copied, int savedErrno, const char* message) {
    errno = savedErrno;
    if (!copied) throw std::invalid_argument(message);
}

bool ReadAsciiString(const StringReference* reference, const char* context, std::string& out) {
    out.clear();
    if (!reference) throw std::invalid_argument(std::string(context) + ": null string reference");
    const int savedErrno = errno;
    StringReference localReference{};
    RequireGuestCopy(GuestCopyIn_nid_no_patch(&localReference, reference, sizeof(localReference)), savedErrno,
        (std::string(context) + ": unreadable string reference").c_str());
    if (!localReference.impl) {
        errno = savedErrno;
        return false;
    }
    StringImpl impl{};
    RequireGuestCopy(GuestCopyIn_nid_no_patch(&impl, localReference.impl, sizeof(impl)), savedErrno,
        (std::string(context) + ": unreadable StringImpl").c_str());
    if (impl.length == 0) {
        errno = savedErrno;
        return false;
    }
    if (!impl.data) {
        errno = savedErrno;
        throw std::invalid_argument(std::string(context) + ": string with null characters and a nonzero length");
    }
    const bool is8Bit = (impl.hashAndFlags & StringImplFlag8Bit) != 0;
    const unsigned sampleLength = std::min(impl.length, MaxPropertyNameLength);
    if (is8Bit) {
        std::vector<std::uint8_t> bytes(sampleLength);
        RequireGuestCopy(GuestCopyIn_nid_no_patch(bytes.data(), impl.data, sampleLength), savedErrno,
            (std::string(context) + ": unreadable 8-bit string data").c_str());
        errno = savedErrno;
        if (impl.length > MaxPropertyNameLength) return false;
        out.reserve(sampleLength);
        for (const std::uint8_t unit : bytes) {
            if (unit == 0 || unit >= 0x80) return false;
            out.push_back(static_cast<char>(unit));
        }
        return true;
    }
    std::vector<char16_t> units(sampleLength);
    RequireGuestCopy(GuestCopyIn_nid_no_patch(units.data(), impl.data, static_cast<std::size_t>(sampleLength) * sizeof(char16_t)), savedErrno,
        (std::string(context) + ": unreadable 16-bit string data").c_str());
    errno = savedErrno;
    if (impl.length > MaxPropertyNameLength) return false;
    out.reserve(sampleLength);
    for (const char16_t unit : units) {
        if (unit == 0 || unit >= 0x80) return false;
        out.push_back(static_cast<char>(unit));
    }
    return true;
}

template<std::size_t TCount>
bool LookupTable(const PropertyEntry (&table)[TCount], std::string_view key, std::uint32_t& indexOut) {
    for (const PropertyEntry& entry : table) {
        if (entry.name == key) {
            indexOut = entry.index;
            return true;
        }
    }
    return false;
}

bool LookupScript(std::string_view key, std::uint32_t& scriptCodeOut) {
    std::string nullTerminated(key);
    const std::int32_t code = u_getPropertyValueEnum(UCHAR_SCRIPT, nullTerminated.c_str());
    if (code < 0 || code == UCHAR_INVALID_CODE) return false;
    for (int choiceIndex = static_cast<int>(U_SHORT_PROPERTY_NAME); choiceIndex < static_cast<int>(U_LONG_PROPERTY_NAME) + 8; ++choiceIndex) {
        const char* alias = u_getPropertyValueName(UCHAR_SCRIPT, code, static_cast<UPropertyNameChoice>(choiceIndex));
        if (!alias) {
            if (choiceIndex > static_cast<int>(U_LONG_PROPERTY_NAME)) break;
            continue;
        }
        if (key == alias) {
            scriptCodeOut = static_cast<std::uint32_t>(code);
            return true;
        }
    }
    return false;
}

OptionalBuiltInCharacterClassID MakeClassId(std::uint32_t index) {
    return OptionalBuiltInCharacterClassID(true, static_cast<BuiltInCharacterClassID>(BaseUnicodeId + index));
}

} // namespace

extern "C" {

OptionalBuiltInCharacterClassID APS5_VABI _ZN3JSC4Yarr20unicodeMatchPropertyEN3WTF6StringE(const StringReference* unicodePropertyValue) {
    std::string value;
    if (!ReadAsciiString(unicodePropertyValue, "JSC::Yarr::unicodeMatchProperty", value)) return {};
    std::uint32_t propertyIndex = 0;
    if (LookupTable(BinaryProperties, value, propertyIndex)) return MakeClassId(propertyIndex);
    if (LookupTable(GeneralCategories, value, propertyIndex)) return MakeClassId(propertyIndex);
    return {};
}

OptionalBuiltInCharacterClassID APS5_VABI _ZN3JSC4Yarr25unicodeMatchPropertyValueEN3WTF6StringES2_(const StringReference* unicodePropertyName, const StringReference* unicodePropertyValue) {
    std::string propertyName;
    std::string propertyValue;
    const bool validName = ReadAsciiString(unicodePropertyName, "JSC::Yarr::unicodeMatchPropertyValue", propertyName);
    const bool validValue = ReadAsciiString(unicodePropertyValue, "JSC::Yarr::unicodeMatchPropertyValue", propertyValue);
    if (!validName || !validValue) return {};
    std::uint32_t propertyIndex = 0;
    if (propertyName == "Script" || propertyName == "sc") {
        std::uint32_t scriptCode = 0;
        if (LookupScript(propertyValue, scriptCode)) return MakeClassId(ScriptOffset + scriptCode);
        return {};
    }
    if (propertyName == "Script_Extensions" || propertyName == "scx") {
        std::uint32_t scriptCode = 0;
        if (LookupScript(propertyValue, scriptCode)) return MakeClassId(ScriptExtensionOffset + scriptCode);
        return {};
    }
    if (propertyName == "General_Category" || propertyName == "gc") {
        if (LookupTable(GeneralCategories, propertyValue, propertyIndex)) return MakeClassId(propertyIndex);
        return {};
    }
    return {};
}

}
