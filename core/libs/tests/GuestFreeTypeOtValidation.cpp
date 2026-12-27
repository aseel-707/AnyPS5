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
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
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

class TwoPages {
public:
    TwoPages() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize;
        memory = VirtualAlloc(nullptr, pageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
        pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        memory = mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED) memory = nullptr;
#endif
        Require(memory != nullptr, "allocate two writable pages");
    }

    ~TwoPages() {
        if (!memory) return;
        ProtectSecondReadWrite();
#ifdef _WIN32
        VirtualFree(memory, 0, MEM_RELEASE);
#else
        munmap(memory, pageSize * 2);
#endif
    }

    std::uint8_t* FirstPage() const {
        return static_cast<std::uint8_t*>(memory);
    }

    std::uint8_t* SecondPage() const {
        return static_cast<std::uint8_t*>(memory) + pageSize;
    }

    void ProtectSecondReadOnly() const {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(SecondPage(), pageSize, PAGE_READONLY, &oldProtect) != 0, "protect second page read-only");
#else
        Require(mprotect(SecondPage(), pageSize, PROT_READ) == 0, "protect second page read-only");
#endif
    }

    void ProtectSecondReadWrite() const {
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(SecondPage(), pageSize, PAGE_READWRITE, &oldProtect) != 0, "protect second page read-write");
#else
        Require(mprotect(SecondPage(), pageSize, PROT_READ | PROT_WRITE) == 0, "protect second page read-write");
#endif
    }

private:
    void* memory = nullptr;
    std::size_t pageSize = 0;
};

struct TestAllocator {
    FreeType::GuestMemoryRec memory{};
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<int> liveAllocs{0};
    std::atomic<bool> barrierArmed{false};
    int inBarrierAlloc = 0;
    int maxConcurrentBarrierAllocs = 0;
    int reachedInstallBoundary = 0;
    bool rendezvousObserved = false;
    const TwoPages* flipPagesOnNextAlloc = nullptr;
    bool flipped = false;
    decltype(&FT_Done_Face_nid_postfix) doneFaceOnNextAlloc = nullptr;
    GuestFaceRec* faceToDoneOnNextAlloc = nullptr;
    bool doneFaceCalled = false;
};

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
std::atomic<TestAllocator*> g_activeInstallAllocator{nullptr};

void OnValidatorInstallBoundary(const char*) {
    auto* allocator = g_activeInstallAllocator.load(std::memory_order_acquire);
    if (!allocator) return;
    {
        std::lock_guard lock(allocator->mutex);
        ++allocator->reachedInstallBoundary;
    }
    allocator->cv.notify_all();
}
#endif

void* APS5_VABI TestAlloc(FreeType::GuestMemoryRec* memory, std::int64_t size) {
    auto* allocator = static_cast<TestAllocator*>(memory->user);
    if (allocator->barrierArmed.load(std::memory_order_acquire)) {
        std::unique_lock lock(allocator->mutex);
        if (allocator->barrierArmed.load(std::memory_order_relaxed)) {
            ++allocator->inBarrierAlloc;
            allocator->maxConcurrentBarrierAllocs = std::max(allocator->maxConcurrentBarrierAllocs, allocator->inBarrierAlloc);
            if (allocator->inBarrierAlloc >= 2) {
                allocator->rendezvousObserved = true;
                allocator->cv.notify_all();
            } else {
                const bool secondReachedBoundary = allocator->cv.wait_for(
                    lock, std::chrono::seconds(5),
                    [&] { return allocator->reachedInstallBoundary >= 2 || allocator->inBarrierAlloc >= 2; });
                if (secondReachedBoundary && allocator->inBarrierAlloc < 2) {
                    allocator->rendezvousObserved = true;
                    allocator->cv.wait_for(lock, std::chrono::milliseconds(50),
                                           [&] { return allocator->inBarrierAlloc >= 2; });
                }
            }
            allocator->barrierArmed.store(false, std::memory_order_release);
            --allocator->inBarrierAlloc;
        }
    }
    decltype(&FT_Done_Face_nid_postfix) doneFaceCallback = nullptr;
    GuestFaceRec* faceToDone = nullptr;
    {
        std::lock_guard lock(allocator->mutex);
        if (allocator->flipPagesOnNextAlloc && !allocator->flipped) {
            allocator->flipPagesOnNextAlloc->ProtectSecondReadOnly();
            allocator->flipped = true;
        }
        if (allocator->doneFaceOnNextAlloc && allocator->faceToDoneOnNextAlloc && !allocator->doneFaceCalled) {
            doneFaceCallback = allocator->doneFaceOnNextAlloc;
            faceToDone = allocator->faceToDoneOnNextAlloc;
            allocator->doneFaceCalled = true;
        }
    }
    if (doneFaceCallback && faceToDone) {
        Require(doneFaceCallback(faceToDone) == 0, "doneFace inside allocator callback");
    }
    void* block = std::malloc(size > 0 ? static_cast<std::size_t>(size) : std::size_t{1});
    if (block) allocator->liveAllocs.fetch_add(1, std::memory_order_relaxed);
    return block;
}

