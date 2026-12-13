#include "FreeTypeFontFixture.hpp"
#include "prx/libSceFreeType/include/GuestObjects.hpp"
#include "prx/libSceFreeTypeOt/libSceFreeTypeOt.hpp"
#include "tests/CommandLineArgument.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GX_VALIDATE_H
#include FT_MODULE_H
#include FT_OPENTYPE_VALIDATE_H

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

using FreeType::GuestDebugHookFunc;
using FreeType::GuestFaceRec;
using FreeType::GuestLibrary;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "libSceFreeTypeOt validation: %s\n", message);
    std::exit(1);
}

bool IsGuestFault(const std::exception& error) {
    return std::strstr(error.what(), "called with an input the console module faults on") != nullptr;
}

template <typename TCall>
bool Faults(TCall call) {
    try {
        call();
    } catch (const std::exception& error) {
        return IsGuestFault(error);
    }
    return false;
}

class ReadOnlyPage {
public:
    ReadOnlyPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize;
        memory = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
#else
        size = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        memory = mmap(nullptr, size, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED) memory = nullptr;
#endif
        Require(memory != nullptr, "allocate read-only page");
    }

    ~ReadOnlyPage() {
        if (!memory) return;
#ifdef _WIN32
        VirtualFree(memory, 0, MEM_RELEASE);
#else
        munmap(memory, size);
#endif
    }

    void* Data() const {
        return memory;
    }

private:
    void* memory = nullptr;
    std::size_t size = 0;
};

template <typename TFunc>
void Resolve(TFunc& target, void* library, bool patched, const char* nid, const char* symbol) {
    const char* name = patched ? nid : symbol;
#ifdef _WIN32
    target = reinterpret_cast<TFunc>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
    target = reinterpret_cast<TFunc>(dlsym(library, name));
#endif
    Require(target != nullptr, name);
}

