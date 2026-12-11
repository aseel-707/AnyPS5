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

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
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
constexpr unsigned MaxPropertyNameLength = 64;

constexpr PropertyEntry BinaryProperties[] = {
    {"AHex", 68}, {"ASCII", 1}, {"ASCII_Hex_Digit", 68}, {"Alpha", 43},
    {"Alphabetic", 43}, {"Any", 0}, {"Assigned", 2}, {"Bidi_C", 62},
    {"Bidi_Control", 62}, {"Bidi_M", 41}, {"Bidi_Mirrored", 41}, {"CI", 47},
    {"CWCF", 51}, {"CWCM", 52}, {"CWKCF", 60}, {"CWL", 48},
    {"CWT", 50}, {"CWU", 49}, {"Case_Ignorable", 47}, {"Cased", 46},
    {"Changes_When_Casefolded", 51}, {"Changes_When_Casemapped", 52}, {"Changes_When_Lowercased", 48}, {"Changes_When_NFKC_Casefolded", 60},
    {"Changes_When_Titlecased", 50}, {"Changes_When_Uppercased", 49}, {"DI", 57}, {"Dash", 64},
    {"Default_Ignorable_Code_Point", 57}, {"Dep", 77}, {"Deprecated", 77}, {"Dia", 70},
    {"Diacritic", 70}, {"EBase", 88}, {"EComp", 89}, {"EMod", 87},
    {"EPres", 86}, {"Emoji", 85}, {"Emoji_Component", 89}, {"Emoji_Modifier", 87},
    {"Emoji_Modifier_Base", 88}, {"Emoji_Presentation", 86}, {"Ext", 71}, {"ExtPict", 90},
    {"Extended_Pictographic", 90}, {"Extender", 71}, {"Gr_Base", 59}, {"Gr_Ext", 58},
    {"Grapheme_Base", 59}, {"Grapheme_Extend", 58}, {"Hex", 67}, {"Hex_Digit", 67},
    {"IDC", 54}, {"IDS", 53}, {"IDSB", 73}, {"IDST", 74},
    {"IDS_Binary_Operator", 73}, {"IDS_Trinary_Operator", 74}, {"ID_Continue", 54}, {"ID_Start", 53},
    {"Ideo", 69}, {"Ideographic", 69}, {"Join_C", 63}, {"Join_Control", 63},
    {"LOE", 79}, {"Logical_Order_Exception", 79}, {"Lower", 44}, {"Lowercase", 44},
    {"Math", 42}, {"NChar", 72}, {"Noncharacter_Code_Point", 72}, {"Pat_Syn", 83},
    {"Pat_WS", 82}, {"Pattern_Syntax", 83}, {"Pattern_White_Space", 82}, {"QMark", 65},
    {"Quotation_Mark", 65}, {"RI", 84}, {"Radical", 75}, {"Regional_Indicator", 84},
    {"SD", 78}, {"STerm", 80}, {"Sentence_Terminal", 80}, {"Soft_Dotted", 78},
    {"Term", 66}, {"Terminal_Punctuation", 66}, {"UIdeo", 76}, {"Unified_Ideograph", 76},
    {"Upper", 45}, {"Uppercase", 45}, {"VS", 81}, {"Variation_Selector", 81},
    {"WSpace", 61}, {"White_Space", 61}, {"XIDC", 56}, {"XIDS", 55},
    {"XID_Continue", 56}, {"XID_Start", 55}, {"space", 61},
};

