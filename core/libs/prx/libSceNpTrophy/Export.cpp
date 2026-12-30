#include "prx/libc/include/general/ExportMacros.hpp"
#include <cerrno>
#include "prx/libSceNpTrophy/include/InventoryExports.hpp"
#include <stdexcept>
#include "prx/libSceNpTrophy/include/Api.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/RenameReplacing.hpp"

namespace {

constexpr int NP_TROPHY_ERROR_INVALID_ARGUMENT = static_cast<int>(0x80551604u);
constexpr int NP_TROPHY_ERROR_INSUFFICIENT_BUFFER = static_cast<int>(0x80551605u);
constexpr int NP_TROPHY_ERROR_ABORT = static_cast<int>(0x80551607u);
constexpr int NP_TROPHY_ERROR_INVALID_HANDLE = static_cast<int>(0x80551608u);
constexpr int NP_TROPHY_ERROR_INVALID_CONTEXT = static_cast<int>(0x80551609u);
constexpr int NP_TROPHY_ERROR_INVALID_TROPHY_ID = static_cast<int>(0x8055160au);
constexpr int NP_TROPHY_ERROR_INVALID_GROUP_ID = static_cast<int>(0x8055160bu);
constexpr int NP_TROPHY_ERROR_TROPHY_ALREADY_UNLOCKED = static_cast<int>(0x8055160cu);
constexpr int NP_TROPHY_ERROR_NOT_REGISTERED = static_cast<int>(0x8055160fu);
constexpr int NP_TROPHY_ERROR_ALREADY_REGISTERED = static_cast<int>(0x80551610u);
constexpr int NP_TROPHY_ERROR_CONTEXT_ALREADY_EXISTS = static_cast<int>(0x80551613u);
constexpr int NP_TROPHY_ERROR_ICON_FILE_NOT_FOUND = static_cast<int>(0x80551614u);
constexpr int NP_TROPHY_ERROR_INVALID_TRP_FILE_FORMAT = static_cast<int>(0x80551616u);
constexpr int NP_TROPHY_ERROR_TROPHY_NOT_UNLOCKED = static_cast<int>(0x8055161au);
constexpr int NP_TROPHY_ERROR_TITLE_CONF_NOT_INSTALLED = static_cast<int>(0x80551626u);
constexpr int NP_TROPHY_INVALID_ID = -1;

constexpr int NP_TROPHY_GRADE_UNKNOWN = 0;
constexpr int NP_TROPHY_GRADE_PLATINUM = 1;
constexpr int NP_TROPHY_GRADE_GOLD = 2;
constexpr int NP_TROPHY_GRADE_SILVER = 3;
constexpr int NP_TROPHY_GRADE_BRONZE = 4;
constexpr int NP_TROPHY_BASE_GAME_GROUP_ID = -1;
constexpr std::uint32_t TrpMagic = 0xdca24d00u;
constexpr std::size_t TrpHeaderBytes = 0x60;
constexpr std::size_t TrpEntryBytes = 0x40;

static_assert(sizeof(ScreenshotTarget) == 8);

static_assert(sizeof(GameDetails) == 0x4a0);

static_assert(sizeof(GameData) == 0x20);

static_assert(sizeof(GroupDetails) == 0x4a0);

static_assert(sizeof(GroupData) == 0x28);

static_assert(sizeof(TrophyDetails) == 0x498);

static_assert(sizeof(TrophyData) == 0x18);

struct TrpEntry {
    std::uint64_t offset;
    std::uint64_t size;
};

struct GroupConfig {
    bool present = false;
    std::string title;
    std::string description;
};

struct TrophyConfig {
    bool present = false;
    int grade = NP_TROPHY_GRADE_UNKNOWN;
    int groupId = NP_TROPHY_BASE_GAME_GROUP_ID;
    int platinumId = NP_TROPHY_INVALID_ID;
    bool hidden = false;
    std::string name;
    std::string description;
};

struct PackageIndex {
    bool nonEmpty = false;
    bool hasConf = false;
    std::optional<TrpEntry> gameIcon;
    std::array<std::optional<TrpEntry>, NP_TROPHY_NUM_MAX> groupIcons{};
    std::array<std::optional<TrpEntry>, NP_TROPHY_NUM_MAX> trophyIcons{};
    std::string title;
    std::string description;
    GroupConfig baseGroup;
    std::array<GroupConfig, NP_TROPHY_NUM_MAX> groupConfigs{};
    std::array<TrophyConfig, NP_TROPHY_NUM_MAX> trophyConfigs{};
    int trophies = 0;
    int groups = 0;
};

struct Context {
    int userId;
    std::uint32_t serviceLabel;
    bool registered = false;
    bool hasConf = false;
    std::filesystem::path package;
    std::optional<TrpEntry> gameIcon;
    std::array<std::optional<TrpEntry>, NP_TROPHY_NUM_MAX> groupIcons{};
    std::array<std::optional<TrpEntry>, NP_TROPHY_NUM_MAX> trophyIcons{};
    std::string title;
    std::string description;
    GroupConfig baseGroup;
    std::array<GroupConfig, NP_TROPHY_NUM_MAX> groupConfigs{};
    std::array<TrophyConfig, NP_TROPHY_NUM_MAX> trophyConfigs{};
    int trophies = 0;
    int groups = 0;
    std::filesystem::path state;
    TrophyFlagArray unlockedFlags{};
    TrophyFlagArray persistedFlags{};
    std::uint32_t unlockedCount = 0;
};

std::mutex g_mutex;
std::unordered_map<int, Context> g_contexts;
std::unordered_set<int> g_handles;
std::unordered_set<int> g_abortedHandles;
int g_nextContext = 1;
int g_nextHandle = 1;

std::uint32_t BigEndian32(const std::uint8_t* bytes) {
    return (std::uint32_t{bytes[0]} << 24) | (std::uint32_t{bytes[1]} << 16) | (std::uint32_t{bytes[2]} << 8) | bytes[3];
}

std::uint64_t BigEndian64(const std::uint8_t* bytes) {
    return (std::uint64_t{BigEndian32(bytes)} << 32) | BigEndian32(bytes + 4);
}

bool ParseNumberedPng(std::string_view name, std::string_view prefix, int& index) {
    if (name.size() != prefix.size() + 7 || !name.starts_with(prefix) || !name.ends_with(".PNG")) return false;
    int value = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const char ch = name[prefix.size() + i];
        if (ch < '0' || ch > '9') return false;
        value = value * 10 + (ch - '0');
    }
    index = value;
    return value >= 0 && value < NP_TROPHY_NUM_MAX;
}