void APS5_VABI TestFree(FreeType::GuestMemoryRec* memory, void* block) {
    if (!block) return;
    auto* allocator = static_cast<TestAllocator*>(memory->user);
    allocator->liveAllocs.fetch_sub(1, std::memory_order_relaxed);
    std::free(block);
}

void* APS5_VABI TestRealloc(FreeType::GuestMemoryRec* memory, std::int64_t curSize, std::int64_t newSize, void* block) {
    (void)curSize;
    if (!block) return TestAlloc(memory, newSize);
    if (newSize == 0) {
        TestFree(memory, block);
        return nullptr;
    }
    return std::realloc(block, static_cast<std::size_t>(newSize));
}

void InitTestAllocator(TestAllocator& allocator) {
    allocator.memory.user = &allocator;
    allocator.memory.alloc = TestAlloc;
    allocator.memory.free = TestFree;
    allocator.memory.realloc = TestRealloc;
}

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

bool HasTrueTypeInterpreter() {
#if defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    FT_Library probe = nullptr;
    Require(FT_Init_FreeType(&probe) == 0 && probe, "init interpreter probe library");
    FT_UInt version = 0;
    const bool present = FT_Property_Get(probe, "truetype", "interpreter-version", &version) == FT_Err_Ok;
    Require(FT_Done_FreeType(probe) == 0, "done interpreter probe library");
    return present;
#else
    return true;
#endif
}

struct Exports {
    decltype(&FT_Init_FreeType_nid_postfix) init = nullptr;
    decltype(&FT_Done_FreeType_nid_postfix) finish = nullptr;
    decltype(&FT_New_Library_nid_postfix) newLibrary = nullptr;
    decltype(&FT_Add_Default_Modules_nid_postfix) addDefaultModules = nullptr;
    decltype(&FT_Get_Module_nid_postfix) getModule = nullptr;
    decltype(&FT_New_Memory_Face_nid_postfix) newMemoryFace = nullptr;
    decltype(&FT_Done_Face_nid_postfix) doneFace = nullptr;
    decltype(&FT_Set_Pixel_Sizes_nid_postfix) setPixelSizes = nullptr;
    decltype(&FT_Load_Glyph_nid_postfix) loadGlyph = nullptr;
    decltype(&FT_OpenType_Validate_nid_postfix) otValidate = nullptr;
    decltype(&FT_OpenType_Free_nid_postfix) otFree = nullptr;
    decltype(&FT_TrueTypeGX_Validate_nid_postfix) gxValidate = nullptr;
    decltype(&FT_TrueTypeGX_Free_nid_postfix) gxFree = nullptr;
    decltype(&FT_Set_Debug_Hook_nid_postfix) setDebugHook = nullptr;
    decltype(&FreeTypeIsRegisteredLibraryWithHost_nid_no_patch) isRegisteredWithHost = nullptr;
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    void (*setValidatorInstallProbe)(void (*)(const char*)) = nullptr;
#endif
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

    const bool hasInterpreter = HasTrueTypeInterpreter();
    Require(exports.loadGlyph(faceA, 1, FT_LOAD_NO_AUTOHINT) == 0, "load hinted glyph on first library");
    if (hasInterpreter) {
        Require(g_debugHookCallsA > 0 && g_debugHookCallsB == 0 && g_debugHookExecA != nullptr,
                "first library invokes only its own debug hook");
    }