std::vector<unsigned char> BuildFontWithTables(const std::vector<std::pair<const char*, std::vector<unsigned char>>>& extraTables,
                                               bool includeGlyphProgram = false) {
    const int width = 700;
    std::vector<unsigned char> head;
    Put32(head, 0x00010000u);
    Put32(head, 0x00010000u);
    Put32(head, 0);
    Put32(head, 0x5F0F3CF5u);
    PutAll16(head, {0x000B, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, width, 800, 0, 8, 2, 0, 0});
    std::vector<unsigned char> hhea;
    Put32(hhea, 0x00010000u);
    PutAll16(hhea, {800, -200, 0, width, 0, 0, width, 1, 0, 0, 0, 0, 0, 0, 0, 2});
    std::vector<unsigned char> maxp;
    Put32(maxp, 0x00010000u);
    PutAll16(maxp, {2, 4, 1, 0, 0, 2, 0, 0, 0, 0, 16, 16, 0, 0});
    std::vector<unsigned char> hmtx;
    PutAll16(hmtx, {width, 0, width, 100});
    std::vector<unsigned char> glyf;
    if (includeGlyphProgram) {
        PutAll16(glyf, {1, 100, 0, width - 100, 700, 3, 2});
        glyf.push_back(0x00);
        glyf.push_back(0x01);
    } else {
        PutAll16(glyf, {1, 100, 0, width - 100, 700, 3, 0});
    }
    glyf.insert(glyf.end(), {1, 1, 1, 1});
    PutAll16(glyf, {100, 0, width - 200, 0, 0, 700, 0, -700});
    if (glyf.size() % 2 != 0) glyf.push_back(0);
    std::vector<unsigned char> loca;
    PutAll16(loca, {0, 0, static_cast<int>(glyf.size() / 2)});
    std::vector<unsigned char> cmap;
    PutAll16(cmap, {0, 1, 3, 1});
    Put32(cmap, 12);
    PutAll16(cmap, {4, 32, 0, 4, 4, 1, 0, 'A', 0xFFFF, 0, 'A', 0xFFFF, 1 - 'A', 1, 0, 0});

    std::vector<std::pair<std::string, std::vector<unsigned char>>> tables = {
        {"cmap", cmap}, {"glyf", glyf}, {"head", head}, {"hhea", hhea}, {"hmtx", hmtx}, {"loca", loca}, {"maxp", maxp}};
    for (const auto& entry : extraTables) {
        tables.emplace_back(entry.first, entry.second);
    }
    std::sort(tables.begin(), tables.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    unsigned power = 1;
    unsigned selector = 0;
    while (power <= tables.size() / 2) {
        power *= 2;
        ++selector;
    }
    std::vector<unsigned char> font;
    Put32(font, 0x00010000u);
    PutAll16(font, {static_cast<int>(tables.size()), static_cast<int>(power * 16), static_cast<int>(selector),
                    static_cast<int>(tables.size() * 16 - power * 16)});
    std::uint32_t offset = 12 + static_cast<std::uint32_t>(tables.size()) * 16;
    for (const auto& [tag, data] : tables) {
        font.insert(font.end(), tag.begin(), tag.end());
        Put32(font, 0);
        Put32(font, offset);
        Put32(font, static_cast<std::uint32_t>(data.size()));
        offset += (static_cast<std::uint32_t>(data.size()) + 3u) & ~3u;
    }
    for (const auto& [tag, data] : tables) {
        font.insert(font.end(), data.begin(), data.end());
        font.resize((font.size() + 3u) & ~std::size_t{3});
    }
    return font;
}

std::vector<unsigned char> ValidGdefTable() {
    std::vector<unsigned char> gdef;
    Put32(gdef, 0x00010000u);
    PutAll16(gdef, {0, 0, 0, 0});
    return gdef;
}

std::vector<unsigned char> InvalidGdefTable() {
    std::vector<unsigned char> gdef;
    Put32(gdef, 0x00020000u);
    PutAll16(gdef, {0, 0, 0, 0});
    return gdef;
}

std::vector<unsigned char> ValidAppleKernTable() {
    std::vector<unsigned char> kern;
    Put32(kern, 0x00010000u);
    Put32(kern, 1);
    Put32(kern, 22);
    Put16(kern, 0x0000u);
    Put16(kern, 0x0000u);
    Put16(kern, 1);
    Put16(kern, 6);
    Put16(kern, 0);
    Put16(kern, 0);
    PutAll16(kern, {0, 1, -20});
    return kern;
}

std::vector<unsigned char> InvalidAppleKernTable() {
    std::vector<unsigned char> kern;
    Put32(kern, 0x00010000u);
    Put32(kern, 1);
    Put32(kern, 100);
    return kern;
}

int g_debugHookCallsA = 0;
int g_debugHookCallsB = 0;
void* g_debugHookExecA = nullptr;
void* g_debugHookExecB = nullptr;

std::int32_t APS5_VABI TestDebugHookA(void* exec) {
    if (exec) {
        ++g_debugHookCallsA;
        g_debugHookExecA = exec;
    }
    return 0;
}

std::int32_t APS5_VABI TestDebugHookB(void* exec) {
    if (exec) {
        ++g_debugHookCallsB;
        g_debugHookExecB = exec;
    }
    return 0;
}

bool HasValidatorModule(const char* name) {
#if defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    FT_Library probe = nullptr;
    Require(FT_Init_FreeType(&probe) == 0 && probe, "init probe library");
    const bool present = FT_Get_Module(probe, name) != nullptr;
    Require(FT_Done_FreeType(probe) == 0, "done probe library");
    return present;
#else
    (void)name;
    return true;
#endif
}

struct Exports {
    decltype(&FT_Init_FreeType_nid_postfix) init = nullptr;
    decltype(&FT_Done_FreeType_nid_postfix) finish = nullptr;
    decltype(&FT_New_Memory_Face_nid_postfix) newMemoryFace = nullptr;
    decltype(&FT_Done_Face_nid_postfix) doneFace = nullptr;
    decltype(&FT_Set_Pixel_Sizes_nid_postfix) setPixelSizes = nullptr;
    decltype(&FT_Load_Glyph_nid_postfix) loadGlyph = nullptr;
    decltype(&FT_OpenType_Validate_nid_postfix) otValidate = nullptr;
    decltype(&FT_OpenType_Free_nid_postfix) otFree = nullptr;
    decltype(&FT_TrueTypeGX_Validate_nid_postfix) gxValidate = nullptr;
    decltype(&FT_TrueTypeGX_Free_nid_postfix) gxFree = nullptr;
    decltype(&FT_Set_Debug_Hook_nid_postfix) setDebugHook = nullptr;
};

void TestOpenTypeValidation(const Exports& exports, GuestLibrary* library, const ReadOnlyPage& readOnly) {
    const bool hasOtValid = HasValidatorModule("otvalid");
    const std::vector<unsigned char> gdef = ValidGdefTable();
    const std::vector<unsigned char> font = BuildFontWithTables({{"GDEF", gdef}});
    GuestFaceRec* face = nullptr;
    Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &face) == 0 && face,
            "open font with valid GDEF");

    const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(1);
    const std::uint8_t* gdefOut = reinterpret_cast<const std::uint8_t*>(1);
    const std::uint8_t* gpos = reinterpret_cast<const std::uint8_t*>(1);
    const std::uint8_t* gsub = reinterpret_cast<const std::uint8_t*>(1);
    const std::uint8_t* jstf = reinterpret_cast<const std::uint8_t*>(1);

    Require(exports.otValidate(nullptr, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, &jstf) == FT_Err_Invalid_Face_Handle,
            "null face returns Invalid_Face_Handle");
    Require(exports.otValidate(face, FT_VALIDATE_OT, nullptr, &gdefOut, &gpos, &gsub, &jstf) == FT_Err_Invalid_Argument,
            "null BASE output returns Invalid_Argument");
    Require(exports.otValidate(face, FT_VALIDATE_OT, &base, nullptr, &gpos, &gsub, &jstf) == FT_Err_Invalid_Argument,
            "null GDEF output returns Invalid_Argument");
    Require(exports.otValidate(face, FT_VALIDATE_OT, &base, &gdefOut, nullptr, &gsub, &jstf) == FT_Err_Invalid_Argument,
            "null GPOS output returns Invalid_Argument");
    Require(exports.otValidate(face, FT_VALIDATE_OT, &base, &gdefOut, &gpos, nullptr, &jstf) == FT_Err_Invalid_Argument,
            "null GSUB output returns Invalid_Argument");
    Require(exports.otValidate(face, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, nullptr) == FT_Err_Invalid_Argument,
            "null JSTF output returns Invalid_Argument");

    auto* badOut = static_cast<const std::uint8_t**>(readOnly.Data());
    Require(Faults([&] { exports.otValidate(face, FT_VALIDATE_GDEF, badOut, &gdefOut, &gpos, &gsub, &jstf); }),
            "unwritable output faults");
    Require(Faults([&] { exports.otValidate(reinterpret_cast<GuestFaceRec*>(0x10), FT_VALIDATE_GDEF, &base, &gdefOut, &gpos, &gsub, &jstf); }),
            "unreadable face faults");

    const int result = exports.otValidate(face, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, &jstf);
    if (hasOtValid) {
        Require(result == 0, "valid GDEF validates");
        Require(base == nullptr && gpos == nullptr && gsub == nullptr && jstf == nullptr, "absent OpenType tables are null");
        Require(gdefOut != nullptr && std::memcmp(gdefOut, gdef.data(), gdef.size()) == 0, "validated GDEF bytes match");
        exports.otFree(face, gdefOut);
    } else {
        Require(result == FT_Err_Unimplemented_Feature, "missing system otvalid returns Unimplemented_Feature");
        Require(base == reinterpret_cast<const std::uint8_t*>(1) && gdefOut == reinterpret_cast<const std::uint8_t*>(1) &&
                    gpos == reinterpret_cast<const std::uint8_t*>(1) && gsub == reinterpret_cast<const std::uint8_t*>(1) &&
                    jstf == reinterpret_cast<const std::uint8_t*>(1),
                "missing system otvalid leaves outputs untouched");
    }
    exports.otFree(face, nullptr);
    exports.otFree(nullptr, nullptr);
    Require(Faults([&] { exports.otFree(reinterpret_cast<GuestFaceRec*>(0x10), nullptr); }), "FT_OpenType_Free faults on bad face");
    Require(exports.doneFace(face) == 0, "close valid GDEF face");

    if (!hasOtValid) return;

    const std::vector<unsigned char> badFont = BuildFontWithTables({{"GDEF", InvalidGdefTable()}});
    GuestFaceRec* badFace = nullptr;
    Require(exports.newMemoryFace(library, badFont.data(), static_cast<std::int64_t>(badFont.size()), 0, &badFace) == 0 && badFace,
            "open font with invalid GDEF");
    const std::uint8_t* sentinel = reinterpret_cast<const std::uint8_t*>(0x42);
    gdefOut = sentinel;
    const int badResult = exports.otValidate(badFace, FT_VALIDATE_GDEF, &base, &gdefOut, &gpos, &gsub, &jstf);
    Require(badResult != 0 && gdefOut == sentinel, "invalid GDEF fails without writing outputs");
    Require(exports.doneFace(badFace) == 0, "close invalid GDEF face");
}