void AppendUtf8(std::string& out, std::uint32_t codePoint) {
    if (codePoint <= 0x7Fu) {
        out.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (codePoint >> 6)));
        out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    } else if (codePoint <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (codePoint >> 12)));
        out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (codePoint >> 18)));
        out.push_back(static_cast<char>(0x80u | ((codePoint >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((codePoint >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (codePoint & 0x3Fu)));
    }
}

bool IsValidXmlChar(std::uint32_t codePoint) {
    return codePoint == 0x9u || codePoint == 0xAu || codePoint == 0xDu ||
           (codePoint >= 0x20u && codePoint <= 0xD7FFu) ||
           (codePoint >= 0xE000u && codePoint <= 0xFFFDu) ||
           (codePoint >= 0x10000u && codePoint <= 0x10FFFFu);
}

std::string DecodeXmlEntities(std::string_view text) {
    std::string decoded;
    decoded.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '&') {
            const std::string_view tail = text.substr(i);
            if (tail.starts_with("&amp;")) {
                decoded.push_back('&');
                i += 4;
                continue;
            }
            if (tail.starts_with("&lt;")) {
                decoded.push_back('<');
                i += 3;
                continue;
            }
            if (tail.starts_with("&gt;")) {
                decoded.push_back('>');
                i += 3;
                continue;
            }
            if (tail.starts_with("&quot;")) {
                decoded.push_back('"');
                i += 5;
                continue;
            }
            if (tail.starts_with("&apos;")) {
                decoded.push_back('\'');
                i += 5;
                continue;
            }
            if (tail.starts_with("&#")) {
                std::size_t j = i + 2;
                const bool hex = j < text.size() && (text[j] == 'x' || text[j] == 'X');
                if (hex) ++j;
                const std::size_t digitsStart = j;
                std::uint32_t codePoint = 0;
                bool valid = true;
                const std::uint32_t base = hex ? 16u : 10u;
                while (j < text.size() && text[j] != ';') {
                    const char ch = text[j];
                    std::uint32_t digit = 0;
                    if (ch >= '0' && ch <= '9') {
                        digit = static_cast<std::uint32_t>(ch - '0');
                    } else if (hex && ch >= 'a' && ch <= 'f') {
                        digit = static_cast<std::uint32_t>(10 + (ch - 'a'));
                    } else if (hex && ch >= 'A' && ch <= 'F') {
                        digit = static_cast<std::uint32_t>(10 + (ch - 'A'));
                    } else {
                        valid = false;
                        break;
                    }
                    if (codePoint > (0x10FFFFu - digit) / base) {
                        valid = false;
                        break;
                    }
                    codePoint = codePoint * base + digit;
                    ++j;
                }
                if (valid && j < text.size() && text[j] == ';' && j > digitsStart && IsValidXmlChar(codePoint)) {
                    AppendUtf8(decoded, codePoint);
                    i = j;
                    continue;
                }
            }
        }
        decoded.push_back(text[i]);
    }
    return decoded;
}

std::string DecodeXmlTextContent(std::string_view content) {
    std::string out;
    out.reserve(content.size());
    std::size_t pos = 0;
    while (pos < content.size()) {
        const auto cdataStart = content.find("<![CDATA[", pos);
        if (cdataStart == std::string_view::npos) {
            out.append(DecodeXmlEntities(content.substr(pos)));
            break;
        }
        out.append(DecodeXmlEntities(content.substr(pos, cdataStart - pos)));
        const auto cdataEnd = content.find("]]>", cdataStart + 9);
        if (cdataEnd == std::string_view::npos) {
            out.append(DecodeXmlEntities(content.substr(cdataStart)));
            break;
        }
        out.append(content.substr(cdataStart + 9, cdataEnd - (cdataStart + 9)));
        pos = cdataEnd + 3;
    }
    return out;
}

bool IsXmlWhitespace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool StripXmlComments(std::string_view xml, std::string& out) {
    out.clear();
    out.reserve(xml.size());
    std::size_t pos = 0;
    while (pos < xml.size()) {
        const auto commentStart = xml.find("<!--", pos);
        const auto cdataStart = xml.find("<![CDATA[", pos);
        if (commentStart == std::string_view::npos && cdataStart == std::string_view::npos) {
            out.append(xml.substr(pos));
            return true;
        }
        if (cdataStart != std::string_view::npos && (commentStart == std::string_view::npos || cdataStart < commentStart)) {
            const auto cdataEnd = xml.find("]]>", cdataStart + 9);
            if (cdataEnd == std::string_view::npos) return false;
            out.append(xml.substr(pos, cdataEnd + 3 - pos));
            pos = cdataEnd + 3;
            continue;
        }
        out.append(xml.substr(pos, commentStart - pos));
        const auto commentEnd = xml.find("-->", commentStart + 4);
        if (commentEnd == std::string_view::npos) return false;
        pos = commentEnd + 3;
    }
    return true;
}

std::size_t FindOpenTag(std::string_view xml, std::string_view tagName, std::size_t from) {
    const std::string prefix = "<" + std::string(tagName);
    std::size_t pos = from;
    while (pos < xml.size()) {
        const auto found = xml.find(prefix, pos);
        const auto cdataStart = xml.find("<![CDATA[", pos);
        if (cdataStart != std::string_view::npos && (found == std::string_view::npos || cdataStart < found)) {
            const auto cdataEnd = xml.find("]]>", cdataStart + 9);
            if (cdataEnd == std::string_view::npos) return std::string_view::npos;
            pos = cdataEnd + 3;
            continue;
        }
        if (found == std::string_view::npos) return std::string_view::npos;
        const std::size_t after = found + prefix.size();
        if (after < xml.size() && (xml[after] == '>' || IsXmlWhitespace(xml[after]))) return found;
        pos = after;
    }
    return std::string_view::npos;
}

std::size_t FindTagEnd(std::string_view xml, std::size_t start) {
    char quote = '\0';
    for (std::size_t i = start; i < xml.size(); ++i) {
        const char ch = xml[i];
        if (quote != '\0') {
            if (ch == quote) quote = '\0';
            continue;
        }
        if (ch == '"' || ch == '\'') {
            quote = ch;
        } else if (ch == '>') {
            return i;
        }
    }
    return std::string_view::npos;
}

std::size_t FindClosingTag(std::string_view xml, std::string_view tagName, std::size_t from, std::size_t& closeEnd) {
    const std::string prefix = "</" + std::string(tagName);
    std::size_t pos = from;
    while (pos < xml.size()) {
        const auto found = xml.find(prefix, pos);
        const auto cdataStart = xml.find("<![CDATA[", pos);
        if (cdataStart != std::string_view::npos && (found == std::string_view::npos || cdataStart < found)) {
            const auto cdataEnd = xml.find("]]>", cdataStart + 9);
            if (cdataEnd == std::string_view::npos) return std::string_view::npos;
            pos = cdataEnd + 3;
            continue;
        }
        if (found == std::string_view::npos) return std::string_view::npos;
        std::size_t after = found + prefix.size();
        while (after < xml.size() && IsXmlWhitespace(xml[after])) ++after;
        if (after < xml.size() && xml[after] == '>') {
            closeEnd = after + 1;
            return found;
        }
        pos = found + prefix.size();
    }
    return std::string_view::npos;
}