    const int callsAfterFirst = g_debugHookCallsA;
    Require(exports.loadGlyph(faceB, 1, FT_LOAD_NO_AUTOHINT) == 0, "load hinted glyph on second library");
    if (hasInterpreter) {
        Require(g_debugHookCallsA == callsAfterFirst && g_debugHookCallsB > 0 && g_debugHookExecB != nullptr,
                "second library invokes only its own debug hook");
        Require(g_debugHookExecA != g_debugHookExecB, "each library debug hook receives its own TT_ExecContext");
    }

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

struct TeardownHookState {
    const Exports* exports = nullptr;
    GuestLibrary* closingLibrary = nullptr;
    FT_Library closingHost = nullptr;
    GuestFaceRec* face1 = nullptr;
    GuestFaceRec* face2 = nullptr;
    const std::vector<unsigned char>* hintedFont = nullptr;
    bool hasInterpreter = false;
    bool finalizerRan = false;
};

void APS5_VABI OnTeardownFaceFinalize(void* object) {
    auto* finalizedFace = static_cast<GuestFaceRec*>(object);
    auto* state = static_cast<TeardownHookState*>(finalizedFace->generic.data);
    if (!state || state->finalizerRan) return;
    state->finalizerRan = true;

    const Exports& exports = *state->exports;
    GuestFaceRec* liveFace = (finalizedFace == state->face1) ? state->face2 : state->face1;
    Require(liveFace != nullptr && liveFace != finalizedFace, "other face is still live during teardown");

    Require(Faults([&] { exports.setDebugHook(state->closingLibrary, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookB); }),
            "FT_Set_Debug_Hook faults on closing library during teardown");
    if (exports.isRegisteredWithHost) {
        Require(exports.isRegisteredWithHost(state->closingLibrary, state->closingHost),
                "closing library stays reserved in host registry until FT_Done_FreeType returns");
    }

    GuestLibrary* secondLibrary = nullptr;
    Require(exports.init(&secondLibrary) == 0 && secondLibrary && secondLibrary != state->closingLibrary,
            "init second library inside face finalizer");
    for (std::uint32_t hookIdx = 0; hookIdx < 4; ++hookIdx) {
        exports.setDebugHook(secondLibrary, hookIdx, TestDebugHookB);
    }

    g_debugHookCallsA = 0;
    g_debugHookCallsB = 0;
    g_debugHookExecA = nullptr;
    g_debugHookExecB = nullptr;
    Require(exports.loadGlyph(liveFace, 1, FT_LOAD_NO_AUTOHINT) == 0,
            "load hinted glyph on still-live face of closing library");
    if (state->hasInterpreter) {
        Require(g_debugHookCallsA > 0 && g_debugHookCallsB == 0 && g_debugHookExecA != nullptr,
                "still-live face of closing library keeps its own debug hook trampoline");
    }

    GuestFaceRec* secondFace = nullptr;
    Require(exports.newMemoryFace(secondLibrary, state->hintedFont->data(),
                                  static_cast<std::int64_t>(state->hintedFont->size()), 0, &secondFace) == 0 &&
                secondFace,
            "open hinted face on second library inside finalizer");
    Require(exports.setPixelSizes(secondFace, 16, 16) == 0, "set pixel sizes on second library inside finalizer");
    const int callsAAfterLive = g_debugHookCallsA;
    Require(exports.loadGlyph(secondFace, 1, FT_LOAD_NO_AUTOHINT) == 0,
            "load hinted glyph on second library inside finalizer");
    if (state->hasInterpreter) {
        Require(g_debugHookCallsA == callsAAfterLive && g_debugHookCallsB > 0 && g_debugHookExecB != nullptr &&
                    g_debugHookExecB != g_debugHookExecA,
                "second library registered inside finalizer invokes only its own debug hook");
    }

    Require(exports.doneFace(secondFace) == 0, "close second library face inside finalizer");
    Require(exports.finish(secondLibrary) == 0, "done second library inside finalizer");
}

void TestDebugHookTeardownDraining(const Exports& exports) {
    GuestLibrary* closingLibrary = nullptr;
    Require(exports.init(&closingLibrary) == 0 && closingLibrary, "init library for teardown draining test");
    const FT_Library closingHost = closingLibrary->host;
    exports.setDebugHook(closingLibrary, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA);

    const std::vector<unsigned char> hintedFont = BuildFontWithTables({}, true);
    GuestFaceRec* face1 = nullptr;
    GuestFaceRec* face2 = nullptr;
    Require(exports.newMemoryFace(closingLibrary, hintedFont.data(), static_cast<std::int64_t>(hintedFont.size()), 0, &face1) == 0 &&
                face1,
            "open first face for teardown draining test");
    Require(exports.newMemoryFace(closingLibrary, hintedFont.data(), static_cast<std::int64_t>(hintedFont.size()), 0, &face2) == 0 &&
                face2,
            "open second face for teardown draining test");
    Require(exports.setPixelSizes(face1, 16, 16) == 0, "set pixel sizes on face1");
    Require(exports.setPixelSizes(face2, 16, 16) == 0, "set pixel sizes on face2");

    const bool hasInterpreter = HasTrueTypeInterpreter();
    g_debugHookCallsA = 0;
    g_debugHookCallsB = 0;
    Require(exports.loadGlyph(face1, 1, FT_LOAD_NO_AUTOHINT) == 0, "warm up face1");
    Require(exports.loadGlyph(face2, 1, FT_LOAD_NO_AUTOHINT) == 0, "warm up face2");
    if (hasInterpreter) {
        Require(g_debugHookCallsA > 0 && g_debugHookCallsB == 0, "closing library invokes hook A before teardown");
    }

    TeardownHookState state{};
    state.exports = &exports;
    state.closingLibrary = closingLibrary;
    state.closingHost = closingHost;
    state.face1 = face1;
    state.face2 = face2;
    state.hintedFont = &hintedFont;
    state.hasInterpreter = hasInterpreter;
    face1->generic.data = &state;
    face1->generic.finalizer = OnTeardownFaceFinalize;
    face2->generic.data = &state;
    face2->generic.finalizer = OnTeardownFaceFinalize;

    Require(exports.finish(closingLibrary) == 0, "done closing library with face finalizer");
    Require(state.finalizerRan, "face finalizer ran during FT_Done_FreeType");
    if (exports.isRegisteredWithHost) {
        Require(!exports.isRegisteredWithHost(closingLibrary, closingHost),
                "closing library is released from host registry after FT_Done_FreeType returns");
    }
    Require(Faults([&] { exports.setDebugHook(closingLibrary, FT_DEBUG_HOOK_TRUETYPE, TestDebugHookA); }),
            "destroyed library faults in FT_Set_Debug_Hook after teardown");
}

void TestOutputRetractionOnMidPublicationFault(const Exports& exports) {
    const bool hasOtValid = HasValidatorModule("otvalid");
    const bool hasGxValid = HasValidatorModule("gxvalid");
    if (!hasOtValid && !hasGxValid) return;

    TestAllocator allocator;
    InitTestAllocator(allocator);
    GuestLibrary* customLibrary = nullptr;
    Require(exports.newLibrary(&allocator.memory, &customLibrary) == 0 && customLibrary,
            "create custom allocator library for output retraction test");
    exports.addDefaultModules(customLibrary);

    TwoPages pages;

    if (hasOtValid) {
        const std::vector<unsigned char> gdef = ValidGdefTable();
        const std::vector<unsigned char> font = BuildFontWithTables({{"GDEF", gdef}});
        GuestFaceRec* face = nullptr;
        Require(exports.newMemoryFace(customLibrary, font.data(), static_cast<std::int64_t>(font.size()), 0, &face) == 0 && face,
                "open font for OpenType output retraction test");

        const std::uint8_t* warmBase = nullptr;
        const std::uint8_t* warmGdef = nullptr;
        const std::uint8_t* warmGpos = nullptr;
        const std::uint8_t* warmGsub = nullptr;
        const std::uint8_t* warmJstf = nullptr;
        Require(exports.otValidate(face, FT_VALIDATE_OT, &warmBase, &warmGdef, &warmGpos, &warmGsub, &warmJstf) == 0 && warmGdef,
                "warm up OpenType validator module");
        exports.otFree(face, warmGdef);

        auto* baseOut = reinterpret_cast<const std::uint8_t**>(pages.FirstPage());
        auto* gdefOut = reinterpret_cast<const std::uint8_t**>(pages.FirstPage() + sizeof(const std::uint8_t*));
        auto* gsubOut = reinterpret_cast<const std::uint8_t**>(pages.FirstPage() + 2 * sizeof(const std::uint8_t*));
        auto* jstfOut = reinterpret_cast<const std::uint8_t**>(pages.FirstPage() + 3 * sizeof(const std::uint8_t*));
        auto* gposOut = reinterpret_cast<const std::uint8_t**>(pages.SecondPage());
        *baseOut = reinterpret_cast<const std::uint8_t*>(0x1111);
        *gdefOut = reinterpret_cast<const std::uint8_t*>(0x2222);
        *gposOut = reinterpret_cast<const std::uint8_t*>(0x3333);
        *gsubOut = reinterpret_cast<const std::uint8_t*>(0x4444);
        *jstfOut = reinterpret_cast<const std::uint8_t*>(0x5555);

        const int liveBefore = allocator.liveAllocs.load(std::memory_order_relaxed);
        {
            std::lock_guard lock(allocator.mutex);
            allocator.flipPagesOnNextAlloc = &pages;
            allocator.flipped = false;
        }
        Require(Faults([&] { exports.otValidate(face, FT_VALIDATE_OT, baseOut, gdefOut, gposOut, gsubOut, jstfOut); }),
                "OpenType validate faults when later output page becomes read-only");
        {
            std::lock_guard lock(allocator.mutex);
            allocator.flipPagesOnNextAlloc = nullptr;
        }
        pages.ProtectSecondReadWrite();
        Require(*baseOut == reinterpret_cast<const std::uint8_t*>(0x1111) &&
                    *gdefOut == reinterpret_cast<const std::uint8_t*>(0x2222),
                "OpenType validate leaves output pointers untouched when post-validation preflight faults");
        Require(allocator.liveAllocs.load(std::memory_order_relaxed) == liveBefore,
                "OpenType validate frees all allocated tables on post-validation preflight fault");
        Require(exports.doneFace(face) == 0, "close OpenType output retraction face");
    }

    if (hasGxValid) {
        static_assert(FT_VALIDATE_kern_INDEX < 8 && FT_VALIDATE_GX_LENGTH > 8);
        const std::vector<unsigned char> kern = ValidAppleKernTable();
        const std::vector<unsigned char> font = BuildFontWithTables({{"kern", kern}});
        GuestFaceRec* face = nullptr;
        Require(exports.newMemoryFace(customLibrary, font.data(), static_cast<std::int64_t>(font.size()), 0, &face) == 0 && face,
                "open font for GX output retraction test");

        std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH> warmTables{};
        Require(exports.gxValidate(face, FT_VALIDATE_GX, warmTables.data(), FT_VALIDATE_GX_LENGTH) == 0 &&
                    warmTables[FT_VALIDATE_kern_INDEX],
                "warm up GX validator module");
        exports.gxFree(face, warmTables[FT_VALIDATE_kern_INDEX]);

        auto* tables = reinterpret_cast<const std::uint8_t**>(pages.SecondPage() - 8 * sizeof(const std::uint8_t*));
        for (std::uint32_t i = 0; i < FT_VALIDATE_GX_LENGTH; ++i) {
            tables[i] = reinterpret_cast<const std::uint8_t*>(0x7777);
        }

        const int liveBefore = allocator.liveAllocs.load(std::memory_order_relaxed);
        {
            std::lock_guard lock(allocator.mutex);
            allocator.flipPagesOnNextAlloc = &pages;
            allocator.flipped = false;
        }
        Require(Faults([&] { exports.gxValidate(face, FT_VALIDATE_GX, tables, FT_VALIDATE_GX_LENGTH); }),
                "GX validate faults when trailing output page becomes read-only");
        {
            std::lock_guard lock(allocator.mutex);
            allocator.flipPagesOnNextAlloc = nullptr;
        }
        pages.ProtectSecondReadWrite();
        for (std::uint32_t i = 0; i < 8; ++i) {
            Require(tables[i] == nullptr, "GX validate retracts earlier published pointers on mid-publication fault");
        }
        Require(allocator.liveAllocs.load(std::memory_order_relaxed) == liveBefore,
                "GX validate frees all allocated tables on mid-publication fault");
        Require(exports.doneFace(face) == 0, "close GX output retraction face");
    }
}

void TestValidatedTableProvenanceAndOverlap(const Exports& exports, GuestLibrary* library) {
    const bool hasOtValid = HasValidatorModule("otvalid");
    const bool hasGxValid = HasValidatorModule("gxvalid");
    const std::vector<unsigned char> gdef = ValidGdefTable();
    const std::vector<unsigned char> kern = ValidAppleKernTable();
    const std::vector<unsigned char> font = BuildFontWithTables({{"GDEF", gdef}, {"kern", kern}});

    GuestFaceRec* faceA = nullptr;
    GuestFaceRec* faceB = nullptr;
    Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &faceA) == 0 && faceA,
            "open faceA for provenance test");
    Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &faceB) == 0 && faceB,
            "open faceB for provenance test");

    const std::uint8_t* slotA = nullptr;
    const std::uint8_t* slotB = nullptr;
    const std::uint8_t* slotC = nullptr;
    const std::uint8_t* slotD = nullptr;
    Require(exports.otValidate(faceA, FT_VALIDATE_OT, &slotA, &slotA, &slotB, &slotC, &slotD) == FT_Err_Invalid_Argument,
            "overlapping OpenType output slots return Invalid_Argument");

    const std::array<std::uint8_t, 16> bogusBytes{};
    Require(Faults([&] { exports.otFree(faceA, bogusBytes.data()); }),
            "FT_OpenType_Free faults on unowned pointer");
    Require(Faults([&] { exports.gxFree(faceA, bogusBytes.data()); }),
            "FT_TrueTypeGX_Free faults on unowned pointer");

    const std::uint8_t* otTable = nullptr;
    if (hasOtValid) {
        const std::uint8_t* base = nullptr;
        const std::uint8_t* gpos = nullptr;
        const std::uint8_t* gsub = nullptr;
        const std::uint8_t* jstf = nullptr;
        Require(exports.otValidate(faceA, FT_VALIDATE_OT, &base, &otTable, &gpos, &gsub, &jstf) == 0 && otTable != nullptr,
                "validate OpenType GDEF for provenance test");
        Require(Faults([&] { exports.otFree(faceB, otTable); }),
                "FT_OpenType_Free faults on wrong face");
        Require(Faults([&] { exports.gxFree(faceA, otTable); }),
                "FT_TrueTypeGX_Free faults on OpenType table");
    }

    const std::uint8_t* gxTable = nullptr;
    if (hasGxValid) {
        std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH> tables{};
        Require(exports.gxValidate(faceA, FT_VALIDATE_GX, tables.data(), FT_VALIDATE_GX_LENGTH) == 0 &&
                    tables[FT_VALIDATE_kern_INDEX] != nullptr,
                "validate GX kern for provenance test");
        gxTable = tables[FT_VALIDATE_kern_INDEX];
        Require(Faults([&] { exports.gxFree(faceB, gxTable); }),
                "FT_TrueTypeGX_Free faults on wrong face");
        Require(Faults([&] { exports.otFree(faceA, gxTable); }),
                "FT_OpenType_Free faults on GX table");
    }

    if (otTable) {
        exports.otFree(faceA, otTable);
        Require(Faults([&] { exports.otFree(faceA, otTable); }),
                "FT_OpenType_Free faults on double free");
    }
    if (gxTable) {
        exports.gxFree(faceA, gxTable);
        Require(Faults([&] { exports.gxFree(faceA, gxTable); }),
                "FT_TrueTypeGX_Free faults on double free");
    }

    Require(exports.doneFace(faceA) == 0, "close faceA for provenance test");
    Require(exports.doneFace(faceB) == 0, "close faceB for provenance test");
}