constexpr PropertyEntry GeneralCategories[] = {
    {"C", 3}, {"Cased_Letter", 6}, {"Cc", 7}, {"Cf", 27},
    {"Close_Punctuation", 15}, {"Cn", 4}, {"Co", 40}, {"Combining_Mark", 32},
    {"Connector_Punctuation", 22}, {"Control", 7}, {"Cs", 39}, {"Currency_Symbol", 13},
    {"Dash_Punctuation", 17}, {"Decimal_Number", 19}, {"Enclosing_Mark", 34}, {"Final_Punctuation", 29},
    {"Format", 27}, {"Initial_Punctuation", 26}, {"L", 5}, {"LC", 6},
    {"Letter", 5}, {"Letter_Number", 36}, {"Line_Separator", 37}, {"Ll", 23},
    {"Lm", 31}, {"Lo", 25}, {"Lowercase_Letter", 23}, {"Lt", 30},
    {"Lu", 20}, {"M", 32}, {"Mark", 32}, {"Math_Symbol", 16},
    {"Mc", 35}, {"Me", 34}, {"Mn", 33}, {"Modifier_Letter", 31},
    {"Modifier_Symbol", 21}, {"N", 18}, {"Nd", 19}, {"Nl", 36},
    {"No", 28}, {"Nonspacing_Mark", 33}, {"Number", 18}, {"Open_Punctuation", 14},
    {"Other", 3}, {"Other_Letter", 25}, {"Other_Number", 28}, {"Other_Punctuation", 11},
    {"Other_Symbol", 24}, {"P", 10}, {"Paragraph_Separator", 38}, {"Pc", 22},
    {"Pd", 17}, {"Pe", 15}, {"Pf", 29}, {"Pi", 26},
    {"Po", 11}, {"Private_Use", 40}, {"Ps", 14}, {"Punctuation", 10},
    {"S", 12}, {"Sc", 13}, {"Separator", 8}, {"Sk", 21},
    {"Sm", 16}, {"So", 24}, {"Space_Separator", 9}, {"Spacing_Mark", 35},
    {"Surrogate", 39}, {"Symbol", 12}, {"Titlecase_Letter", 30}, {"Unassigned", 4},
    {"Uppercase_Letter", 20}, {"Z", 8}, {"Zl", 37}, {"Zp", 38},
    {"Zs", 9}, {"cntrl", 7}, {"digit", 19}, {"punct", 10},
};