std::optional<std::string> ExtractAttribute(std::string_view tag, std::string_view attr) {
    std::size_t pos = 0;
    if (pos < tag.size() && tag[pos] == '<') ++pos;
    while (pos < tag.size() && !IsXmlWhitespace(tag[pos]) && tag[pos] != '>' && tag[pos] != '/') ++pos;
    while (pos < tag.size()) {
        while (pos < tag.size() && IsXmlWhitespace(tag[pos])) ++pos;
        if (pos >= tag.size() || tag[pos] == '>' || tag[pos] == '/') break;
        const std::size_t nameStart = pos;
        while (pos < tag.size() && !IsXmlWhitespace(tag[pos]) && tag[pos] != '=' && tag[pos] != '>' && tag[pos] != '/') ++pos;
        const std::string_view name = tag.substr(nameStart, pos - nameStart);
        while (pos < tag.size() && IsXmlWhitespace(tag[pos])) ++pos;
        if (pos >= tag.size() || tag[pos] != '=') break;
        ++pos;
        while (pos < tag.size() && IsXmlWhitespace(tag[pos])) ++pos;
        if (pos >= tag.size() || (tag[pos] != '"' && tag[pos] != '\'')) break;
        const char quote = tag[pos++];
        const std::size_t valueStart = pos;
        const auto endQuote = tag.find(quote, valueStart);
        if (endQuote == std::string_view::npos) break;
        const std::string_view value = tag.substr(valueStart, endQuote - valueStart);
        if (name == attr) return DecodeXmlEntities(value);
        pos = endQuote + 1;
    }
    return std::nullopt;
}

std::optional<int> ParseDecimalInt(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::size_t i = 0;
    bool negative = false;
    if (text[0] == '-') {
        negative = true;
        i = 1;
    } else if (text[0] == '+') {
        i = 1;
    }
    if (i >= text.size()) return std::nullopt;
    int value = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return std::nullopt;
        if (value > 1000000) return std::nullopt;
        value = value * 10 + (text[i] - '0');
    }
    return negative ? -value : value;
}

std::string ExtractChildText(std::string_view body, std::string_view childTag) {
    const auto start = FindOpenTag(body, childTag, 0);
    if (start == std::string_view::npos) return {};
    const auto tagEnd = FindTagEnd(body, start + 1 + childTag.size());
    if (tagEnd == std::string_view::npos) return {};
    const auto contentStart = tagEnd + 1;
    std::size_t closeEnd = 0;
    const auto end = FindClosingTag(body, childTag, contentStart, closeEnd);
    if (end == std::string_view::npos) return {};
    return DecodeXmlTextContent(body.substr(contentStart, end - contentStart));
}

int ParseGrade(std::string_view value) {
    if (value == "P" || value == "p") return NP_TROPHY_GRADE_PLATINUM;
    if (value == "G" || value == "g") return NP_TROPHY_GRADE_GOLD;
    if (value == "S" || value == "s") return NP_TROPHY_GRADE_SILVER;
    if (value == "B" || value == "b") return NP_TROPHY_GRADE_BRONZE;
    return NP_TROPHY_GRADE_UNKNOWN;
}

bool ParseTrophyConfXml(std::string_view rawXml, PackageIndex& index) {
    std::string cleaned;
    if (!StripXmlComments(rawXml, cleaned)) return false;
    const std::string_view xml = cleaned;

    const auto rootOpen = FindOpenTag(xml, "trophyconf", 0);
    if (rootOpen == std::string_view::npos) return false;
    const auto rootTagEnd = FindTagEnd(xml, rootOpen + 11);
    if (rootTagEnd == std::string_view::npos) return false;
    std::size_t rootCloseEnd = 0;
    const auto rootClose = FindClosingTag(xml, "trophyconf", rootTagEnd + 1, rootCloseEnd);
    if (rootClose == std::string_view::npos) return false;

    const std::string_view rootBody = xml.substr(rootTagEnd + 1, rootClose - rootTagEnd - 1);

    std::string title = ExtractChildText(rootBody, "title-name");
    std::string description = ExtractChildText(rootBody, "title-detail");
    GroupConfig baseGroup{};
    std::array<GroupConfig, NP_TROPHY_NUM_MAX> groupConfigs{};
    std::array<TrophyConfig, NP_TROPHY_NUM_MAX> trophyConfigs{};

    int maxGroup = 0;
    std::size_t pos = 0;
    while (pos < rootBody.size()) {
        const auto open = FindOpenTag(rootBody, "group", pos);
        if (open == std::string_view::npos) break;
        const auto tagEnd = FindTagEnd(rootBody, open + 6);
        if (tagEnd == std::string_view::npos) return false;
        std::size_t closeEnd = 0;
        const auto close = FindClosingTag(rootBody, "group", tagEnd + 1, closeEnd);
        if (close == std::string_view::npos) return false;
        const std::string_view tagHeader = rootBody.substr(open, tagEnd - open + 1);
        const std::string_view body = rootBody.substr(tagEnd + 1, close - tagEnd - 1);
        const auto idAttr = ExtractAttribute(tagHeader, "id");
        if (!idAttr) return false;
        const auto parsedId = ParseDecimalInt(*idAttr);
        if (!parsedId || *parsedId < 0 || *parsedId > NP_TROPHY_NUM_MAX) return false;
        GroupConfig group;
        group.present = true;
        group.title = ExtractChildText(body, "name");
        group.description = ExtractChildText(body, "detail");
        if (*parsedId == 0) {
            baseGroup = std::move(group);
        } else {
            groupConfigs[*parsedId - 1] = std::move(group);
            maxGroup = std::max(maxGroup, *parsedId);
        }
        pos = closeEnd;
    }

    int maxTrophy = 0;
    pos = 0;
    while (pos < rootBody.size()) {
        const auto open = FindOpenTag(rootBody, "trophy", pos);
        if (open == std::string_view::npos) break;
        const auto tagEnd = FindTagEnd(rootBody, open + 7);
        if (tagEnd == std::string_view::npos) return false;
        std::size_t closeEnd = 0;
        const auto close = FindClosingTag(rootBody, "trophy", tagEnd + 1, closeEnd);
        if (close == std::string_view::npos) return false;
        const std::string_view tagHeader = rootBody.substr(open, tagEnd - open + 1);
        const std::string_view body = rootBody.substr(tagEnd + 1, close - tagEnd - 1);
        const auto idAttr = ExtractAttribute(tagHeader, "id");
        if (!idAttr) return false;
        const auto parsedId = ParseDecimalInt(*idAttr);
        if (!parsedId || *parsedId < 0 || *parsedId >= NP_TROPHY_NUM_MAX) return false;
        if (trophyConfigs[*parsedId].present) return false;
        TrophyConfig trophy;
        trophy.present = true;
        if (const auto ttype = ExtractAttribute(tagHeader, "ttype")) trophy.grade = ParseGrade(*ttype);
        if (const auto hidden = ExtractAttribute(tagHeader, "hidden")) trophy.hidden = (*hidden == "yes");
        if (const auto gid = ExtractAttribute(tagHeader, "gid")) {
            const auto parsedGid = ParseDecimalInt(*gid);
            if (!parsedGid || *parsedGid < 0 || *parsedGid > NP_TROPHY_NUM_MAX) return false;
            if (*parsedGid > 0) {
                trophy.groupId = *parsedGid - 1;
                maxGroup = std::max(maxGroup, *parsedGid);
            }
        }
        if (const auto pid = ExtractAttribute(tagHeader, "pid")) {
            const auto parsedPid = ParseDecimalInt(*pid);
            if (!parsedPid || (*parsedPid != -1 && (*parsedPid < 0 || *parsedPid >= NP_TROPHY_NUM_MAX))) return false;
            if (*parsedPid >= 0) trophy.platinumId = *parsedPid;
        }
        trophy.name = ExtractChildText(body, "name");
        trophy.description = ExtractChildText(body, "detail");
        trophyConfigs[*parsedId] = std::move(trophy);
        maxTrophy = std::max(maxTrophy, *parsedId + 1);
        pos = closeEnd;
    }

    if (maxTrophy == 0) return false;
    for (int id = 0; id < maxTrophy; ++id) {
        if (!trophyConfigs[id].present) return false;
    }

    index.title = std::move(title);
    index.description = std::move(description);
    index.baseGroup = std::move(baseGroup);
    index.groupConfigs = std::move(groupConfigs);
    index.trophyConfigs = std::move(trophyConfigs);
    index.trophies = maxTrophy;
    index.groups = maxGroup;
    index.hasConf = true;
    return true;
}