void TestConcurrentFaceLifecycleAndPinning(const Exports& exports, GuestLibrary* library) {
    const bool hasOtValid = HasValidatorModule("otvalid");
    const bool hasGxValid = HasValidatorModule("gxvalid");
    if (!hasOtValid && !hasGxValid) return;

    const std::vector<unsigned char> gdef = ValidGdefTable();
    const std::vector<unsigned char> kern = ValidAppleKernTable();
    const std::vector<unsigned char> font = BuildFontWithTables({{"GDEF", gdef}, {"kern", kern}});

    GuestFaceRec* stableFace = nullptr;
    Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &stableFace) == 0 && stableFace,
            "open stableFace for concurrent face lifecycle test");

    std::atomic<bool> stop{false};
    std::thread faceChurner([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            GuestFaceRec* transient = nullptr;
            Require(exports.newMemoryFace(library, font.data(), static_cast<std::int64_t>(font.size()), 0, &transient) == 0 && transient,
                    "open transient face during concurrent validation");
            Require(exports.doneFace(transient) == 0, "close transient face during concurrent validation");
        }
    });
    std::thread moduleReader([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            (void)exports.getModule(library, "otvalid");
            (void)exports.getModule(library, "gxvalid");
        }
    });

    for (int iter = 0; iter < 200; ++iter) {
        if (hasOtValid) {
            const std::uint8_t* base = nullptr;
            const std::uint8_t* gdefOut = nullptr;
            const std::uint8_t* gpos = nullptr;
            const std::uint8_t* gsub = nullptr;
            const std::uint8_t* jstf = nullptr;
            Require(exports.otValidate(stableFace, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, &jstf) == 0 && gdefOut,
                    "validate OpenType concurrently with face churn");
            exports.otFree(stableFace, gdefOut);
        }
        if (hasGxValid) {
            std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH> tables{};
            Require(exports.gxValidate(stableFace, FT_VALIDATE_GX, tables.data(), FT_VALIDATE_GX_LENGTH) == 0 &&
                        tables[FT_VALIDATE_kern_INDEX],
                    "validate GX concurrently with face churn");
            exports.gxFree(stableFace, tables[FT_VALIDATE_kern_INDEX]);
        }
    }

    stop.store(true, std::memory_order_relaxed);
    faceChurner.join();
    moduleReader.join();
    Require(exports.doneFace(stableFace) == 0, "close stableFace");

    if (hasOtValid) {
        TestAllocator allocator;
        InitTestAllocator(allocator);
        GuestLibrary* customLibrary = nullptr;
        Require(exports.newLibrary(&allocator.memory, &customLibrary) == 0 && customLibrary,
                "create custom allocator library for face pinning test");
        exports.addDefaultModules(customLibrary);

        const std::vector<unsigned char> warmFont = BuildFontWithTables({{"GDEF", gdef}});
        GuestFaceRec* warmFace = nullptr;
        Require(exports.newMemoryFace(customLibrary, warmFont.data(), static_cast<std::int64_t>(warmFont.size()), 0, &warmFace) == 0 && warmFace,
                "open warmFace for face pinning test");
        const std::uint8_t* base = nullptr;
        const std::uint8_t* gdefOut = nullptr;
        const std::uint8_t* gpos = nullptr;
        const std::uint8_t* gsub = nullptr;
        const std::uint8_t* jstf = nullptr;
        Require(exports.otValidate(warmFace, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, &jstf) == 0 && gdefOut,
                "warm up validator for face pinning test");
        exports.otFree(warmFace, gdefOut);
        Require(exports.doneFace(warmFace) == 0, "close warmFace");

        const std::vector<unsigned char> badFont = BuildFontWithTables({{"GDEF", InvalidGdefTable()}});
        const int liveBeforeFace = allocator.liveAllocs.load(std::memory_order_relaxed);
        GuestFaceRec* pinnedFace = nullptr;
        Require(exports.newMemoryFace(customLibrary, badFont.data(), static_cast<std::int64_t>(badFont.size()), 0, &pinnedFace) == 0 && pinnedFace,
                "open pinnedFace for face pinning test");
        {
            std::lock_guard lock(allocator.mutex);
            allocator.doneFaceOnNextAlloc = exports.doneFace;
            allocator.faceToDoneOnNextAlloc = pinnedFace;
            allocator.doneFaceCalled = false;
        }
        const int badResult = exports.otValidate(pinnedFace, FT_VALIDATE_GDEF, &base, &gdefOut, &gpos, &gsub, &jstf);
        {
            std::lock_guard lock(allocator.mutex);
            allocator.doneFaceOnNextAlloc = nullptr;
            allocator.faceToDoneOnNextAlloc = nullptr;
        }
        Require(allocator.doneFaceCalled, "allocator callback invoked FT_Done_Face during validation");
        Require(badResult != 0, "invalid GDEF still returns validation error while face is pinned");
        Require(allocator.liveAllocs.load(std::memory_order_relaxed) == liveBeforeFace,
                "pinned face is finalized cleanly upon unpin with zero leaked allocations");
        Require(Faults([&] { exports.otValidate(pinnedFace, FT_VALIDATE_GDEF, &base, &gdefOut, &gpos, &gsub, &jstf); }),
                "finalized face faults on subsequent validation");
    }
}