void TestTrueTypeGXValidation(const Exports& exports, GuestLibrary* library, const ReadOnlyPage& readOnly) {
    const bool hasGxValid = HasValidatorModule("gxvalid");
    const std::vector<unsigned char> kern = ValidAppleKernTable();
    const std::vector<unsigned char> font = BuildFontWithTables({{"kern", kern}});
    GuestFaceRec* face = nullptr;
    Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &face) == 0 && face,
            "open font with valid Apple kern");

    std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH + 2> tables{};
    tables.fill(reinterpret_cast<const std::uint8_t*>(1));

    Require(exports.gxValidate(nullptr, FT_VALIDATE_GX, tables.data(), FT_VALIDATE_GX_LENGTH) == FT_Err_Invalid_Face_Handle,
            "GX null face returns Invalid_Face_Handle");
    Require(exports.gxValidate(face, FT_VALIDATE_GX, nullptr, FT_VALIDATE_GX_LENGTH) == FT_Err_Invalid_Argument,
            "GX null tables returns Invalid_Argument");
    Require(Faults([&] { exports.gxValidate(face, FT_VALIDATE_kern, static_cast<const std::uint8_t**>(readOnly.Data()), FT_VALIDATE_GX_LENGTH); }),
            "GX unwritable tables faults");
    Require(Faults([&] { exports.gxValidate(reinterpret_cast<GuestFaceRec*>(0x10), FT_VALIDATE_kern, tables.data(), FT_VALIDATE_GX_LENGTH); }),
            "GX unreadable face faults");

    const int zeroLen = exports.gxValidate(face, FT_VALIDATE_kern, tables.data(), 0);
    if (hasGxValid) {
        Require(zeroLen == 0 && tables[0] == reinterpret_cast<const std::uint8_t*>(1), "GX zero tableLength leaves array untouched");
    } else {
        Require(zeroLen == FT_Err_Unimplemented_Feature && tables[0] == reinterpret_cast<const std::uint8_t*>(1),
                "missing system gxvalid zero tableLength returns Unimplemented_Feature");
    }

    const int result = exports.gxValidate(face, FT_VALIDATE_GX, tables.data(), static_cast<std::uint32_t>(tables.size()));
    if (hasGxValid) {
        Require(result == 0, "valid Apple kern validates");
        for (std::size_t index = 0; index < tables.size(); ++index) {
            if (index == FT_VALIDATE_kern_INDEX) {
                Require(tables[index] != nullptr && std::memcmp(tables[index], kern.data(), kern.size()) == 0,
                        "validated kern table bytes match");
            } else {
                Require(tables[index] == nullptr, "absent or extra GX table entries are zeroed");
            }
        }
        exports.gxFree(face, tables[FT_VALIDATE_kern_INDEX]);
    } else {
        Require(result == FT_Err_Unimplemented_Feature, "missing system gxvalid returns Unimplemented_Feature");
        for (const std::uint8_t* entry : tables) {
            Require(entry == reinterpret_cast<const std::uint8_t*>(1), "missing system gxvalid leaves tables untouched");
        }
    }
    exports.gxFree(face, nullptr);
    exports.gxFree(nullptr, nullptr);
    Require(Faults([&] { exports.gxFree(reinterpret_cast<GuestFaceRec*>(0x10), nullptr); }), "FT_TrueTypeGX_Free faults on bad face");
    Require(exports.doneFace(face) == 0, "close valid GX face");

    if (!hasGxValid) return;

    const std::vector<unsigned char> badFont = BuildFontWithTables({{"kern", InvalidAppleKernTable()}});
    GuestFaceRec* badFace = nullptr;
    Require(exports.newMemoryFace(library, badFont.data(), static_cast<std::int64_t>(badFont.size()), 0, &badFace) == 0 && badFace,
            "open font with invalid Apple kern");
    tables.fill(reinterpret_cast<const std::uint8_t*>(1));
    const int badResult = exports.gxValidate(badFace, FT_VALIDATE_kern, tables.data(), FT_VALIDATE_GX_LENGTH);
    Require(badResult != 0 && tables[FT_VALIDATE_kern_INDEX] == nullptr, "invalid Apple kern fails and zeroes table entries");
    Require(exports.doneFace(badFace) == 0, "close invalid GX face");
}