template <std::size_t TSize>
void CopyText(char (&destination)[TSize], const std::string& source) {
    const std::size_t length = std::min(source.size(), TSize - 1);
    std::memcpy(destination, source.data(), length);
    destination[length] = '\0';
}

std::optional<PackageIndex> ReadPackage(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return std::nullopt;
    const auto end = file.tellg();
    if (end < static_cast<std::streamoff>(TrpHeaderBytes)) return PackageIndex{};
    const auto fileSize = static_cast<std::uint64_t>(end);
    file.seekg(0);
    std::array<std::uint8_t, TrpHeaderBytes> header{};
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size()) || BigEndian32(header.data()) != TrpMagic) return PackageIndex{};
    const auto count = BigEndian32(header.data() + 0x10);
    if (BigEndian32(header.data() + 0x14) != TrpEntryBytes) return PackageIndex{};
    if (count > (fileSize - TrpHeaderBytes) / TrpEntryBytes) return PackageIndex{};
    PackageIndex index;
    std::optional<TrpEntry> confEntry;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::array<std::uint8_t, TrpEntryBytes> entry{};
        if (!file.read(reinterpret_cast<char*>(entry.data()), entry.size())) return PackageIndex{};
        const char* rawName = reinterpret_cast<const char*>(entry.data());
        const std::string_view name(rawName, strnlen(rawName, 32));
        const TrpEntry contents{BigEndian64(entry.data() + 32), BigEndian64(entry.data() + 40)};
        if (contents.offset > fileSize || contents.size > fileSize - contents.offset) return PackageIndex{};
        index.nonEmpty = true;
        int parsed = 0;
        if (name == "TROPCONF.SFM") confEntry = contents;
        else if (name == "ICON0.PNG") index.gameIcon = contents;
        else if (ParseNumberedPng(name, "GR", parsed)) index.groupIcons[parsed] = contents;
        else if (ParseNumberedPng(name, "TROP", parsed)) index.trophyIcons[parsed] = contents;
    }
    while (index.trophies < NP_TROPHY_NUM_MAX && index.trophyIcons[index.trophies]) ++index.trophies;
    while (index.groups < NP_TROPHY_NUM_MAX && index.groupIcons[index.groups]) ++index.groups;
    if (confEntry && confEntry->size <= 1024u * 1024u) {
        std::string xml(static_cast<std::size_t>(confEntry->size), '\0');
        file.seekg(static_cast<std::streamoff>(confEntry->offset));
        if (file.read(xml.data(), static_cast<std::streamsize>(xml.size()))) {
            ParseTrophyConfXml(xml, index);
        }
    }
    return index;
}

bool IsUnlocked(const TrophyFlagArray& flags, int id) {
    return (flags.bits[id >> 5] & (1u << (id & 31))) != 0;
}

bool IsValidTrophyId(const Context& context, int trophyId) {
    if (trophyId < 0 || trophyId >= context.trophies) return false;
    return !context.hasConf || context.trophyConfigs[trophyId].present;
}

bool IsPlatinumEarned(const Context& context, const TrophyFlagArray& flags, int platId) {
    if (!context.hasConf || !IsValidTrophyId(context, platId)) return false;
    if (context.trophyConfigs[platId].grade != NP_TROPHY_GRADE_PLATINUM) return false;
    if (IsUnlocked(flags, platId)) return false;
    bool hasPrerequisite = false;
    for (int id = 0; id < context.trophies; ++id) {
        if (id == platId || !context.trophyConfigs[id].present) continue;
        if (context.trophyConfigs[id].platinumId != platId) continue;
        hasPrerequisite = true;
        if (!IsUnlocked(flags, id)) return false;
    }
    return hasPrerequisite;
}

void SaveState(const Context& context, const TrophyFlagArray& flags) {
    const auto directory = context.state.parent_path();
    if (std::filesystem::create_directories(directory)) RecordWrittenPath_nid_no_patch(directory);
    const auto temporary = ResolvePath_nid_no_patch(("/_trophy/" + context.state.filename().string() + ".tmp").c_str());
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        for (std::size_t word = 0; word < 4; ++word) {
            for (std::uint32_t bits = flags.bits[word]; bits != 0; bits &= bits - 1) {
                const int id = static_cast<int>((word << 5) | static_cast<std::size_t>(std::countr_zero(bits)));
                file << id << '\n';
            }
        }
        file.flush();
        if (!file) {
            file.close();
            std::error_code removeError;
            std::filesystem::remove(temporary, removeError);
            throw std::runtime_error("sceNpTrophy: cannot write the unlock state " + temporary.string());
        }
    }
    File::RenameReplacing(temporary, context.state);
    RecordWrittenPath_nid_no_patch(context.state);
}

void LoadState(Context& context) {
    TrophyFlagArray unlocked{};
    TrophyFlagArray persisted{};
    std::uint32_t count = 0;
    std::error_code error;
    const bool exists = std::filesystem::exists(context.state, error);
    if (error) throw std::filesystem::filesystem_error("sceNpTrophy: cannot check the unlock state", context.state, error);
    if (!exists) {
        context.unlockedFlags = {};
        context.persistedFlags = {};
        context.unlockedCount = 0;
        return;
    }
    if (!std::filesystem::is_regular_file(context.state, error)) throw std::runtime_error("sceNpTrophy: cannot read the unlock state " + context.state.string());
    {
        std::ifstream file(context.state);
        if (!file) throw std::runtime_error("sceNpTrophy: cannot read the unlock state " + context.state.string());
        for (;;) {
            file >> std::ws;
            if (file.bad()) throw std::runtime_error("sceNpTrophy: cannot read the unlock state " + context.state.string());
            if (file.eof()) break;
            int id = 0;
            if (!(file >> id)) throw std::runtime_error("sceNpTrophy: malformed unlock state " + context.state.string());
            if (id >= 0 && id < static_cast<int>(sizeof(TrophyFlagArray::bits) * 8)) {
                persisted.bits[id >> 5] |= 1u << (id & 31);
            }
            if (IsValidTrophyId(context, id) && !IsUnlocked(unlocked, id)) {
                unlocked.bits[id >> 5] |= 1u << (id & 31);
                ++count;
            }
        }
    }
    if (context.hasConf) {
        bool repaired = false;
        for (int id = 0; id < context.trophies; ++id) {
            if (IsPlatinumEarned(context, unlocked, id)) {
                unlocked.bits[id >> 5] |= 1u << (id & 31);
                persisted.bits[id >> 5] |= 1u << (id & 31);
                ++count;
                repaired = true;
            }
        }
        if (repaired) SaveState(context, persisted);
    }
    context.unlockedFlags = unlocked;
    context.persistedFlags = persisted;
    context.unlockedCount = count;
}