#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
class InstallProbeScope {
public:
    InstallProbeScope(void (*setter)(void (*)(const char*)), TestAllocator& allocator) : setter(setter) {
        g_activeInstallAllocator.store(&allocator, std::memory_order_release);
        setter(OnValidatorInstallBoundary);
    }

    ~InstallProbeScope() {
        setter(nullptr);
        g_activeInstallAllocator.store(nullptr, std::memory_order_release);
    }

private:
    void (*setter)(void (*)(const char*)) = nullptr;
};

void TestConcurrentValidatorModuleInstall(const Exports& exports) {
    const std::vector<unsigned char> gdef = ValidGdefTable();
    const std::vector<unsigned char> kern = ValidAppleKernTable();
    const std::vector<unsigned char> otFont = BuildFontWithTables({{"GDEF", gdef}});
    const std::vector<unsigned char> gxFont = BuildFontWithTables({{"kern", kern}});

    {
        TestAllocator allocator;
        InitTestAllocator(allocator);
        GuestLibrary* sharedLibrary = nullptr;
        Require(exports.newLibrary(&allocator.memory, &sharedLibrary) == 0 && sharedLibrary,
                "create shared library for concurrent otvalid install test");
        exports.addDefaultModules(sharedLibrary);

        GuestFaceRec* faceA = nullptr;
        GuestFaceRec* faceB = nullptr;
        Require(exports.newMemoryFace(sharedLibrary, otFont.data(), static_cast<std::int64_t>(otFont.size()), 0, &faceA) == 0 && faceA,
                "open faceA for concurrent otvalid install test");
        Require(exports.newMemoryFace(sharedLibrary, otFont.data(), static_cast<std::int64_t>(otFont.size()), 0, &faceB) == 0 && faceB,
                "open faceB for concurrent otvalid install test");

        const InstallProbeScope probeScope(exports.setValidatorInstallProbe, allocator);
        allocator.barrierArmed.store(true, std::memory_order_release);
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        int resultA = -1;
        int resultB = -1;
        const std::uint8_t* gdefA = nullptr;
        const std::uint8_t* gdefB = nullptr;

        std::thread workerA([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            const std::uint8_t* base = nullptr;
            const std::uint8_t* gpos = nullptr;
            const std::uint8_t* gsub = nullptr;
            const std::uint8_t* jstf = nullptr;
            resultA = exports.otValidate(faceA, FT_VALIDATE_OT, &base, &gdefA, &gpos, &gsub, &jstf);
        });
        std::thread workerB([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            const std::uint8_t* base = nullptr;
            const std::uint8_t* gpos = nullptr;
            const std::uint8_t* gsub = nullptr;
            const std::uint8_t* jstf = nullptr;
            resultB = exports.otValidate(faceB, FT_VALIDATE_OT, &base, &gdefB, &gpos, &gsub, &jstf);
        });

        while (ready.load(std::memory_order_acquire) < 2) {}
        go.store(true, std::memory_order_release);
        workerA.join();
        workerB.join();

        Require(allocator.rendezvousObserved,
                "second worker must reach otvalid install boundary while first FT_Add_Module is in progress");
        Require(allocator.maxConcurrentBarrierAllocs == 1,
                "concurrent first-use otvalid installs must serialize FT_Add_Module");
        Require(resultA == 0 && gdefA != nullptr && std::memcmp(gdefA, gdef.data(), gdef.size()) == 0,
                "workerA validated GDEF after serialized install");
        Require(resultB == 0 && gdefB != nullptr && std::memcmp(gdefB, gdef.data(), gdef.size()) == 0,
                "workerB validated GDEF after serialized install");
        exports.otFree(faceA, gdefA);
        exports.otFree(faceB, gdefB);
        Require(exports.doneFace(faceA) == 0, "close faceA");
        Require(exports.doneFace(faceB) == 0, "close faceB");
    }

    {
        TestAllocator allocator;
        InitTestAllocator(allocator);
        GuestLibrary* sharedLibrary = nullptr;
        Require(exports.newLibrary(&allocator.memory, &sharedLibrary) == 0 && sharedLibrary,
                "create shared library for concurrent otvalid/gxvalid install test");
        exports.addDefaultModules(sharedLibrary);

        GuestFaceRec* otFace = nullptr;
        GuestFaceRec* gxFace = nullptr;
        Require(exports.newMemoryFace(sharedLibrary, otFont.data(), static_cast<std::int64_t>(otFont.size()), 0, &otFace) == 0 && otFace,
                "open otFace for concurrent otvalid/gxvalid install test");
        Require(exports.newMemoryFace(sharedLibrary, gxFont.data(), static_cast<std::int64_t>(gxFont.size()), 0, &gxFace) == 0 && gxFace,
                "open gxFace for concurrent otvalid/gxvalid install test");

        const InstallProbeScope probeScope(exports.setValidatorInstallProbe, allocator);
        allocator.barrierArmed.store(true, std::memory_order_release);
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        int otResult = -1;
        int gxResult = -1;
        const std::uint8_t* gdefOut = nullptr;
        std::array<const std::uint8_t*, FT_VALIDATE_GX_LENGTH> gxTables{};

        std::thread otWorker([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            const std::uint8_t* base = nullptr;
            const std::uint8_t* gpos = nullptr;
            const std::uint8_t* gsub = nullptr;
            const std::uint8_t* jstf = nullptr;
            otResult = exports.otValidate(otFace, FT_VALIDATE_OT, &base, &gdefOut, &gpos, &gsub, &jstf);
        });
        std::thread gxWorker([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!go.load(std::memory_order_acquire)) {}
            gxResult = exports.gxValidate(gxFace, FT_VALIDATE_GX, gxTables.data(), FT_VALIDATE_GX_LENGTH);
        });

        while (ready.load(std::memory_order_acquire) < 2) {}
        go.store(true, std::memory_order_release);
        otWorker.join();
        gxWorker.join();

        Require(allocator.rendezvousObserved,
                "second worker must reach otvalid/gxvalid install boundary while first FT_Add_Module is in progress");
        Require(allocator.maxConcurrentBarrierAllocs == 1,
                "concurrent first-use otvalid and gxvalid installs must serialize FT_Add_Module");
        Require(otResult == 0 && gdefOut != nullptr && std::memcmp(gdefOut, gdef.data(), gdef.size()) == 0,
                "otWorker validated GDEF after serialized install");
        Require(gxResult == 0 && gxTables[FT_VALIDATE_kern_INDEX] != nullptr &&
                    std::memcmp(gxTables[FT_VALIDATE_kern_INDEX], kern.data(), kern.size()) == 0,
                "gxWorker validated kern after serialized install");
        exports.otFree(otFace, gdefOut);
        exports.gxFree(gxFace, gxTables[FT_VALIDATE_kern_INDEX]);
        Require(exports.doneFace(otFace) == 0, "close otFace");
        Require(exports.doneFace(gxFace) == 0, "close gxFace");
    }
}
#endif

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
    Resolve(exports.init, handle, patched, "GNsiLzm4SH8", "sceFreeTypeOtInitFreeType_nid_no_patch");
    Resolve(exports.finish, handle, patched, "dH02CpEEcYk", "FT_Done_FreeTypeForward_nid_no_patch");
    Resolve(exports.addDefaultModules, handle, patched, "pSgOzwkzx4Y", "sceFreeTypeOtAddDefaultModules_nid_no_patch");
    Resolve(exports.getModule, handle, patched, "swrIPzOxcmM", "FT_Get_ModuleForward_nid_no_patch");
    Resolve(exports.newMemoryFace, handle, patched, "40Wa2neSLM0", "sceFreeTypeOtNewMemoryFace_nid_no_patch");
    Resolve(exports.doneFace, handle, patched, "OgFczHko0w8", "FT_Done_FaceForward_nid_no_patch");
    Resolve(exports.setPixelSizes, handle, patched, "lJxMIwj81SQ", "sceFreeTypeOtSetPixelSizes_nid_no_patch");
    Resolve(exports.loadGlyph, handle, patched, "M156RuYoUbU", "sceFreeTypeOtLoadGlyph_nid_no_patch");
