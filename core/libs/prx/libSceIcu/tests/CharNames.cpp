#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libkernel/include/Api.hpp"
#include "unicode/uchar.h"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <source_location>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t Page = 0x4000;
constexpr std::size_t MappingBytes = Page * 2;

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "ICU char names check failed at line %u\n", location.line());
    std::abort();
}

template<typename TCall>
void Faults(TCall call) {
    const auto beforeNotImpl = NotImplementedCalls_nid_no_patch();
    errno = EINVAL;
    bool faulted = false;
    try { call(); }
    catch (const std::exception&) { faulted = true; }
    Require(faulted);
    Require(errno == EINVAL);
    Require(NotImplementedCalls_nid_no_patch() == beforeNotImpl);
}

struct Mapping {
    std::int64_t physical = 0;
    char* data = nullptr;

    Mapping() {
        Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, MappingBytes, 0, 0, &physical) == 0);
        void* address = nullptr;
        Require(sceKernelMapDirectMemory(&address, MappingBytes, 3, 0, physical, 0) == 0);
        data = static_cast<char*>(address);
        Require(data != nullptr);
    }

    ~Mapping() {
        Require(sceKernelMprotect(data, MappingBytes, 3) == 0);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(data), MappingBytes) == 0);
        Require(sceKernelReleaseDirectMemory(physical, MappingBytes) == 0);
    }
};

struct EnumRecord {
    std::int32_t code;
    std::int32_t choice;
    std::string name;
};

struct EnumState {
    std::vector<EnumRecord> records;
    std::size_t stopAfter = 0;
};

std::int8_t APS5_VABI CollectName(void* context, std::int32_t code, std::int32_t choice,
                                  const char* name, std::int32_t length) {
    auto& state = *static_cast<EnumState*>(context);
    state.records.push_back({code, choice, std::string(name, static_cast<std::size_t>(length))});
    if (state.stopAfter != 0 && state.records.size() >= state.stopAfter) return 0;
    return 1;
}

void CharNameBasics() {
    std::array<char, 128> buffer{};
    std::int32_t status = U_ZERO_ERROR;

    std::int32_t length = u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, buffer.data(),
                                                 static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(length == 22);
    Require(std::strcmp(buffer.data(), "LATIN CAPITAL LETTER A") == 0);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x1f600, U_UNICODE_CHAR_NAME, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(std::strcmp(buffer.data(), "GRINNING FACE") == 0);
    Require(length == 13);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x4e00, U_UNICODE_CHAR_NAME, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(std::strcmp(buffer.data(), "CJK UNIFIED IDEOGRAPH-4E00") == 0);
    Require(length == 26);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0xac00, U_UNICODE_CHAR_NAME, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(std::strcmp(buffer.data(), "HANGUL SYLLABLE GA") == 0);
    Require(length == 18);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x0000, U_EXTENDED_CHAR_NAME, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(std::strcmp(buffer.data(), "<control-0000>") == 0);
    Require(length == 14);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x01a2, U_CHAR_NAME_ALIAS, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(std::strcmp(buffer.data(), "LATIN CAPITAL LETTER GHA") == 0);
    Require(length == 24);

    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x0000, U_UNICODE_10_CHAR_NAME, buffer.data(),
                                    static_cast<std::int32_t>(buffer.size()), &status);
    Require(status == U_ZERO_ERROR);
    Require(length == 0 && buffer[0] == '\0');

    for (const std::int32_t badCode : {-1, 0x110000}) {
        status = U_ZERO_ERROR;
        buffer[0] = 'X';
        length = u_charName_nid_postfix(badCode, U_UNICODE_CHAR_NAME, buffer.data(),
                                        static_cast<std::int32_t>(buffer.size()), &status);
        Require(status == U_ZERO_ERROR);
        Require(length == 0 && buffer[0] == '\0');
    }
}