constexpr PropertyEntry Scripts[] = {
    {"Adlam", 223}, {"Adlm", 223}, {"Aghb", 194}, {"Ahom", 217},
    {"Anatolian_Hieroglyphs", 218}, {"Arab", 98}, {"Arabic", 98}, {"Armenian", 96},
    {"Armi", 178}, {"Armn", 96}, {"Avestan", 171}, {"Avst", 171},
    {"Bali", 153}, {"Balinese", 153}, {"Bamu", 175}, {"Bamum", 175},
    {"Bass", 195}, {"Bassa_Vah", 195}, {"Batak", 184}, {"Batk", 184},
    {"Beng", 102}, {"Bengali", 102}, {"Bhaiksuki", 224}, {"Bhks", 224},
    {"Bopo", 126}, {"Bopomofo", 126}, {"Brah", 185}, {"Brahmi", 185},
    {"Brai", 144}, {"Braille", 144}, {"Bugi", 145}, {"Buginese", 145},
    {"Buhd", 135}, {"Buhid", 135}, {"Cakm", 187}, {"Canadian_Aboriginal", 119},
    {"Cans", 119}, {"Cari", 166}, {"Carian", 166}, {"Caucasian_Albanian", 194},
    {"Chakma", 187}, {"Cham", 168}, {"Cher", 118}, {"Cherokee", 118},
    {"Common", 92}, {"Copt", 146}, {"Coptic", 146}, {"Cprt", 143},
    {"Cuneiform", 154}, {"Cypriot", 143}, {"Cyrillic", 95}, {"Cyrl", 95},
    {"Deseret", 131}, {"Deva", 101}, {"Devanagari", 101}, {"Dogr", 233},
    {"Dogra", 233}, {"Dsrt", 131}, {"Dupl", 196}, {"Duployan", 196},
    {"Egyp", 172}, {"Egyptian_Hieroglyphs", 172}, {"Elba", 197}, {"Elbasan", 197},
    {"Ethi", 117}, {"Ethiopic", 117}, {"Geor", 115}, {"Georgian", 115},
    {"Glag", 148}, {"Glagolitic", 148}, {"Gong", 234}, {"Gonm", 229},
    {"Goth", 130}, {"Gothic", 130}, {"Gran", 198}, {"Grantha", 198},
    {"Greek", 94}, {"Grek", 94}, {"Gujarati", 104}, {"Gujr", 104},
    {"Gunjala_Gondi", 234}, {"Gurmukhi", 103}, {"Guru", 103}, {"Han", 127},
    {"Hang", 116}, {"Hangul", 116}, {"Hani", 127}, {"Hanifi_Rohingya", 237},
    {"Hano", 134}, {"Hanunoo", 134}, {"Hatr", 219}, {"Hatran", 219},
    {"Hebr", 97}, {"Hebrew", 97}, {"Hira", 124}, {"Hiragana", 124},
    {"Hluw", 218}, {"Hmng", 199}, {"Hung", 221}, {"Imperial_Aramaic", 178},
    {"Inherited", 132}, {"Inscriptional_Pahlavi", 181}, {"Inscriptional_Parthian", 180}, {"Ital", 129},
    {"Java", 176}, {"Javanese", 176}, {"Kaithi", 183}, {"Kali", 163},
    {"Kana", 125}, {"Kannada", 108}, {"Katakana", 125}, {"Kayah_Li", 163},
    {"Khar", 152}, {"Kharoshthi", 152}, {"Khmer", 122}, {"Khmr", 122},
    {"Khoj", 200}, {"Khojki", 200}, {"Khudawadi", 214}, {"Knda", 108},
    {"Kthi", 183}, {"Lana", 169}, {"Lao", 112}, {"Laoo", 112},
    {"Latin", 93}, {"Latn", 93}, {"Lepc", 159}, {"Lepcha", 159},
    {"Limb", 137}, {"Limbu", 137}, {"Lina", 201}, {"Linb", 139},
    {"Linear_A", 201}, {"Linear_B", 139}, {"Lisu", 174}, {"Lyci", 165},
    {"Lycian", 165}, {"Lydi", 167}, {"Lydian", 167}, {"Mahajani", 202},
    {"Mahj", 202}, {"Maka", 235}, {"Makasar", 235}, {"Malayalam", 109},
    {"Mand", 186}, {"Mandaic", 186}, {"Mani", 203}, {"Manichaean", 203},
    {"Marc", 225}, {"Marchen", 225}, {"Masaram_Gondi", 229}, {"Medefaidrin", 236},
    {"Medf", 236}, {"Meetei_Mayek", 177}, {"Mend", 204}, {"Mende_Kikakui", 204},
    {"Merc", 188}, {"Mero", 189}, {"Meroitic_Cursive", 188}, {"Meroitic_Hieroglyphs", 189},
    {"Miao", 190}, {"Mlym", 109}, {"Modi", 205}, {"Mong", 123},
    {"Mongolian", 123}, {"Mro", 206}, {"Mroo", 206}, {"Mtei", 177},
    {"Mult", 220}, {"Multani", 220}, {"Myanmar", 114}, {"Mymr", 114},
    {"Nabataean", 208}, {"Narb", 207}, {"Nbat", 208}, {"New_Tai_Lue", 147},
    {"Newa", 226}, {"Nko", 157}, {"Nkoo", 157}, {"Nshu", 230},
    {"Nushu", 230}, {"Ogam", 120}, {"Ogham", 120}, {"Ol_Chiki", 160},
    {"Olck", 160}, {"Old_Hungarian", 221}, {"Old_Italic", 129}, {"Old_North_Arabian", 207},
    {"Old_Permic", 211}, {"Old_Persian", 151}, {"Old_Sogdian", 239}, {"Old_South_Arabian", 179},
    {"Old_Turkic", 182}, {"Oriya", 105}, {"Orkh", 182}, {"Orya", 105},
    {"Osage", 227}, {"Osge", 227}, {"Osma", 142}, {"Osmanya", 142},
    {"Pahawh_Hmong", 199}, {"Palm", 209}, {"Palmyrene", 209}, {"Pau_Cin_Hau", 210},
    {"Pauc", 210}, {"Perm", 211}, {"Phag", 156}, {"Phags_Pa", 156},
    {"Phli", 181}, {"Phlp", 212}, {"Phnx", 155}, {"Phoenician", 155},
    {"Plrd", 190}, {"Prti", 180}, {"Psalter_Pahlavi", 212}, {"Qaac", 146},
    {"Qaai", 132}, {"Rejang", 164}, {"Rjng", 164}, {"Rohg", 237},
    {"Runic", 121}, {"Runr", 121}, {"Samaritan", 173}, {"Samr", 173},
    {"Sarb", 179}, {"Saur", 162}, {"Saurashtra", 162}, {"Sgnw", 222},
    {"Sharada", 191}, {"Shavian", 141}, {"Shaw", 141}, {"Shrd", 191},
    {"Sidd", 213}, {"Siddham", 213}, {"SignWriting", 222}, {"Sind", 214},
    {"Sinh", 110}, {"Sinhala", 110}, {"Sogd", 238}, {"Sogdian", 238},
    {"Sogo", 239}, {"Sora", 192}, {"Sora_Sompeng", 192}, {"Soyo", 231},
    {"Soyombo", 231}, {"Sund", 158}, {"Sundanese", 158}, {"Sylo", 150},
    {"Syloti_Nagri", 150}, {"Syrc", 99}, {"Syriac", 99}, {"Tagalog", 133},
    {"Tagb", 136}, {"Tagbanwa", 136}, {"Tai_Le", 138}, {"Tai_Tham", 169},
    {"Tai_Viet", 170}, {"Takr", 193}, {"Takri", 193}, {"Tale", 138},
    {"Talu", 147}, {"Tamil", 106}, {"Taml", 106}, {"Tang", 228},
    {"Tangut", 228}, {"Tavt", 170}, {"Telu", 107}, {"Telugu", 107},
    {"Tfng", 149}, {"Tglg", 133}, {"Thaa", 100}, {"Thaana", 100},
    {"Thai", 111}, {"Tibetan", 113}, {"Tibt", 113}, {"Tifinagh", 149},
    {"Tirh", 215}, {"Tirhuta", 215}, {"Ugar", 140}, {"Ugaritic", 140},
    {"Unknown", 91}, {"Vai", 161}, {"Vaii", 161}, {"Wara", 216},
    {"Warang_Citi", 216}, {"Xpeo", 151}, {"Xsux", 154}, {"Yi", 128},
    {"Yiii", 128}, {"Zanabazar_Square", 232}, {"Zanb", 232}, {"Zinh", 132},
    {"Zyyy", 92}, {"Zzzz", 91},
};