#else
    Resolve(exports.init, handle, patched, "GNsiLzm4SH8", "FT_Init_FreeType_nid_postfix");
    Resolve(exports.finish, handle, patched, "dH02CpEEcYk", "FT_Done_FreeType_nid_postfix");
    Resolve(exports.addDefaultModules, handle, patched, "pSgOzwkzx4Y", "FT_Add_Default_Modules_nid_postfix");
    Resolve(exports.getModule, handle, patched, "swrIPzOxcmM", "FT_Get_Module_nid_postfix");
    Resolve(exports.newMemoryFace, handle, patched, "40Wa2neSLM0", "FT_New_Memory_Face_nid_postfix");
    Resolve(exports.doneFace, handle, patched, "OgFczHko0w8", "FT_Done_Face_nid_postfix");
    Resolve(exports.setPixelSizes, handle, patched, "lJxMIwj81SQ", "FT_Set_Pixel_Sizes_nid_postfix");
    Resolve(exports.loadGlyph, handle, patched, "M156RuYoUbU", "FT_Load_Glyph_nid_postfix");
#endif
    Resolve(exports.newLibrary, handle, patched, "yrtsLmTfa48", "FT_New_Library_nid_postfix");
    Resolve(exports.otValidate, handle, patched, "g8eLxL9VAhU", "FT_OpenType_Validate_nid_postfix");
    Resolve(exports.otFree, handle, patched, "C-PpdS5zris", "FT_OpenType_Free_nid_postfix");
    Resolve(exports.gxValidate, handle, patched, "4+SScYDT5Pg", "FT_TrueTypeGX_Validate_nid_postfix");
    Resolve(exports.gxFree, handle, patched, "4xG87W9dTSg", "FT_TrueTypeGX_Free_nid_postfix");
    Resolve(exports.setDebugHook, handle, patched, "uK7vGxAQVxM", "FT_Set_Debug_Hook_nid_postfix");