void TestDebugHookExport(const Exports& exports, GuestLibrary* library) {
    exports.setDebugHook(nullptr, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA);
    exports.setDebugHook(library, FT_DEBUG_HOOK_TRUETYPE, nullptr);
    exports.setDebugHook(library, 4, TestDebugHookA);
    exports.setDebugHook(library, 99, TestDebugHookA);

    Require(Faults([&] { exports.setDebugHook(reinterpret_cast<GuestLibrary*>(0x10), FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA); }),
            "unreadable library faults in FT_Set_Debug_Hook");
    alignas(GuestLibrary) std::array<std::uint8_t, sizeof(GuestLibrary)> fakeStorage{};
    std::memcpy(fakeStorage.data(), library, sizeof(fakeStorage));
    auto* fake = reinterpret_cast<GuestLibrary*>(fakeStorage.data());
    Require(Faults([&] { exports.setDebugHook(fake, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA); }),
            "unregistered library faults in FT_Set_Debug_Hook");

    GuestLibrary* secondLibrary = nullptr;
    Require(exports.init(&secondLibrary) == 0 && secondLibrary && secondLibrary != library, "init second library");

    g_debugHookCallsA = 0;
    g_debugHookCallsB = 0;
    g_debugHookExecA = nullptr;
    g_debugHookExecB = nullptr;
    exports.setDebugHook(library, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA);
    exports.setDebugHook(secondLibrary, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookB);
    exports.setDebugHook(library, 1, TestDebugHookA);
    exports.setDebugHook(secondLibrary, 1, TestDebugHookB);

    const std::vector<unsigned char> hintedFont = BuildFontWithTables({}, true);
    GuestFaceRec* faceA = nullptr;
    GuestFaceRec* faceB = nullptr;
    Require(exports.newMemoryFace(library, hintedFont.data(), static_cast<std::int64_t>(hintedFont.size()), 0, &faceA) == 0 && faceA,
            "open hinted font on first library");
    Require(exports.newMemoryFace(secondLibrary, hintedFont.data(), static_cast<std::int64_t>(hintedFont.size()), 0, &faceB) == 0 && faceB,
            "open hinted font on second library");
    Require(exports.setPixelSizes(faceA, 16, 16) == 0, "set pixel sizes on first library");
    Require(exports.setPixelSizes(faceB, 16, 16) == 0, "set pixel sizes on second library");

    Require(exports.loadGlyph(faceA, 1, FT_LOAD_NO_AUTOHINT) == 0, "load hinted glyph on first library");
    Require(g_debugHookCallsA > 0 && g_debugHookCallsB == 0 && g_debugHookExecA != nullptr,
            "first library invokes only its own debug hook");

    const int callsAfterFirst = g_debugHookCallsA;
    Require(exports.loadGlyph(faceB, 1, FT_LOAD_NO_AUTOHINT) == 0, "load hinted glyph on second library");
    Require(g_debugHookCallsA == callsAfterFirst && g_debugHookCallsB > 0 && g_debugHookExecB != nullptr,
            "second library invokes only its own debug hook");
    Require(g_debugHookExecA != g_debugHookExecB, "each library debug hook receives its own TT_ExecContext");

    Require(exports.doneFace(faceA) == 0, "close hinted font on first library");
    Require(exports.doneFace(faceB) == 0, "close hinted font on second library");
    Require(exports.finish(secondLibrary) == 0, "done second library");

    std::atomic<bool> stopRace{false};
    std::thread churner([&] {
        while (!stopRace.load(std::memory_order_relaxed)) {
            GuestLibrary* transient = nullptr;
            Require(exports.init(&transient) == 0 && transient, "init transient library");
            for (std::uint32_t hookIdx = 0; hookIdx < 4; ++hookIdx) {
                exports.setDebugHook(transient, hookIdx, TestDebugHookA);
            }
            Require(exports.finish(transient) == 0, "done transient library");
        }
    });
    for (int iter = 0; iter < 300; ++iter) {
        GuestLibrary* peer = nullptr;
        Require(exports.init(&peer) == 0 && peer, "init peer library");
        exports.setDebugHook(peer, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookB);
        Require(exports.finish(peer) == 0, "done peer library");
    }
    stopRace.store(true, std::memory_order_relaxed);
    churner.join();
}

}