void CharNamePreflightAndErrors() {
    std::int32_t status = U_ZERO_ERROR;
    std::int32_t length = u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, nullptr, 0, &status);
    Require(status == U_BUFFER_OVERFLOW_ERROR);
    Require(length == 22);

    std::array<char, 23> exact{};
    exact.fill('Z');
    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, exact.data(), 22, &status);
    Require(status == U_STRING_NOT_TERMINATED_WARNING);
    Require(length == 22);
    Require(std::memcmp(exact.data(), "LATIN CAPITAL LETTER A", 22) == 0);
    Require(exact[22] == 'Z');

    std::array<char, 8> truncated{};
    truncated.fill('Z');
    status = U_ZERO_ERROR;
    length = u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, truncated.data(), 5, &status);
    Require(status == U_BUFFER_OVERFLOW_ERROR);
    Require(length == 22);
    Require(truncated[5] == 'Z');

    Require(u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, exact.data(), 23, nullptr) == 0);

    status = U_INTERNAL_PROGRAM_ERROR;
    Require(u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, exact.data(), 23, &status) == 0);
    Require(status == U_INTERNAL_PROGRAM_ERROR);

    for (const std::int32_t badChoice : {-1, static_cast<std::int32_t>(U_CHAR_NAME_CHOICE_COUNT)}) {
        status = U_ZERO_ERROR;
        Require(u_charName_nid_postfix(0x0041, badChoice, exact.data(), 23, &status) == 0);
        Require(status == U_ILLEGAL_ARGUMENT_ERROR);
    }

    status = U_ZERO_ERROR;
    Require(u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, exact.data(), -1, &status) == 0);
    Require(status == U_ILLEGAL_ARGUMENT_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, nullptr, 1, &status) == 0);
    Require(status == U_ILLEGAL_ARGUMENT_ERROR);
}

void CharFromNameChecks() {
    std::int32_t status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "LATIN CAPITAL LETTER A", &status) == 0x0041);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "GRINNING FACE", &status) == 0x1f600);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "CJK UNIFIED IDEOGRAPH-4E00", &status) == 0x4e00);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "HANGUL SYLLABLE GA", &status) == 0xac00);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_EXTENDED_CHAR_NAME, "<control-0000>", &status) == 0x0000);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_CHAR_NAME_ALIAS, "LATIN CAPITAL LETTER GHA", &status) == 0x01a2);
    Require(status == U_ZERO_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "NOT A REAL UNICODE NAME", &status) == 0xffff);
    Require(status == U_ILLEGAL_CHAR_FOUND);

    const std::string oversized(200, 'A');
    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, oversized.c_str(), &status) == 0xffff);
    Require(status == U_ILLEGAL_CHAR_FOUND);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "", &status) == 0xffff);
    Require(status == U_ILLEGAL_ARGUMENT_ERROR);

    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "LATIN CAPITAL LETTER A", nullptr) == 0xffff);

    status = U_MEMORY_ALLOCATION_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "LATIN CAPITAL LETTER A", &status) == 0xffff);
    Require(status == U_MEMORY_ALLOCATION_ERROR);

    status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, nullptr, &status) == 0xffff);
    Require(status == U_ILLEGAL_ARGUMENT_ERROR);

    for (const std::int32_t badChoice : {-1, static_cast<std::int32_t>(U_CHAR_NAME_CHOICE_COUNT)}) {
        status = U_ZERO_ERROR;
        Require(u_charFromName_nid_postfix(badChoice, "LATIN CAPITAL LETTER A", &status) == 0xffff);
        Require(status == U_ILLEGAL_ARGUMENT_ERROR);
    }
}