#ifndef _WIN32
    exports.isRegisteredWithHost = reinterpret_cast<decltype(&FreeTypeIsRegisteredLibraryWithHost_nid_no_patch)>(
        dlsym(handle, "FreeTypeIsRegisteredLibraryWithHost_nid_no_patch"));
#endif
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    Resolve(exports.setValidatorInstallProbe, handle, patched, "FreeTypeOtSetValidatorInstallProbe_nid_no_patch",
            "FreeTypeOtSetValidatorInstallProbe_nid_no_patch");
#endif

    ReadOnlyPage readOnly;
    GuestLibrary* library = nullptr;
    Require(exports.init(&library) == 0 && library, "init library");

    TestOpenTypeValidation(exports, library, readOnly);
    TestTrueTypeGXValidation(exports, library, readOnly);
    TestDebugHookExport(exports, library);
    TestDebugHookTeardownDraining(exports);
    TestValidatedTableProvenanceAndOverlap(exports, library);
    TestConcurrentFaceLifecycleAndPinning(exports, library);
    TestOutputRetractionOnMidPublicationFault(exports);
#if !defined(ANYPS5_FREETYPEOT_SYSTEM_DEPS)
    TestConcurrentValidatorModuleInstall(exports);
#endif

    Require(exports.finish(library) == 0, "done library");
#ifdef _WIN32
    FreeLibrary(module);
#else
    dlclose(handle);
#endif
    std::puts("libSceFreeTypeOt: OpenType/TrueTypeGX validation and debug hook tests passed");
    return 0;
}