int Lookup(int contextId, int handle, Context*& context) {
    if (contextId == NP_TROPHY_INVALID_ID) return NP_TROPHY_ERROR_INVALID_CONTEXT;
    if (handle == NP_TROPHY_INVALID_ID) return NP_TROPHY_ERROR_INVALID_HANDLE;
    const auto found = g_contexts.find(contextId);
    if (found == g_contexts.end()) return NP_TROPHY_ERROR_INVALID_CONTEXT;
    if (!g_handles.contains(handle)) return NP_TROPHY_ERROR_INVALID_HANDLE;
    context = &found->second;
    return 0;
}

int LookupLive(int contextId, int handle, Context*& context) {
    if (const int error = Lookup(contextId, handle, context)) return error;
    return g_abortedHandles.contains(handle) ? NP_TROPHY_ERROR_ABORT : 0;
}

int Groups(const Context& context) {
    return context.groups;
}

std::uint32_t GradeWeight(int grade) {
    switch (grade) {
        case NP_TROPHY_GRADE_GOLD: return 90u;
        case NP_TROPHY_GRADE_SILVER: return 30u;
        case NP_TROPHY_GRADE_BRONZE: return 15u;
        default: return 0u;
    }
}

struct GradeSummary {
    std::uint32_t total = 0;
    std::uint32_t platinum = 0;
    std::uint32_t gold = 0;
    std::uint32_t silver = 0;
    std::uint32_t bronze = 0;
    std::uint32_t totalWeight = 0;
    std::uint32_t unlocked = 0;
    std::uint32_t unlockedPlatinum = 0;
    std::uint32_t unlockedGold = 0;
    std::uint32_t unlockedSilver = 0;
    std::uint32_t unlockedBronze = 0;
    std::uint32_t unlockedWeight = 0;
};

GradeSummary Summarize(const Context& context, std::optional<int> filterGroupId) {
    GradeSummary summary{};
    for (int id = 0; id < context.trophies; ++id) {
        if (!IsValidTrophyId(context, id)) continue;
        const auto& trophy = context.trophyConfigs[id];
        if (filterGroupId && trophy.groupId != *filterGroupId) continue;
        ++summary.total;
        const std::uint32_t weight = GradeWeight(trophy.grade);
        summary.totalWeight += weight;
        const bool unlocked = IsUnlocked(context.unlockedFlags, id);
        if (unlocked) {
            ++summary.unlocked;
            summary.unlockedWeight += weight;
        }
        switch (trophy.grade) {
            case NP_TROPHY_GRADE_PLATINUM:
                ++summary.platinum;
                if (unlocked) ++summary.unlockedPlatinum;
                break;
            case NP_TROPHY_GRADE_GOLD:
                ++summary.gold;
                if (unlocked) ++summary.unlockedGold;
                break;
            case NP_TROPHY_GRADE_SILVER:
                ++summary.silver;
                if (unlocked) ++summary.unlockedSilver;
                break;
            case NP_TROPHY_GRADE_BRONZE:
                ++summary.bronze;
                if (unlocked) ++summary.unlockedBronze;
                break;
            default:
                break;
        }
    }
    return summary;
}

std::uint32_t Progress(const Context& context) {
    return context.trophies == 0 ? 0u : static_cast<std::uint32_t>(static_cast<std::size_t>(context.unlockedCount) * 100 / static_cast<std::size_t>(context.trophies));
}

std::uint32_t SummaryProgress(const GradeSummary& summary) {
    if (summary.totalWeight != 0) {
        return static_cast<std::uint32_t>(static_cast<std::size_t>(summary.unlockedWeight) * 100 / static_cast<std::size_t>(summary.totalWeight));
    }
    return summary.total == 0 ? 0u : static_cast<std::uint32_t>(static_cast<std::size_t>(summary.unlocked) * 100 / static_cast<std::size_t>(summary.total));
}

int FindEarnedPlatinum(const Context& context, const TrophyFlagArray& flags, int unlockedId) {
    if (!context.hasConf || !IsValidTrophyId(context, unlockedId)) return NP_TROPHY_INVALID_ID;
    const int platId = context.trophyConfigs[unlockedId].platinumId;
    if (platId == unlockedId || !IsPlatinumEarned(context, flags, platId)) return NP_TROPHY_INVALID_ID;
    return platId;
}

int CopyIcon(const Context& context, const std::optional<TrpEntry>& entry, void* buffer, std::uint64_t* size) {
    if (!entry) return NP_TROPHY_ERROR_ICON_FILE_NOT_FOUND;
    const std::uint64_t iconSize = entry->size;
    if (buffer == nullptr) {
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(size, &iconSize, sizeof(iconSize));
        errno = savedErrno;
        return copied ? 0 : NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    std::uint64_t capacity = 0;
    {
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&capacity, size, sizeof(capacity));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (capacity < iconSize) return NP_TROPHY_ERROR_INSUFFICIENT_BUFFER;
    std::ifstream file(context.package, std::ios::binary);
    file.seekg(static_cast<std::streamoff>(entry->offset));
    const GuestArena::HostWrite destination(buffer, entry->size);
    if (!destination.Open()) throw std::runtime_error("sceNpTrophy: the icon buffer is not writable");
    if (!file.read(static_cast<char*>(buffer), static_cast<std::streamsize>(entry->size))) return NP_TROPHY_ERROR_INVALID_TRP_FILE_FORMAT;
    const bool copied = GuestCopyOut_nid_no_patch(size, &iconSize, sizeof(iconSize));
    return copied ? 0 : NP_TROPHY_ERROR_INVALID_ARGUMENT;
}

}