int main(int argc, char** argv) {
    Require(argc == 3, "expected library path and mode");
    const bool patched = std::strcmp(argv[2], "patched") == 0;
    const auto path = ArgumentPath(argv, 1);
#ifdef _WIN32
    HMODULE module = LoadLibraryW(path.c_str());
    Require(module != nullptr, "load library");
    void* handle = module;
#else
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    Require(handle != nullptr, dlerror());
#endif

    Exports exports{};
#ifdef _WIN32
    Resolve(exports.init, handle, patched, "GNsiLzm4SH8", "FT_Init_FreeTypeForward_nid_no_patch");
    Resolve(exports.finish, handle, patched, "dH02CpEEcYk", "FT_Done_FreeTypeForward_nid_no_patch");
    Resolve(exports.newMemoryFace, handle, patched, "40Wa2neSLM0", "FT_New_Memory_FaceForward_nid_no_patch");
    Resolve(exports.doneFace, handle, patched, "OgFczHko0w8", "FT_Done_FaceForward_nid_no_patch");
    Resolve(exports.setPixelSizes, handle, patched, "lJxMIwj81SQ", "FT_Set_Pixel_SizesForward_nid_no_patch");
    Resolve(exports.loadGlyph, handle, patched, "M156RuYoUbU", "FT_Load_GlyphForward_nid_no_patch");
#else
    Resolve(exports.init, handle, patched, "GNsiLzm4SH8", "FT_Init_FreeType_nid_postfix");
    Resolve(exports.finish, handle, patched, "dH02CpEEcYk", "FT_Done_FreeType_nid_postfix");
    Resolve(exports.newMemoryFace, handle, patched, "40Wa2neSLM0", "FT_New_Memory_Face_nid_postfix");
    Resolve(exports.doneFace, handle, patched, "OgFczHko0w8", "FT_Done_Face_nid_postfix");
    Resolve(exports.setPixelSizes, handle, patched, "lJxMIwj81SQ", "FT_Set_Pixel_Sizes_nid_postfix");
    Resolve(exports.loadGlyph, handle, patched, "M156RuYoUbU", "FT_Load_Glyph_nid_postfix");
#endif
    Resolve(exports.otValidate, handle, patched, "g8eLxL9VAhU", "FT_OpenType_Validate_nid_postfix");
    Resolve(exports.otFree, handle, patched, "C-PpdS5zris", "FT_OpenType_Free_nid_postfix");
    Resolve(exports.gxValidate, handle, patched, "4+SScYDT5Pg", "FT_TrueTypeGX_Validate_nid_postfix");
    Resolve(exports.gxFree, handle, patched, "4xG87W9dTSg", "FT_TrueTypeGX_Free_nid_postfix");
    Resolve(exports.setDebugHook, handle, patched, "uK7vGxAQVxM", "FT_Set_Debug_Hook_nid_postfix");

    ReadOnlyPage readOnly;
    GuestLibrary* library = nullptr;
    Require(exports.init(&library) == 0 && library, "init library");

    TestOpenTypeValidation(exports, library, readOnly);
    TestTrueTypeGXValidation(exports, library, readOnly);
    TestDebugHookExport(exports, library);

    Require(exports.finish(library) == 0, "done library");
#ifdef _WIN32
    FreeLibrary(module);
#else
    dlclose(handle);
#endif
    std::puts("libSceFreeTypeOt: OpenType/TrueTypeGX validation and debug hook tests passed");
    return 0;
}