void EnumCharNamesChecks() {
    EnumState state;
    std::int32_t status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0x0041, 0x0044, CollectName, &state, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_ZERO_ERROR);
    Require(state.records.size() == 3);
    Require(state.records[0].code == 0x0041 && state.records[0].choice == U_UNICODE_CHAR_NAME &&
            state.records[0].name == "LATIN CAPITAL LETTER A");
    Require(state.records[1].code == 0x0042 && state.records[1].name == "LATIN CAPITAL LETTER B");
    Require(state.records[2].code == 0x0043 && state.records[2].name == "LATIN CAPITAL LETTER C");

    EnumState stopped;
    stopped.stopAfter = 2;
    status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0x0041, 0x0050, CollectName, &stopped, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_ZERO_ERROR);
    Require(stopped.records.size() == 2);
    Require(stopped.records[0].code == 0x0041 && stopped.records[1].code == 0x0042);

    EnumState algorithmic;
    status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0xac00, 0xac02, CollectName, &algorithmic, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_ZERO_ERROR);
    Require(algorithmic.records.size() == 2);
    Require(algorithmic.records[0].name == "HANGUL SYLLABLE GA");

    EnumState extended;
    status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0x0000, 0x0002, CollectName, &extended, U_EXTENDED_CHAR_NAME, &status);
    Require(status == U_ZERO_ERROR);
    Require(extended.records.size() == 2);
    Require(extended.records[0].name == "<control-0000>");

    EnumState empty;
    status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0x0050, 0x0040, CollectName, &empty, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_ZERO_ERROR);
    Require(empty.records.empty());

    u_enumCharNames_nid_postfix(0x0041, 0x0044, CollectName, &empty, U_UNICODE_CHAR_NAME, nullptr);
    Require(empty.records.empty());

    status = U_INTERNAL_PROGRAM_ERROR;
    u_enumCharNames_nid_postfix(0x0041, 0x0044, CollectName, &empty, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_INTERNAL_PROGRAM_ERROR);
    Require(empty.records.empty());

    status = U_ZERO_ERROR;
    u_enumCharNames_nid_postfix(0x0041, 0x0044, nullptr, &empty, U_UNICODE_CHAR_NAME, &status);
    Require(status == U_ILLEGAL_ARGUMENT_ERROR);

    for (const std::int32_t badChoice : {-1, static_cast<std::int32_t>(U_CHAR_NAME_CHOICE_COUNT)}) {
        status = U_ZERO_ERROR;
        u_enumCharNames_nid_postfix(0x0041, 0x0044, CollectName, &empty, badChoice, &status);
        Require(status == U_ILLEGAL_ARGUMENT_ERROR);
    }
}

void GuestPointerSafety() {
    Mapping mapping;
    auto* page0 = mapping.data;
    auto* page1 = mapping.data + Page;
    auto* statusSlot = reinterpret_cast<std::int32_t*>(page0 + 64);

    {
        const GuestArena::HostWrite access(page0, Page);
        Require(access.Open());
        *statusSlot = U_ZERO_ERROR;
        const char* label = "LATIN CAPITAL LETTER A";
        const std::size_t len = std::strlen(label);
        std::memcpy(page0 + Page - (len + 1), label, len + 1);
    }

    Require(sceKernelMprotect(page1, Page, 0) == 0);

    std::int32_t status = U_ZERO_ERROR;
    Require(u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, page0 + Page - 23, &status) == 0x0041);
    Require(status == U_ZERO_ERROR);

    Faults([&] { u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, page1, 32, &status); });
    Faults([&] { u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, page0 + Page - 4, 32, &status); });
    Faults([&] { u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, page0, 32, reinterpret_cast<std::int32_t*>(page1)); });
    Faults([&] { u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, page1, &status); });
    Faults([&] { u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "LATIN CAPITAL LETTER A", reinterpret_cast<std::int32_t*>(page1)); });
    Faults([&] { u_enumCharNames_nid_postfix(0x0041, 0x0042, CollectName, nullptr, U_UNICODE_CHAR_NAME, reinterpret_cast<std::int32_t*>(page1)); });
    Faults([&] {
        u_enumCharNames_nid_postfix(0x0041, 0x0042, reinterpret_cast<Icu::EnumCharNamesFn>(page0), nullptr, U_UNICODE_CHAR_NAME, &status);
    });

    Require(sceKernelMprotect(page1, Page, 1) == 0);
    Faults([&] { u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, page1, 32, &status); });
    Faults([&] { u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, nullptr, 0, reinterpret_cast<std::int32_t*>(page1)); });
    Faults([&] { u_charFromName_nid_postfix(U_UNICODE_CHAR_NAME, "NOT A REAL NAME", reinterpret_cast<std::int32_t*>(page1)); });
    Faults([&] { u_enumCharNames_nid_postfix(0x0041, 0x0042, nullptr, nullptr, U_UNICODE_CHAR_NAME, reinterpret_cast<std::int32_t*>(page1)); });

    Require(sceKernelMprotect(page1, Page, 3) == 0);
    std::int32_t mappedStatus = U_ZERO_ERROR;
    const std::int32_t length = u_charName_nid_postfix(0x0041, U_UNICODE_CHAR_NAME, page1, 32, &mappedStatus);
    Require(mappedStatus == U_ZERO_ERROR);
    Require(length == 22);
    Require(std::strcmp(page1, "LATIN CAPITAL LETTER A") == 0);
}

} // namespace

int main() {
    CharNameBasics();
    CharNamePreflightAndErrors();
    CharFromNameChecks();
    EnumCharNamesChecks();
    GuestPointerSafety();
    std::printf("ICU char names checks passed\n");
}