extern "C" {

int APS5_VABI sceNpTrophyCreateContext(int* context, int userId, std::uint32_t serviceLabel, std::uint64_t options) {
    if (!context || options != 0) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    for (const auto& [id, existing] : g_contexts) {
        if (existing.userId == userId && existing.serviceLabel == serviceLabel) return NP_TROPHY_ERROR_CONTEXT_ALREADY_EXISTS;
    }
    const int id = g_nextContext;
    const bool copied = GuestCopyOut_nid_no_patch(context, &id, sizeof(id));
    if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    ++g_nextContext;
    g_contexts[id] = Context{userId, serviceLabel};
    return 0;
}

int APS5_VABI sceNpTrophyDestroyContext(int context) {
    std::lock_guard lock(g_mutex);
    return g_contexts.erase(context) == 1 ? 0 : NP_TROPHY_ERROR_INVALID_CONTEXT;
}

int APS5_VABI sceNpTrophyCreateHandle(int* handle) {
    if (!handle) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    const int id = g_nextHandle;
    if (!GuestCopyOut_nid_no_patch(handle, &id, sizeof(id))) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    ++g_nextHandle;
    g_handles.insert(id);
    return 0;
}

int APS5_VABI sceNpTrophyDestroyHandle(int handle) {
    std::lock_guard lock(g_mutex);
    g_abortedHandles.erase(handle);
    return g_handles.erase(handle) == 1 ? 0 : NP_TROPHY_ERROR_INVALID_HANDLE;
}

int APS5_VABI sceNpTrophyAbortHandle(int handle) {
    std::lock_guard lock(g_mutex);
    if (!g_handles.contains(handle)) return NP_TROPHY_ERROR_INVALID_HANDLE;
    g_abortedHandles.insert(handle);
    return 0;
}

int APS5_VABI sceNpTrophyRegisterContext(int contextId, int handle, std::uint64_t options) {
    if (options != 0) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (context->registered) return NP_TROPHY_ERROR_ALREADY_REGISTERED;
    char name[32];
    std::snprintf(name, sizeof(name), "trophy%02u.trp", context->serviceLabel);
    context->package = ResolvePath_nid_no_patch((std::string("/app0/sce_sys/trophy/") + name).c_str());
    const auto entries = ReadPackage(context->package);
    if (!entries) return NP_TROPHY_ERROR_TITLE_CONF_NOT_INSTALLED;
    if (!entries->nonEmpty) return NP_TROPHY_ERROR_INVALID_TRP_FILE_FORMAT;
    context->hasConf = entries->hasConf;
    context->gameIcon = entries->gameIcon;
    context->groupIcons = entries->groupIcons;
    context->trophyIcons = entries->trophyIcons;
    context->title = entries->title;
    context->description = entries->description;
    context->baseGroup = entries->baseGroup;
    context->groupConfigs = entries->groupConfigs;
    context->trophyConfigs = entries->trophyConfigs;
    context->trophies = entries->trophies;
    context->groups = entries->groups;
    std::snprintf(name, sizeof(name), "trophy%02u.%d", context->serviceLabel, context->userId);
    context->state = ResolvePath_nid_no_patch((std::string("/_trophy/") + name).c_str());
    LoadState(*context);
    context->registered = true;
    return 0;
}

int APS5_VABI sceNpTrophyGetTrophyUnlockState(int contextId, int handle, TrophyFlagArray* flags, std::uint32_t* count) {
    if (!flags || !count) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    const TrophyFlagArray localFlags = context->unlockedFlags;
    const std::uint32_t localCount = static_cast<std::uint32_t>(context->trophies);
    const int savedErrno = errno;
    if (!GuestCopyOut_nid_no_patch(flags, &localFlags, sizeof(localFlags)) ||
        !GuestCopyOut_nid_no_patch(count, &localCount, sizeof(localCount))) {
        errno = savedErrno;
        return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    errno = savedErrno;
    return 0;
}

int APS5_VABI sceNpTrophyUnlockTrophy(int contextId, int handle, int trophyId, int* platinumId) {
    if (!platinumId) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (!IsValidTrophyId(*context, trophyId)) return NP_TROPHY_ERROR_INVALID_TROPHY_ID;
    if (IsUnlocked(context->unlockedFlags, trophyId)) return NP_TROPHY_ERROR_TROPHY_ALREADY_UNLOCKED;
    TrophyFlagArray updated = context->unlockedFlags;
    TrophyFlagArray updatedPersisted = context->persistedFlags;
    updated.bits[trophyId >> 5] |= 1u << (trophyId & 31);
    updatedPersisted.bits[trophyId >> 5] |= 1u << (trophyId & 31);
    const int platinum = FindEarnedPlatinum(*context, updated, trophyId);
    if (platinum != NP_TROPHY_INVALID_ID) {
        updated.bits[platinum >> 5] |= 1u << (platinum & 31);
        updatedPersisted.bits[platinum >> 5] |= 1u << (platinum & 31);
    }
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(platinumId, &platinum, sizeof(platinum));
    errno = savedErrno;
    if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    SaveState(*context, updatedPersisted);
    context->unlockedFlags = updated;
    context->persistedFlags = updatedPersisted;
    context->unlockedCount += platinum != NP_TROPHY_INVALID_ID ? 2u : 1u;
    return 0;
}

int APS5_VABI sceNpTrophyGetGameIcon(int contextId, int handle, void* buffer, std::uint64_t* size) {
    if (!size) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    return CopyIcon(*context, context->gameIcon, buffer, size);
}

int APS5_VABI sceNpTrophyGetGroupIcon(int contextId, int handle, int groupId, void* buffer, std::uint64_t* size) {
    if (!size) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (groupId < 0 || groupId >= NP_TROPHY_NUM_MAX) return NP_TROPHY_ERROR_INVALID_GROUP_ID;
    return CopyIcon(*context, context->groupIcons[groupId], buffer, size);
}

int APS5_VABI sceNpTrophyGetTrophyIcon(int contextId, int handle, int trophyId, void* buffer, std::uint64_t* size) {
    if (!size) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (!IsValidTrophyId(*context, trophyId)) return NP_TROPHY_ERROR_INVALID_TROPHY_ID;
    if (!IsUnlocked(context->unlockedFlags, trophyId)) return NP_TROPHY_ERROR_TROPHY_NOT_UNLOCKED;
    return CopyIcon(*context, context->trophyIcons[trophyId], buffer, size);
}

int APS5_VABI sceNpTrophyGetGameInfo(int contextId, int handle, GameDetails* details, GameData* data) {
    if (!details && !data) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    if (details) {
        std::uint64_t detailsSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&detailsSize, &details->size, sizeof(detailsSize));
        errno = savedErrno;
        if (!copied || detailsSize != sizeof(GameDetails)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        std::uint64_t dataSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&dataSize, &data->size, sizeof(dataSize));
        errno = savedErrno;
        if (!copied || dataSize != sizeof(GameData)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (details) {
        GameDetails localDetails{};
        localDetails.size = sizeof(GameDetails);
        localDetails.numGroups = static_cast<std::uint32_t>(Groups(*context));
        localDetails.numTrophies = static_cast<std::uint32_t>(context->trophies);
        if (context->hasConf) {
            const GradeSummary summary = Summarize(*context, std::nullopt);
            localDetails.numPlatinum = summary.platinum;
            localDetails.numGold = summary.gold;
            localDetails.numSilver = summary.silver;
            localDetails.numBronze = summary.bronze;
            CopyText(localDetails.title, context->title);
            CopyText(localDetails.description, context->description);
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(details, &localDetails, sizeof(localDetails));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        GameData localData{};
        localData.size = sizeof(GameData);
        if (context->hasConf) {
            const GradeSummary summary = Summarize(*context, std::nullopt);
            localData.unlockedTrophies = summary.unlocked;
            localData.unlockedPlatinum = summary.unlockedPlatinum;
            localData.unlockedGold = summary.unlockedGold;
            localData.unlockedSilver = summary.unlockedSilver;
            localData.unlockedBronze = summary.unlockedBronze;
            localData.progressPercentage = SummaryProgress(summary);
        } else {
            localData.unlockedTrophies = context->unlockedCount;
            localData.progressPercentage = Progress(*context);
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(data, &localData, sizeof(localData));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    return 0;
}

int APS5_VABI sceNpTrophyGetGroupInfo(int contextId, int handle, int groupId, GroupDetails* details, GroupData* data) {
    if (!details && !data) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    if (details) {
        std::uint64_t detailsSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&detailsSize, &details->size, sizeof(detailsSize));
        errno = savedErrno;
        if (!copied || detailsSize != sizeof(GroupDetails)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        std::uint64_t dataSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&dataSize, &data->size, sizeof(dataSize));
        errno = savedErrno;
        if (!copied || dataSize != sizeof(GroupData)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (groupId != NP_TROPHY_BASE_GAME_GROUP_ID) {
        if (groupId < 0 || groupId >= Groups(*context)) return NP_TROPHY_ERROR_INVALID_GROUP_ID;
        if (!context->hasConf) NotImplemented_nid_no_patch(__func__);
    }
    if (details) {
        GroupDetails localDetails{};
        localDetails.size = sizeof(GroupDetails);
        localDetails.groupId = groupId;
        if (context->hasConf) {
            const GradeSummary summary = Summarize(*context, groupId);
            localDetails.numTrophies = summary.total;
            localDetails.numPlatinum = summary.platinum;
            localDetails.numGold = summary.gold;
            localDetails.numSilver = summary.silver;
            localDetails.numBronze = summary.bronze;
            const GroupConfig& group = groupId == NP_TROPHY_BASE_GAME_GROUP_ID ? context->baseGroup : context->groupConfigs[groupId];
            CopyText(localDetails.title, group.present ? group.title : (groupId == NP_TROPHY_BASE_GAME_GROUP_ID ? context->title : std::string{}));
            CopyText(localDetails.description, group.present ? group.description : (groupId == NP_TROPHY_BASE_GAME_GROUP_ID ? context->description : std::string{}));
        } else {
            localDetails.numTrophies = static_cast<std::uint32_t>(context->trophies);
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(details, &localDetails, sizeof(localDetails));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        GroupData localData{};
        localData.size = sizeof(GroupData);
        localData.groupId = groupId;
        if (context->hasConf) {
            const GradeSummary summary = Summarize(*context, groupId);
            localData.unlockedTrophies = summary.unlocked;
            localData.unlockedPlatinum = summary.unlockedPlatinum;
            localData.unlockedGold = summary.unlockedGold;
            localData.unlockedSilver = summary.unlockedSilver;
            localData.unlockedBronze = summary.unlockedBronze;
            localData.progressPercentage = SummaryProgress(summary);
        } else {
            localData.unlockedTrophies = context->unlockedCount;
            localData.progressPercentage = Progress(*context);
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(data, &localData, sizeof(localData));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    return 0;
}

int APS5_VABI sceNpTrophyGetTrophyInfo(int contextId, int handle, int trophyId, TrophyDetails* details, TrophyData* data) {
    if (!details && !data) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    if (details) {
        std::uint64_t detailsSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&detailsSize, &details->size, sizeof(detailsSize));
        errno = savedErrno;
        if (!copied || detailsSize != sizeof(TrophyDetails)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        std::uint64_t dataSize = 0;
        const int savedErrno = errno;
        const bool copied = GuestCopyIn_nid_no_patch(&dataSize, &data->size, sizeof(dataSize));
        errno = savedErrno;
        if (!copied || dataSize != sizeof(TrophyData)) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    if (!context->registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
    if (!IsValidTrophyId(*context, trophyId)) return NP_TROPHY_ERROR_INVALID_TROPHY_ID;
    if (!context->hasConf && Groups(*context) != 0) NotImplemented_nid_no_patch(__func__);
    if (details) {
        TrophyDetails localDetails{};
        localDetails.size = sizeof(TrophyDetails);
        localDetails.trophyId = trophyId;
        if (context->hasConf) {
            const TrophyConfig& trophy = context->trophyConfigs[trophyId];
            localDetails.trophyGrade = trophy.grade;
            localDetails.groupId = trophy.groupId;
            localDetails.hidden = trophy.hidden;
            CopyText(localDetails.name, trophy.name);
            CopyText(localDetails.description, trophy.description);
        } else {
            localDetails.trophyGrade = NP_TROPHY_GRADE_UNKNOWN;
            localDetails.groupId = NP_TROPHY_BASE_GAME_GROUP_ID;
        }
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(details, &localDetails, sizeof(localDetails));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    if (data) {
        TrophyData localData{};
        localData.size = sizeof(TrophyData);
        localData.trophyId = trophyId;
        localData.unlocked = IsUnlocked(context->unlockedFlags, trophyId);
        const int savedErrno = errno;
        const bool copied = GuestCopyOut_nid_no_patch(data, &localData, sizeof(localData));
        errno = savedErrno;
        if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    }
    return 0;
}

int APS5_VABI sceNpTrophyCaptureScreenshot(int handle, const ScreenshotTarget* targets, std::uint32_t numTargets) {
    if (!targets || numTargets == 0 || numTargets > NP_TROPHY_SCREENSHOT_TARGET_NUM_MAX) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::array<ScreenshotTarget, NP_TROPHY_SCREENSHOT_TARGET_NUM_MAX> localTargets{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(localTargets.data(), targets, sizeof(ScreenshotTarget) * numTargets);
    errno = savedErrno;
    if (!copied) return NP_TROPHY_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mutex);
    if (handle == NP_TROPHY_INVALID_ID || !g_handles.contains(handle)) return NP_TROPHY_ERROR_INVALID_HANDLE;
    if (g_abortedHandles.contains(handle)) return NP_TROPHY_ERROR_ABORT;
    for (std::uint32_t i = 0; i < numTargets; ++i) {
        if (localTargets[i].context == NP_TROPHY_INVALID_ID) return NP_TROPHY_ERROR_INVALID_CONTEXT;
        const auto found = g_contexts.find(localTargets[i].context);
        if (found == g_contexts.end()) return NP_TROPHY_ERROR_INVALID_CONTEXT;
        const Context& context = found->second;
        if (!context.registered) return NP_TROPHY_ERROR_NOT_REGISTERED;
        if (!IsValidTrophyId(context, localTargets[i].trophyId)) return NP_TROPHY_ERROR_INVALID_TROPHY_ID;
    }
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophyDetails(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophyFlagArray(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophyGroupArray(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophyGroupDetails(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophySetInfo(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophySetInfoInGroup(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophySetVersion(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigGetTrophyTitleDetails(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyConfigHasGroupFeature(const std::uint8_t* config) {
    std::uint8_t features = 0;
    if (!config || !GuestCopyIn_nid_no_patch(&features, config + 0x90, sizeof(features))) return 0;
    return features & 1;
}

int APS5_VABI sceNpTrophyGroupArrayGetNum(const std::uint32_t* groupArray) {
    std::uint32_t groups = 0;
    const bool copied = GuestCopyIn_nid_no_patch(&groups, groupArray, sizeof(groups));
    if (!copied) GuestFault_nid_no_patch(__func__);
    return std::popcount(groups);
}

int APS5_VABI sceNpTrophyIntAbortHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntCheckNetSyncTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntCreateHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntDestroyHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntGetLocalTrophySummary(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntGetProgress(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntGetRunningTitle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntGetRunningTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntGetTrpIconByUri(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntNetSyncTitle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyIntNetSyncTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophyNumInfoGetTotal(const std::uint32_t* numInfo) {
    std::array<std::uint32_t, 4> counts{};
    const bool copied = GuestCopyIn_nid_no_patch(counts.data(), numInfo, sizeof(counts));
    if (!copied) GuestFault_nid_no_patch(__func__);
    return static_cast<int>(counts[0] + counts[1] + counts[2] + counts[3]);
}

int APS5_VABI sceNpTrophySetInfoGetTrophyFlagArray(const std::uint8_t* setInfo, std::uint8_t* flagArray) {
    std::array<std::uint8_t, 64> localInput{};
    const int savedErrno = errno;
    const bool read = GuestCopyIn_nid_no_patch(localInput.data(), setInfo, localInput.size());
    errno = savedErrno;
    if (!read) GuestFault_nid_no_patch(__func__);
    std::array<std::uint8_t, 16> localFlags{};
    int count = 0;
    for (std::size_t index = 0; index < 16; ++index) {
        localFlags[index] = localInput[index] | localInput[16 + index] | localInput[32 + index] | localInput[48 + index];
        count += std::popcount(localFlags[index]);
    }
    const bool written = GuestCopyOut_nid_no_patch(flagArray, localFlags.data(), localFlags.size());
    errno = savedErrno;
    if (!written) GuestFault_nid_no_patch(__func__);
    return count;
}

int APS5_VABI sceNpTrophySetInfoGetTrophyNum(const std::uint8_t* setInfo) {
    std::array<std::uint8_t, 64> flags{};
    const bool copied = GuestCopyIn_nid_no_patch(flags.data(), setInfo, sizeof(flags));
    if (!copied) GuestFault_nid_no_patch(__func__);
    int count = 0;
    for (std::size_t index = 0; index < 64; ++index) count += std::popcount(flags[index]);
    return count;
}

int APS5_VABI sceNpTrophyShowTrophyList(int contextId, int handle) {
    std::lock_guard lock(g_mutex);
    Context* context = nullptr;
    if (const int error = LookupLive(contextId, handle, context)) return error;
    return context->registered ? 0 : NP_TROPHY_ERROR_NOT_REGISTERED;
}

int APS5_VABI sceNpTrophySystemAbortHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemBuildGroupIconUri(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemBuildNetTrophyIconUri(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemBuildTitleIconUri(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemBuildTrophyIconUri(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCheckCallback(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCheckNetSyncTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCheckRecoveryRequired(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCloseStorage(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCreateContext(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemCreateHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemDbgCtl(void) {
    return static_cast<int>(0x80551692);
}

int APS5_VABI sceNpTrophySystemDebugLockTrophy(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemDebugUnlockTrophy(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemDestroyContext(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemDestroyHandle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemDestroyTrophyConfig(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetDbgParam(void) {
    return static_cast<int>(0x80551692);
}

int APS5_VABI sceNpTrophySystemGetDbgParamInt(void) {
    return static_cast<int>(0x80551692);
}

int APS5_VABI sceNpTrophySystemGetGroupIcon(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetLocalTrophySummary(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetNextTitleFileEntryStatus(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetProgress(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTitleFileStatus(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTitleIcon(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTitleSyncStatus(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTrophyConfig(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTrophyData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTrophyGroupData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTrophyIcon(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetTrophyTitleData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetUserFileInfo(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemGetUserFileStatus(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemIsServerAvailable(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemNetSyncTitle(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemNetSyncTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemOpenStorage(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemPerformRecovery(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemRegisterTitleSyncedCallback(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemRegisterTitleUpdateCallback(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemRemoveAll(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemRemoveTitleData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemRemoveUserData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemSetDbgParam(void) {
    return static_cast<int>(0x80551692);
}

int APS5_VABI sceNpTrophySystemSetDbgParamInt(void) {
    return static_cast<int>(0x80551692);
}

int APS5_VABI sceNpTrophySystemUnregisterTitleSyncedCallback(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemUnregisterTitleUpdateCallback(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapDebugLockTrophy(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapDebugUnlockTrophy(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetGroupDetails(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetPlayedTrophyTitles(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetTitleDetails(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetTrophyDetailsArray(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetTrophyTitleIdsByNpTitleId(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapRemoveAll(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapRemoveTitleData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapRemoveUserData(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpTrophySystemWrapGetGroupData() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetGroupDataArray() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetGroupDetailsArray() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetTitleData() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetTrophyData() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetTrophyDataArray() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpTrophySystemWrapGetTrophyDetails() {
    NotImplemented_nid_no_patch(__func__);
}

}

namespace {

constexpr std::array<std::uint32_t, 20> NpTrophySharedResultCodes = {
    0x8002002du, 0x80020060u, 0x80551611u, 0x80551615u, 0x80551616u,
    0x80551618u, 0x80551627u, 0x8055168cu, 0x805516a2u, 0x805516a3u,
    0x805516a7u, 0x805516aeu, 0x805516b2u, 0x805516b7u, 0x805516b8u,
    0x805516c4u, 0x805516ceu, 0x805516e9u, 0x805516f4u, 0x805516fbu
};

bool IsNpTrophySharedResultCode(std::uint32_t code) {
    return std::find(NpTrophySharedResultCodes.begin(), NpTrophySharedResultCodes.end(), code) != NpTrophySharedResultCodes.end();
}

}


extern "C" {

bool APS5_VABI libSceNpTrophyUnknown__plus_O9vU1CpGZA_nid_no_patch(int result) {
    const auto code = static_cast<std::uint32_t>(result);
    return code == 0x8055169bu || code == 0x805516d1u;
}
APS5_EXPORT("+O9vU1CpGZA", libSceNpTrophyUnknown__plus_O9vU1CpGZA_nid_no_patch);

bool APS5_VABI libSceNpTrophyUnknown__plus_not13BEdVI_nid_no_patch(int result) {
    const auto code = static_cast<std::uint32_t>(result);
    return IsNpTrophySharedResultCode(code) || code == 0x805516b4u;
}
APS5_EXPORT("+not13BEdVI", libSceNpTrophyUnknown__plus_not13BEdVI_nid_no_patch);

bool APS5_VABI libSceNpTrophyUnknown_FJZW2oHUHFk_nid_no_patch(int result) {
    return static_cast<std::uint32_t>(result) == 0x80551612u;
}
APS5_EXPORT("FJZW2oHUHFk", libSceNpTrophyUnknown_FJZW2oHUHFk_nid_no_patch);

int APS5_VABI libSceNpTrophyUnknown_bGnKq23jqek_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("bGnKq23jqek", libSceNpTrophyUnknown_bGnKq23jqek_nid_no_patch);

int APS5_VABI libSceNpTrophyUnknown_lX611WLCvX0_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("lX611WLCvX0", libSceNpTrophyUnknown_lX611WLCvX0_nid_no_patch);

bool APS5_VABI libSceNpTrophyUnknown_n4AHGHb_minus_pfY_nid_no_patch(int result) {
    return IsNpTrophySharedResultCode(static_cast<std::uint32_t>(result));
}
APS5_EXPORT("n4AHGHb-pfY", libSceNpTrophyUnknown_n4AHGHb_minus_pfY_nid_no_patch);

}