constexpr PropertyEntry ScriptExtensions[] = {
    {"Adlam", 293}, {"Adlm", 293}, {"Aghb", 194}, {"Ahom", 217},
    {"Anatolian_Hieroglyphs", 218}, {"Arab", 248}, {"Arabic", 248}, {"Armenian", 253},
    {"Armi", 178}, {"Armn", 253}, {"Avestan", 171}, {"Avst", 171},
    {"Bali", 153}, {"Balinese", 153}, {"Bamu", 175}, {"Bamum", 175},
    {"Bass", 195}, {"Bassa_Vah", 195}, {"Batak", 184}, {"Batk", 184},
    {"Beng", 242}, {"Bengali", 242}, {"Bhaiksuki", 224}, {"Bhks", 224},
    {"Bopo", 255}, {"Bopomofo", 255}, {"Brah", 185}, {"Brahmi", 185},
    {"Brai", 144}, {"Braille", 144}, {"Bugi", 256}, {"Buginese", 256},
    {"Buhd", 281}, {"Buhid", 281}, {"Cakm", 274}, {"Canadian_Aboriginal", 119},
    {"Cans", 119}, {"Cari", 166}, {"Carian", 166}, {"Caucasian_Albanian", 194},
    {"Chakma", 274}, {"Cham", 168}, {"Cher", 118}, {"Cherokee", 118},
    {"Common", 240}, {"Copt", 249}, {"Coptic", 249}, {"Cprt", 258},
    {"Cuneiform", 154}, {"Cypriot", 258}, {"Cyrillic", 260}, {"Cyrl", 260},
    {"Deseret", 131}, {"Deva", 243}, {"Devanagari", 243}, {"Dogr", 285},
    {"Dogra", 285}, {"Dsrt", 131}, {"Dupl", 244}, {"Duployan", 244},
    {"Egyp", 172}, {"Egyptian_Hieroglyphs", 172}, {"Elba", 197}, {"Elbasan", 197},
    {"Ethi", 117}, {"Ethiopic", 117}, {"Geor", 254}, {"Georgian", 254},
    {"Glag", 261}, {"Glagolitic", 261}, {"Gong", 302}, {"Gonm", 229},
    {"Goth", 130}, {"Gothic", 130}, {"Gran", 263}, {"Grantha", 263},
    {"Greek", 245}, {"Grek", 245}, {"Gujarati", 266}, {"Gujr", 266},
    {"Gunjala_Gondi", 302}, {"Gurmukhi", 268}, {"Guru", 268}, {"Han", 246},
    {"Hang", 288}, {"Hangul", 288}, {"Hani", 246}, {"Hanifi_Rohingya", 250},
    {"Hano", 282}, {"Hanunoo", 282}, {"Hatr", 219}, {"Hatran", 219},
    {"Hebr", 97}, {"Hebrew", 97}, {"Hira", 270}, {"Hiragana", 270},
    {"Hluw", 218}, {"Hmng", 199}, {"Hung", 221}, {"Imperial_Aramaic", 178},
    {"Inherited", 241}, {"Inscriptional_Pahlavi", 181}, {"Inscriptional_Parthian", 180}, {"Ital", 129},
    {"Java", 257}, {"Javanese", 257}, {"Kaithi", 286}, {"Kali", 280},
    {"Kana", 271}, {"Kannada", 279}, {"Katakana", 271}, {"Kayah_Li", 280},
    {"Khar", 152}, {"Kharoshthi", 152}, {"Khmer", 122}, {"Khmr", 122},
    {"Khoj", 267}, {"Khojki", 267}, {"Khudawadi", 299}, {"Knda", 279},
    {"Kthi", 286}, {"Lana", 169}, {"Lao", 112}, {"Laoo", 112},
    {"Latin", 247}, {"Latn", 247}, {"Lepc", 159}, {"Lepcha", 159},
    {"Limb", 304}, {"Limbu", 304}, {"Lina", 278}, {"Linb", 259},
    {"Linear_A", 278}, {"Linear_B", 259}, {"Lisu", 174}, {"Lyci", 165},
    {"Lycian", 165}, {"Lydi", 167}, {"Lydian", 167}, {"Mahajani", 287},
    {"Mahj", 287}, {"Maka", 235}, {"Makasar", 235}, {"Malayalam", 290},
    {"Mand", 294}, {"Mandaic", 294}, {"Mani", 295}, {"Manichaean", 295},
    {"Marc", 225}, {"Marchen", 225}, {"Masaram_Gondi", 229}, {"Medefaidrin", 236},
    {"Medf", 236}, {"Meetei_Mayek", 177}, {"Mend", 204}, {"Mende_Kikakui", 204},
    {"Merc", 188}, {"Mero", 189}, {"Meroitic_Cursive", 188}, {"Meroitic_Hieroglyphs", 189},
    {"Miao", 190}, {"Mlym", 290}, {"Modi", 298}, {"Mong", 272},
    {"Mongolian", 272}, {"Mro", 206}, {"Mroo", 206}, {"Mtei", 177},
    {"Mult", 269}, {"Multani", 269}, {"Myanmar", 276}, {"Mymr", 276},
    {"Nabataean", 208}, {"Narb", 207}, {"Nbat", 208}, {"New_Tai_Lue", 147},
    {"Newa", 226}, {"Nko", 157}, {"Nkoo", 157}, {"Nshu", 230},
    {"Nushu", 230}, {"Ogam", 120}, {"Ogham", 120}, {"Ol_Chiki", 160},
    {"Olck", 160}, {"Old_Hungarian", 221}, {"Old_Italic", 129}, {"Old_North_Arabian", 207},
    {"Old_Permic", 262}, {"Old_Persian", 151}, {"Old_Sogdian", 239}, {"Old_South_Arabian", 179},
    {"Old_Turkic", 182}, {"Oriya", 291}, {"Orkh", 182}, {"Orya", 291},
    {"Osage", 227}, {"Osge", 227}, {"Osma", 142}, {"Osmanya", 142},
    {"Pahawh_Hmong", 199}, {"Palm", 209}, {"Palmyrene", 209}, {"Pau_Cin_Hau", 210},
    {"Pauc", 210}, {"Perm", 262}, {"Phag", 273}, {"Phags_Pa", 273},
    {"Phli", 181}, {"Phlp", 296}, {"Phnx", 155}, {"Phoenician", 155},
    {"Plrd", 190}, {"Prti", 180}, {"Psalter_Pahlavi", 296}, {"Qaac", 249},
    {"Qaai", 241}, {"Rejang", 164}, {"Rjng", 164}, {"Rohg", 250},
    {"Runic", 121}, {"Runr", 121}, {"Samaritan", 173}, {"Samr", 173},
    {"Sarb", 179}, {"Saur", 162}, {"Saurashtra", 162}, {"Sgnw", 222},
    {"Sharada", 264}, {"Shavian", 141}, {"Shaw", 141}, {"Shrd", 264},
    {"Sidd", 213}, {"Siddham", 213}, {"SignWriting", 222}, {"Sind", 299},
    {"Sinh", 303}, {"Sinhala", 303}, {"Sogd", 297}, {"Sogdian", 297},
    {"Sogo", 239}, {"Sora", 192}, {"Sora_Sompeng", 192}, {"Soyo", 231},
    {"Soyombo", 231}, {"Sund", 158}, {"Sundanese", 158}, {"Sylo", 275},
    {"Syloti_Nagri", 275}, {"Syrc", 251}, {"Syriac", 251}, {"Tagalog", 284},
    {"Tagb", 283}, {"Tagbanwa", 283}, {"Tai_Le", 277}, {"Tai_Tham", 169},
    {"Tai_Viet", 170}, {"Takr", 300}, {"Takri", 300}, {"Tale", 277},
    {"Talu", 147}, {"Tamil", 265}, {"Taml", 265}, {"Tang", 228},
    {"Tangut", 228}, {"Tavt", 170}, {"Telu", 292}, {"Telugu", 292},
    {"Tfng", 149}, {"Tglg", 284}, {"Thaa", 252}, {"Thaana", 252},
    {"Thai", 111}, {"Tibetan", 113}, {"Tibt", 113}, {"Tifinagh", 149},
    {"Tirh", 301}, {"Tirhuta", 301}, {"Ugar", 140}, {"Ugaritic", 140},
    {"Unknown", 91}, {"Vai", 161}, {"Vaii", 161}, {"Wara", 216},
    {"Warang_Citi", 216}, {"Xpeo", 151}, {"Xsux", 154}, {"Yi", 289},
    {"Yiii", 289}, {"Zanabazar_Square", 232}, {"Zanb", 232}, {"Zinh", 241},
    {"Zyyy", 240}, {"Zzzz", 91},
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
    const PropertyEntry* const begin = table;
    const PropertyEntry* const end = table + TCount;
    const PropertyEntry* const it = std::lower_bound(begin, end, key,
        [](const PropertyEntry& entry, std::string_view target) { return entry.name < target; });
    if (it != end && it->name == key) {
        indexOut = it->index;
        return true;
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
        if (LookupTable(Scripts, propertyValue, propertyIndex)) return MakeClassId(propertyIndex);
        return {};
    }
    if (propertyName == "Script_Extensions" || propertyName == "scx") {
        if (LookupTable(ScriptExtensions, propertyValue, propertyIndex)) return MakeClassId(propertyIndex);
        return {};
    }
    if (propertyName == "General_Category" || propertyName == "gc") {
        if (LookupTable(GeneralCategories, propertyValue, propertyIndex)) return MakeClassId(propertyIndex);
        return {};
    }
    return {};
}

}
