#include "prx/libSceIcu/libSceIcu.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr std::uint32_t UtextMagic = 0x345ad82cu;
constexpr std::int32_t UtextStructSize = 144;
constexpr std::int32_t UtextHeapAllocated = 1;
constexpr std::int32_t UtextExtraHeapAllocated = 2;
constexpr std::int32_t UtextOpen = 4;

constexpr std::int32_t ProviderWritable = 1 << 3;
constexpr std::int32_t ProviderHasMetaData = 1 << 4;

constexpr std::int32_t UZeroError = 0;
constexpr std::int32_t UIllegalArgumentError = 1;
constexpr std::int32_t UMemoryAllocationError = 7;
constexpr std::int32_t UIndexOutOfBoundsError = 8;
constexpr std::int32_t UBufferOverflowError = 15;
constexpr std::int32_t UInvalidStateError = 27;
constexpr std::int32_t UNoWritePermission = 30;
constexpr std::int32_t UStringNotTerminatedWarning = -124;
constexpr std::int32_t USentinel = -1;

constexpr std::int16_t UsIsBogus = 1;
constexpr std::int16_t UsUsingStackBuffer = 2;
constexpr std::int16_t UsLengthShift = 5;
constexpr std::int16_t UsLongLengthFlag = static_cast<std::int16_t>(0x8000);

struct GuestUTextView {
    std::uint32_t magic;
    std::int32_t flags;
    std::int32_t providerProperties;
    std::int32_t sizeOfStruct;
    std::int64_t chunkNativeLimit;
    std::int32_t extraSize;
    std::int32_t nativeIndexingLimit;
    std::int64_t chunkNativeStart;
    std::int32_t chunkOffset;
    std::int32_t chunkLength;
    const char16_t* chunkContents;
    const void* pFuncs;
    void* pExtra;
    const void* context;
    const void* p;
    const void* q;
    const void* r;
    void* privP;
    std::int64_t a;
    std::int32_t b;
    std::int32_t c;
    std::int64_t privA;
    std::int32_t privB;
    std::int32_t privC;
};

static_assert(sizeof(GuestUTextView) == 144);

struct GuestUnicodeString {
    std::uint8_t bytes[64]{};
};

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("icu utext behavior: " + message);
}

bool ThrowsGuestFault(const std::function<void()>& body) {
    try {
        body();
        return false;
    } catch (const std::exception& error) {
        return std::string(error.what()).find("called with an input the console module faults on") != std::string::npos;
    }
}

GuestUnicodeString MakeShortUnicodeString(const std::u16string& text) {
    Require(text.size() <= 27, "short unicode string fits stack buffer");
    GuestUnicodeString s{};
    const std::int16_t flags = static_cast<std::int16_t>(UsUsingStackBuffer | (static_cast<std::int32_t>(text.size()) << UsLengthShift));
    std::memcpy(s.bytes + 8, &flags, sizeof(flags));
    if (!text.empty()) {
        std::memcpy(s.bytes + 10, text.data(), text.size() * sizeof(char16_t));
    }
    return s;
}

GuestUnicodeString MakeLongUnicodeString(const std::u16string& text) {
    GuestUnicodeString s{};
    const std::int16_t flags = UsLongLengthFlag;
    const std::int32_t length = static_cast<std::int32_t>(text.size());
    const char16_t* ptr = text.data();
    std::memcpy(s.bytes + 8, &flags, sizeof(flags));
    std::memcpy(s.bytes + 12, &length, sizeof(length));
    std::memcpy(s.bytes + 24, &ptr, sizeof(ptr));
    return s;
}

GuestUnicodeString MakeBogusUnicodeString() {
    GuestUnicodeString s{};
    const std::int16_t flags = UsIsBogus;
    std::memcpy(s.bytes + 8, &flags, sizeof(flags));
    return s;
}

void* GuestPages = nullptr;
std::size_t PageSize = 0;

void SetUpPages() {
#ifdef _WIN32
    PageSize = 4096;
    GuestPages = VirtualAlloc(nullptr, PageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(GuestPages != nullptr, "reserve guest pages");
    DWORD oldProtection = 0;
    Require(VirtualProtect(static_cast<char*>(GuestPages) + PageSize, PageSize, PAGE_NOACCESS, &oldProtection) != 0, "protect guard page");
#else
    PageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
    GuestPages = mmap(nullptr, PageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(GuestPages != MAP_FAILED, "map guest pages");
    Require(mprotect(static_cast<char*>(GuestPages) + PageSize, PageSize, PROT_NONE) == 0, "protect guard page");
#endif
}

void TearDownPages() {
    if (!GuestPages) return;
#ifdef _WIN32
    VirtualFree(GuestPages, 0, MEM_RELEASE);
#else
    munmap(GuestPages, PageSize * 2);
#endif
    GuestPages = nullptr;
}

void* GuardAddress() {
    return static_cast<char*>(GuestPages) + PageSize;
}

int CustomAllocs = 0;
int CustomFrees = 0;
bool FailAllocs = false;

void* APS5_VABI CustomAlloc(const void*, std::size_t size) {
    ++CustomAllocs;
    if (FailAllocs) return nullptr;
    return std::malloc(size);
}

void* APS5_VABI CustomRealloc(const void*, void* mem, std::size_t size) {
    if (FailAllocs) return nullptr;
    return std::realloc(mem, size);
}

void APS5_VABI CustomFree(const void*, void* mem) {
    ++CustomFrees;
    std::free(mem);
}

void TestSetup() {
    std::int32_t status = UZeroError;
    UText* heap = utext_setup(nullptr, 32, &status);
    Require(status == UZeroError && heap != nullptr, "setup heap utext");
    const auto* view = reinterpret_cast<const GuestUTextView*>(heap);
    Require(view->magic == UtextMagic, "setup magic");
    Require(view->sizeOfStruct == UtextStructSize, "setup struct size");
    Require((view->flags & UtextHeapAllocated) != 0, "setup heap flag");
    Require((view->flags & UtextOpen) != 0, "setup open flag");
    Require(view->extraSize == 32 && view->pExtra != nullptr, "setup extra space");
    Require(utext_close(heap) == nullptr, "close heap utext");

    GuestUTextView stack{};
    stack.magic = UtextMagic;
    stack.sizeOfStruct = UtextStructSize;
    status = UZeroError;
    UText* stackUt = utext_setup(reinterpret_cast<UText*>(&stack), 16, &status);
    Require(status == UZeroError && stackUt == reinterpret_cast<UText*>(&stack), "setup stack utext");
    Require((stack.flags & UtextHeapAllocated) == 0, "stack not heap allocated");
    Require((stack.flags & UtextExtraHeapAllocated) != 0, "stack extra heap allocated");
    Require(stack.extraSize == 16 && stack.pExtra != nullptr, "stack extra space 16");
    void* firstExtra = stack.pExtra;

    UText* reused = utext_setup(stackUt, 8, &status);
    Require(status == UZeroError && reused == stackUt && stack.pExtra == firstExtra && stack.extraSize == 16, "reuse existing extra");

    UText* grown = utext_setup(stackUt, 64, &status);
    Require(status == UZeroError && grown == stackUt && stack.extraSize == 64 && stack.pExtra != nullptr, "grow extra space");
    Require(utext_close(stackUt) == stackUt, "close stack utext returns stack ptr");

    status = UZeroError;
    Require(utext_setup(nullptr, -1, &status) == nullptr && status == UIllegalArgumentError, "negative extraSpace fails");

    GuestUTextView badMagic{};
    badMagic.magic = 0x12345678u;
    status = UZeroError;
    Require(utext_setup(reinterpret_cast<UText*>(&badMagic), 0, &status) == reinterpret_cast<UText*>(&badMagic) && status == UIllegalArgumentError, "bad magic fails");

    status = UIllegalArgumentError;
    Require(utext_setup(nullptr, 0, &status) == nullptr && status == UIllegalArgumentError, "pre-failed status returns null");

    int marker = 0;
    status = UZeroError;
    CustomAllocs = 0;
    CustomFrees = 0;
    FailAllocs = false;
    u_cleanup_nid_postfix();
    u_setMemoryFunctions_nid_postfix(&marker, CustomAlloc, CustomRealloc, CustomFree, &status);
    Require(status == UZeroError, "set custom memory functions");
    UText* custom = utext_setup(nullptr, 24, &status);
    Require(status == UZeroError && custom != nullptr && CustomAllocs >= 1, "setup uses custom allocator");
    Require(utext_close(custom) == nullptr && CustomFrees >= 1, "close uses custom free");
    FailAllocs = true;
    status = UZeroError;
    Require(utext_setup(nullptr, 0, &status) == nullptr && status == UMemoryAllocationError, "allocation failure sets OOM");
    FailAllocs = false;
    u_cleanup_nid_postfix();
    status = UZeroError;
    u_setMemoryFunctions_nid_postfix(nullptr, CustomAlloc, CustomRealloc, CustomFree, &status);
    Require(status == UZeroError, "restore custom memory functions");
}

void TestUtf8() {
    const char utf8[] = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80Z";
    const std::int64_t utf8Len = static_cast<std::int64_t>(sizeof(utf8) - 1);
    std::int32_t status = UZeroError;

    UText* ut = utext_openUTF8_nid_postfix(nullptr, utf8, -1, &status);
    Require(status == UZeroError && ut != nullptr, "open utf8 nul terminated");
    Require(utext_isLengthExpensive_nid_postfix(ut) == 1, "utf8 nul terminated length initially expensive");
    Require(utext_nativeLength_nid_postfix(ut) == utf8Len, "utf8 native length");
    Require(utext_isLengthExpensive_nid_postfix(ut) == 0, "utf8 length no longer expensive after nativeLength");
    Require(utext_isWritable_nid_postfix(ut) == 0, "utf8 not writable");
    Require(utext_hasMetaData_nid_postfix(ut) == 0, "utf8 no metadata");

    Require(utext_getNativeIndex_nid_postfix(ut) == 0, "initial native index 0");
    Require(utext_current32_nid_postfix(ut) == 0x41, "current32 A");
    Require(utext_next32_nid_postfix(ut) == 0x41 && utext_getNativeIndex_nid_postfix(ut) == 1, "next32 A");
    Require(utext_next32_nid_postfix(ut) == 0xE9 && utext_getNativeIndex_nid_postfix(ut) == 3, "next32 e-acute");
    Require(utext_next32_nid_postfix(ut) == 0x20AC && utext_getNativeIndex_nid_postfix(ut) == 6, "next32 euro");
    Require(utext_next32_nid_postfix(ut) == 0x1F600 && utext_getNativeIndex_nid_postfix(ut) == 10, "next32 grinning face");
    Require(utext_next32_nid_postfix(ut) == 0x5A && utext_getNativeIndex_nid_postfix(ut) == 11, "next32 Z");
    Require(utext_next32_nid_postfix(ut) == USentinel, "next32 at end returns sentinel");
    Require(utext_current32_nid_postfix(ut) == USentinel, "current32 at end returns sentinel");

    Require(utext_getPreviousNativeIndex_nid_postfix(ut) == 10, "getPreviousNativeIndex at end");
    Require(utext_previous32_nid_postfix(ut) == 0x5A && utext_getNativeIndex_nid_postfix(ut) == 10, "previous32 Z");
    Require(utext_getPreviousNativeIndex_nid_postfix(ut) == 6, "getPreviousNativeIndex before Z");
    Require(utext_previous32_nid_postfix(ut) == 0x1F600 && utext_getNativeIndex_nid_postfix(ut) == 6, "previous32 emoji");
    Require(utext_previous32_nid_postfix(ut) == 0x20AC && utext_getNativeIndex_nid_postfix(ut) == 3, "previous32 euro");
    Require(utext_previous32_nid_postfix(ut) == 0xE9 && utext_getNativeIndex_nid_postfix(ut) == 1, "previous32 e-acute");
    Require(utext_previous32_nid_postfix(ut) == 0x41 && utext_getNativeIndex_nid_postfix(ut) == 0, "previous32 A");
    Require(utext_previous32_nid_postfix(ut) == USentinel, "previous32 at start returns sentinel");
    Require(utext_getPreviousNativeIndex_nid_postfix(ut) == 0, "getPreviousNativeIndex at start is 0");

    utext_setNativeIndex_nid_postfix(ut, 8);
    Require(utext_getNativeIndex_nid_postfix(ut) == 6, "setNativeIndex mid-emoji snaps to 6");
    Require(utext_current32_nid_postfix(ut) == 0x1F600, "current32 after mid-emoji snap");
    utext_setNativeIndex_nid_postfix(ut, -5);
    Require(utext_getNativeIndex_nid_postfix(ut) == 0, "setNativeIndex negative clamps to 0");
    utext_setNativeIndex_nid_postfix(ut, 100);
    Require(utext_getNativeIndex_nid_postfix(ut) == utf8Len, "setNativeIndex past end clamps to length");

    Require(utext_char32At_nid_postfix(ut, 2) == 0xE9 && utext_getNativeIndex_nid_postfix(ut) == 1, "char32At mid-char snaps");
    Require(utext_char32At_nid_postfix(ut, -1) == USentinel, "char32At negative sentinel");
    Require(utext_char32At_nid_postfix(ut, utf8Len) == USentinel, "char32At at limit sentinel");

    Require(utext_next32From_nid_postfix(ut, 3) == 0x20AC && utext_getNativeIndex_nid_postfix(ut) == 6, "next32From euro");
    Require(utext_previous32From_nid_postfix(ut, 10) == 0x1F600 && utext_getNativeIndex_nid_postfix(ut) == 6, "previous32From emoji");

    utext_setNativeIndex_nid_postfix(ut, 0);
    Require(utext_moveIndex32_nid_postfix(ut, 3) == 1 && utext_getNativeIndex_nid_postfix(ut) == 6, "moveIndex32 +3");
    Require(utext_moveIndex32_nid_postfix(ut, -2) == 1 && utext_getNativeIndex_nid_postfix(ut) == 1, "moveIndex32 -2");
    Require(utext_moveIndex32_nid_postfix(ut, 100) == 0 && utext_getNativeIndex_nid_postfix(ut) == utf8Len, "moveIndex32 past end returns 0");
    Require(utext_moveIndex32_nid_postfix(ut, -100) == 0 && utext_getNativeIndex_nid_postfix(ut) == 0, "moveIndex32 before start returns 0");

    status = UZeroError;
    const std::int32_t needed = utext_extract_nid_postfix(ut, 0, utf8Len, nullptr, 0, &status);
    Require(status == UBufferOverflowError && needed == 6, "extract preflight utf8");

    char16_t exact[6]{};
    status = UZeroError;
    const std::int32_t exactCount = utext_extract_nid_postfix(ut, 0, utf8Len, exact, 6, &status);
    Require(status == UStringNotTerminatedWarning && exactCount == 6, "extract exact capacity warning");
    Require(exact[0] == 0x0041 && exact[1] == 0x00E9 && exact[2] == 0x20AC && exact[3] == 0xD83D && exact[4] == 0xDE00 && exact[5] == 0x005A, "extract contents match");

    char16_t terminated[8]{};
    terminated[6] = 0xFFFF;
    status = UZeroError;
    const std::int32_t termCount = utext_extract_nid_postfix(ut, 0, utf8Len, terminated, 8, &status);
    Require(status == UZeroError && termCount == 6 && terminated[6] == 0, "extract nul-terminated");

    status = UZeroError;
    Require(utext_extract_nid_postfix(ut, 5, 2, terminated, 8, &status) == 0 && status == UIndexOutOfBoundsError, "extract start > limit fails");
    status = UZeroError;
    Require(utext_extract_nid_postfix(ut, 0, 1, terminated, -1, &status) == 0 && status == UIllegalArgumentError, "extract negative capacity fails");

    utext_setNativeIndex_nid_postfix(ut, 3);
    status = UZeroError;
    UText* shallow = utext_clone_nid_postfix(nullptr, ut, 0, 0, &status);
    Require(status == UZeroError && shallow != nullptr, "shallow clone utf8");
    Require(utext_equals_nid_postfix(ut, shallow) == 1, "shallow clone equals source");
    utext_next32_nid_postfix(shallow);
    Require(utext_equals_nid_postfix(ut, shallow) == 0, "different cursor not equal");
    Require(utext_getNativeIndex_nid_postfix(ut) == 3 && utext_getNativeIndex_nid_postfix(shallow) == 6, "independent cursors");
    Require(utext_close(shallow) == nullptr, "close shallow clone");

    status = UZeroError;
    UText* deep = utext_clone_nid_postfix(nullptr, ut, 1, 1, &status);
    Require(status == UZeroError && deep != nullptr, "deep clone utf8");
    Require(utext_isWritable_nid_postfix(deep) == 0, "readOnly deep clone not writable");
    Require(utext_current32_nid_postfix(deep) == 0x20AC, "deep clone preserves position");
    Require(utext_close(deep) == nullptr, "close deep clone");

    status = UZeroError;
    const char16_t repl[] = {0x0058};
    Require(utext_replace_nid_postfix(ut, 0, 1, repl, 1, &status) == 0 && status == UNoWritePermission, "utf8 replace no write permission");
    status = UZeroError;
    utext_copy_nid_postfix(ut, 0, 1, 1, 0, &status);
    Require(status == UNoWritePermission, "utf8 copy no write permission");
    utext_freeze_nid_postfix(ut);
    Require(utext_isWritable_nid_postfix(ut) == 0, "freeze keeps read-only");
    Require(utext_close(ut) == nullptr, "close utf8");

    const char invalidUtf8[] = {'a', static_cast<char>(0xFF), 'b'};
    status = UZeroError;
    UText* inv = utext_openUTF8_nid_postfix(nullptr, invalidUtf8, 3, &status);
    Require(status == UZeroError && inv != nullptr, "open invalid utf8");
    Require(utext_next32_nid_postfix(inv) == 0x61, "invalid utf8 a");
    Require(utext_next32_nid_postfix(inv) == 0xFFFD, "invalid utf8 replacement char");
    Require(utext_next32_nid_postfix(inv) == 0x62, "invalid utf8 b");
    Require(utext_close(inv) == nullptr, "close invalid utf8");

    status = UZeroError;
    UText* empty = utext_openUTF8_nid_postfix(nullptr, nullptr, 0, &status);
    Require(status == UZeroError && empty != nullptr && utext_nativeLength_nid_postfix(empty) == 0, "open null+0 utf8");
    Require(utext_next32_nid_postfix(empty) == USentinel, "empty utf8 next32 sentinel");
    Require(utext_close(empty) == nullptr, "close empty utf8");

    status = UZeroError;
    Require(utext_openUTF8_nid_postfix(nullptr, utf8, -2, &status) == nullptr && status == UIllegalArgumentError, "utf8 length -2 fails");
    status = UZeroError;
    Require(utext_openUTF8_nid_postfix(nullptr, nullptr, 4, &status) == nullptr && status == UIllegalArgumentError, "utf8 null+positive fails");
    Require(utext_equals_nid_postfix(nullptr, nullptr) == 0, "equals(null, null) is 0");
}

void TestUChars() {
    const char16_t uchars[] = {0x0041, 0xD83D, 0xDE00, 0xD800, 0x0042, 0x0000};
    std::int32_t status = UZeroError;
    UText* ut = utext_openUChars(nullptr, uchars, 5, &status);
    Require(status == UZeroError && ut != nullptr, "open uchars explicit length");
    Require(utext_isLengthExpensive_nid_postfix(ut) == 0, "uchars explicit length not expensive");
    Require(utext_nativeLength_nid_postfix(ut) == 5, "uchars length 5");
    Require(utext_next32_nid_postfix(ut) == 0x0041 && utext_getNativeIndex_nid_postfix(ut) == 1, "uchars A");
    Require(utext_next32_nid_postfix(ut) == 0x1F600 && utext_getNativeIndex_nid_postfix(ut) == 3, "uchars surrogate pair");
    Require(utext_next32_nid_postfix(ut) == 0xD800 && utext_getNativeIndex_nid_postfix(ut) == 4, "uchars unpaired lead");
    Require(utext_next32_nid_postfix(ut) == 0x0042 && utext_getNativeIndex_nid_postfix(ut) == 5, "uchars B");
    Require(utext_next32_nid_postfix(ut) == USentinel, "uchars end sentinel");

    utext_setNativeIndex_nid_postfix(ut, 2);
    Require(utext_getNativeIndex_nid_postfix(ut) == 1 && utext_current32_nid_postfix(ut) == 0x1F600, "uchars mid-surrogate snaps to 1");
    Require(utext_previous32From_nid_postfix(ut, 3) == 0x1F600 && utext_getNativeIndex_nid_postfix(ut) == 1, "uchars previous32From pair");

    char16_t out[6]{};
    status = UZeroError;
    const std::int32_t extracted = utext_extract_nid_postfix(ut, 1, 5, out, 6, &status);
    Require(status == UZeroError && extracted == 4 && out[0] == 0xD83D && out[1] == 0xDE00 && out[2] == 0xD800 && out[3] == 0x0042 && out[4] == 0, "uchars extract");
    Require(utext_close(ut) == nullptr, "close uchars");

    status = UZeroError;
    UText* nulUt = utext_openUChars(nullptr, uchars, -1, &status);
    Require(status == UZeroError && nulUt != nullptr, "open uchars nul terminated");
    Require(utext_nativeLength_nid_postfix(nulUt) == 5, "uchars nul terminated length 5");
    Require(utext_close(nulUt) == nullptr, "close nul uchars");

    status = UZeroError;
    Require(utext_openUChars(nullptr, uchars, -2, &status) == nullptr && status == UIllegalArgumentError, "uchars length -2 fails");
    status = UZeroError;
    Require(utext_openUChars(nullptr, nullptr, 3, &status) == nullptr && status == UIllegalArgumentError, "uchars null+positive fails");
}

void TestConstUnicodeString() {
    const std::u16string shortText = u"Hello \U0001F600!";
    const GuestUnicodeString shortStr = MakeShortUnicodeString(shortText);
    std::int32_t status = UZeroError;
    UText* ut = utext_openConstUnicodeString(nullptr, &shortStr, &status);
    Require(status == UZeroError && ut != nullptr, "open short const UnicodeString");
    Require(utext_nativeLength_nid_postfix(ut) == static_cast<std::int64_t>(shortText.size()), "short UnicodeString length");
    Require(utext_isWritable_nid_postfix(ut) == 0, "const UnicodeString read-only");
    Require(utext_char32At_nid_postfix(ut, 6) == 0x1F600, "short UnicodeString emoji");

    status = UZeroError;
    UText* shallow = utext_clone_nid_postfix(nullptr, ut, 0, 1, &status);
    Require(status == UZeroError && shallow != nullptr, "shallow clone const UnicodeString");
    Require(utext_close(ut) == nullptr, "close source before shallow clone");
    Require(utext_char32At_nid_postfix(shallow, 6) == 0x1F600, "shallow clone outlives source");

    status = UZeroError;
    UText* writable = utext_clone_nid_postfix(nullptr, shallow, 1, 0, &status);
    Require(status == UZeroError && writable != nullptr, "deep writable clone");
    Require(utext_isWritable_nid_postfix(writable) == 1, "deep clone is writable");
    Require(utext_close(shallow) == nullptr, "close shallow clone");

    const char16_t world[] = {u'W', u'o', u'r', u'l', u'd'};
    status = UZeroError;
    const std::int32_t delta = utext_replace_nid_postfix(writable, 6, 8, world, 5, &status);
    Require(status == UZeroError && delta == 3, "replace emoji with World delta +3");

    char16_t buf[32]{};
    status = UZeroError;
    const std::int32_t len1 = utext_extract_nid_postfix(writable, 0, utext_nativeLength_nid_postfix(writable), buf, 32, &status);
    Require(status == UZeroError && std::u16string(buf, static_cast<std::size_t>(len1)) == u"Hello World!", "replace produced Hello World!");

    status = UZeroError;
    utext_copy_nid_postfix(writable, 0, 5, 11, 0, &status);
    Require(status == UZeroError, "copy Hello before !");
    status = UZeroError;
    const std::int32_t len2 = utext_extract_nid_postfix(writable, 0, utext_nativeLength_nid_postfix(writable), buf, 32, &status);
    Require(status == UZeroError && std::u16string(buf, static_cast<std::size_t>(len2)) == u"Hello WorldHello!", "copy produced Hello WorldHello!");

    status = UZeroError;
    utext_copy_nid_postfix(writable, 11, 16, 0, 1, &status);
    Require(status == UZeroError, "move Hello to start");
    status = UZeroError;
    const std::int32_t len3 = utext_extract_nid_postfix(writable, 0, utext_nativeLength_nid_postfix(writable), buf, 32, &status);
    Require(status == UZeroError && std::u16string(buf, static_cast<std::size_t>(len3)) == u"HelloHello World!", "move produced HelloHello World!");

    utext_freeze_nid_postfix(writable);
    Require(utext_isWritable_nid_postfix(writable) == 0, "freeze makes deep clone read-only");
    status = UZeroError;
    Require(utext_replace_nid_postfix(writable, 0, 1, world, 1, &status) == 0 && status == UNoWritePermission, "replace after freeze fails");
    Require(utext_close(writable) == nullptr, "close writable clone");

    const std::u16string longText(40, u'K');
    const GuestUnicodeString longStr = MakeLongUnicodeString(longText);
    status = UZeroError;
    UText* longUt = utext_openConstUnicodeString(nullptr, &longStr, &status);
    Require(status == UZeroError && longUt != nullptr && utext_nativeLength_nid_postfix(longUt) == 40, "open long heap UnicodeString");
    Require(utext_char32At_nid_postfix(longUt, 39) == u'K', "long UnicodeString last char");
    Require(utext_close(longUt) == nullptr, "close long UnicodeString");

    const GuestUnicodeString bogus = MakeBogusUnicodeString();
    status = UZeroError;
    Require(utext_openConstUnicodeString(nullptr, &bogus, &status) == nullptr && status == UIllegalArgumentError, "bogus UnicodeString fails");
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_openConstUnicodeString(nullptr, nullptr, &status); }), "null UnicodeString faults");
}

struct CustomFuncs {
    std::int32_t tableSize;
    std::int32_t reserved1;
    std::int32_t reserved2;
    std::int32_t reserved3;
    UText* (APS5_VABI* clone)(UText*, const UText*, std::int8_t, std::int8_t, std::int32_t*);
    std::int64_t (APS5_VABI* nativeLength)(UText*);
    std::int8_t (APS5_VABI* access)(UText*, std::int64_t, std::int8_t);
    std::int32_t (APS5_VABI* extract)(UText*, std::int64_t, std::int64_t, char16_t*, std::int32_t, std::int32_t*);
    std::int32_t (APS5_VABI* replace)(UText*, std::int64_t, std::int64_t, const char16_t*, std::int32_t, std::int32_t*);
    void (APS5_VABI* copy)(UText*, std::int64_t, std::int64_t, std::int64_t, std::int8_t, std::int32_t*);
    std::int64_t (APS5_VABI* mapOffsetToNative)(const UText*);
    std::int32_t (APS5_VABI* mapNativeIndexToUTF16)(const UText*, std::int64_t);
    void (APS5_VABI* close)(UText*);
    void (APS5_VABI* spare1)(UText*);
    void (APS5_VABI* spare2)(UText*);
    void (APS5_VABI* spare3)(UText*);
};

int CustomReplaceCalls = 0;
int CustomCopyCalls = 0;
int CustomCloseCalls = 0;

std::int64_t APS5_VABI CustomNativeLength(UText*) {
    return 7;
}

std::int32_t APS5_VABI CustomReplace(UText*, std::int64_t, std::int64_t, const char16_t*, std::int32_t, std::int32_t*) {
    ++CustomReplaceCalls;
    return 2;
}

void APS5_VABI CustomCopy(UText*, std::int64_t, std::int64_t, std::int64_t, std::int8_t, std::int32_t*) {
    ++CustomCopyCalls;
}

void APS5_VABI CustomClose(UText*) {
    ++CustomCloseCalls;
}

void TestCustomProvider() {
    CustomFuncs funcs{};
    funcs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    funcs.nativeLength = &CustomNativeLength;
    funcs.replace = &CustomReplace;
    funcs.copy = &CustomCopy;
    funcs.close = &CustomClose;

    std::int32_t status = UZeroError;
    UText* ut = utext_setup(nullptr, 0, &status);
    Require(status == UZeroError && ut != nullptr, "setup custom provider");
    auto* view = reinterpret_cast<GuestUTextView*>(ut);
    view->pFuncs = &funcs;
    view->providerProperties = ProviderWritable | ProviderHasMetaData;

    Require(utext_hasMetaData_nid_postfix(ut) == 1, "custom provider has metadata");
    Require(utext_isWritable_nid_postfix(ut) == 1, "custom provider is writable");
    Require(utext_nativeLength_nid_postfix(ut) == 7, "custom provider nativeLength");

    const char16_t ch = u'Q';
    status = UZeroError;
    Require(utext_replace_nid_postfix(ut, 0, 1, &ch, 1, &status) == 2 && CustomReplaceCalls == 1, "custom provider replace");
    utext_copy_nid_postfix(ut, 0, 1, 2, 0, &status);
    Require(status == UZeroError && CustomCopyCalls == 1, "custom provider copy");

    utext_freeze_nid_postfix(ut);
    Require(utext_isWritable_nid_postfix(ut) == 0, "custom provider frozen");
    status = UZeroError;
    Require(utext_replace_nid_postfix(ut, 0, 1, &ch, 1, &status) == 0 && status == UNoWritePermission, "custom provider frozen replace");

    Require(utext_close(ut) == nullptr && CustomCloseCalls == 1, "custom provider close");
}

void TestHandleForgeryAndDispatchAuthority() {
    std::int32_t status = UZeroError;
    const char textA[] = "Alpha";
    const char textB[] = "Beta123";
    UText* a = utext_openUTF8_nid_postfix(nullptr, textA, 5, &status);
    Require(status == UZeroError && a != nullptr, "open utf8 A for forgery test");
    UText* b = utext_openUTF8_nid_postfix(nullptr, textB, 7, &status);
    Require(status == UZeroError && b != nullptr, "open utf8 B for forgery test");

    auto* viewA = reinterpret_cast<GuestUTextView*>(a);
    auto* viewB = reinterpret_cast<GuestUTextView*>(b);
    Require(viewA->privP != nullptr && viewB->privP != nullptr && viewA->privP != viewB->privP, "distinct opaque handle tokens");

    GuestUTextView forged = *viewA;
    forged.flags &= ~UtextHeapAllocated;
    auto* forgedUt = reinterpret_cast<UText*>(&forged);

    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(forgedUt); }), "forged struct nativeLength rejected");
    Require(ThrowsGuestFault([&]() { utext_next32_nid_postfix(forgedUt); }), "forged struct next32 rejected");
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(forgedUt); }), "forged struct getNativeIndex rejected");
    char16_t buf[16]{};
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_extract_nid_postfix(forgedUt, 0, 5, buf, 16, &status); }), "forged struct extract rejected");
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_clone_nid_postfix(nullptr, forgedUt, 0, 0, &status); }), "forged struct clone rejected");
    Require(ThrowsGuestFault([&]() { utext_close(forgedUt); }), "forged struct close rejected");

    Require(utext_nativeLength_nid_postfix(a) == 5, "original A intact after forged close");
    Require(utext_next32_nid_postfix(a) == u'A', "original A readable after forged close");

    void* origPrivB = viewB->privP;
    viewB->privP = viewA->privP;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(b); }), "copied privP on B nativeLength rejected");
    Require(ThrowsGuestFault([&]() { utext_close(b); }), "copied privP on B close rejected");
    Require(utext_nativeLength_nid_postfix(a) == 5 && utext_next32_nid_postfix(a) == u'l', "A intact after B copied privP");
    viewB->privP = origPrivB;
    Require(utext_nativeLength_nid_postfix(b) == 7, "B works after restoring privP");

    const void* origFuncsA = viewA->pFuncs;
    CustomFuncs hijackFuncs{};
    hijackFuncs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    hijackFuncs.nativeLength = &CustomNativeLength;
    hijackFuncs.close = &CustomClose;
    const int closeBefore = CustomCloseCalls;
    viewA->pFuncs = &hijackFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(a); }), "tampered pFuncs on builtin rejected");
    Require(ThrowsGuestFault([&]() { utext_close(a); }), "tampered pFuncs on builtin close rejected");
    Require(CustomCloseCalls == closeBefore, "tampered custom close never called for builtin");
    viewA->pFuncs = origFuncsA;

    CustomFuncs copiedBuiltinFuncs{};
    std::memcpy(&copiedBuiltinFuncs, origFuncsA, sizeof(CustomFuncs));
    status = UZeroError;
    UText* customStolen = utext_setup(nullptr, 0, &status);
    Require(status == UZeroError && customStolen != nullptr, "setup custom for stolen builtin callback");
    auto* stolenView = reinterpret_cast<GuestUTextView*>(customStolen);
    stolenView->pFuncs = &copiedBuiltinFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(customStolen); }), "custom table with stolen builtin callback rejected");
    stolenView->pFuncs = nullptr;
    Require(utext_close(customStolen) == nullptr, "close customStolen");

    CustomFuncs nonExecFuncs{};
    nonExecFuncs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    alignas(16) std::uint8_t dataBuf[32]{};
    nonExecFuncs.nativeLength = reinterpret_cast<std::int64_t (APS5_VABI*)(UText*)>(dataBuf);
    nonExecFuncs.close = reinterpret_cast<void (APS5_VABI*)(UText*)>(dataBuf);
    status = UZeroError;
    UText* nonExecUt = utext_setup(nullptr, 0, &status);
    Require(status == UZeroError && nonExecUt != nullptr, "setup custom for non-exec callback");
    auto* nonExecView = reinterpret_cast<GuestUTextView*>(nonExecUt);
    nonExecView->pFuncs = &nonExecFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(nonExecUt); }), "non-executable custom nativeLength rejected");
    Require(ThrowsGuestFault([&]() { utext_close(nonExecUt); }), "non-executable custom close rejected");
    nonExecView->pFuncs = nullptr;
    Require(utext_close(nonExecUt) == nullptr, "close nonExecUt");

    Require(utext_close(a) == nullptr, "close A");
    Require(utext_close(b) == nullptr, "close B");
}

void TestTamperedFlagsAndWritePermissions() {
    const std::u16string text = u"ConstText";
    const GuestUnicodeString str = MakeShortUnicodeString(text);
    std::int32_t status = UZeroError;
    UText* ro = utext_openConstUnicodeString(nullptr, &str, &status);
    Require(status == UZeroError && ro != nullptr, "open const UnicodeString for tamper test");
    auto* roView = reinterpret_cast<GuestUTextView*>(ro);
    roView->providerProperties |= ProviderWritable;
    Require(utext_isWritable_nid_postfix(ro) == 0, "tampered const UnicodeString stays read-only");
    const char16_t repl[] = {u'X'};
    status = UZeroError;
    Require(utext_replace_nid_postfix(ro, 0, 1, repl, 1, &status) == 0 && status == UNoWritePermission, "tampered const replace rejected");
    status = UZeroError;
    utext_copy_nid_postfix(ro, 0, 1, 2, 0, &status);
    Require(status == UNoWritePermission, "tampered const copy rejected");

    status = UZeroError;
    UText* rw = utext_clone_nid_postfix(nullptr, ro, 1, 0, &status);
    Require(status == UZeroError && rw != nullptr && utext_isWritable_nid_postfix(rw) == 1, "deep clone writable");
    utext_freeze_nid_postfix(rw);
    auto* rwView = reinterpret_cast<GuestUTextView*>(rw);
    rwView->providerProperties |= ProviderWritable;
    Require(utext_isWritable_nid_postfix(rw) == 0, "tampered frozen clone stays read-only");
    status = UZeroError;
    Require(utext_replace_nid_postfix(rw, 0, 1, repl, 1, &status) == 0 && status == UNoWritePermission, "tampered frozen replace rejected");
    status = UZeroError;
    utext_copy_nid_postfix(rw, 0, 1, 2, 0, &status);
    Require(status == UNoWritePermission, "tampered frozen copy rejected");
    Require(utext_char32At_nid_postfix(rw, 0) == u'C', "frozen clone content unchanged");
    Require(utext_close(rw) == nullptr, "close frozen clone");
    Require(utext_close(ro) == nullptr, "close const UnicodeString");

    const char stackUtf8[] = "BorrowedStackBuffer";
    status = UZeroError;
    UText* borrowed = utext_openUTF8_nid_postfix(nullptr, stackUtf8, 19, &status);
    Require(status == UZeroError && borrowed != nullptr, "open borrowed stack utf8");
    auto* borrowedView = reinterpret_cast<GuestUTextView*>(borrowed);
    borrowedView->providerProperties |= (1 << 2);
    Require(utext_nativeLength_nid_postfix(borrowed) == 19, "borrowed utf8 nativeLength ignores tampered owns-text bit");
    Require(utext_close(borrowed) == nullptr, "close borrowed utf8 does not free stack buffer");

    CustomFuncs funcs{};
    funcs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    funcs.replace = &CustomReplace;
    funcs.copy = &CustomCopy;
    status = UZeroError;
    UText* custom = utext_setup(nullptr, 0, &status);
    Require(status == UZeroError && custom != nullptr, "setup custom for freeze tamper test");
    auto* customView = reinterpret_cast<GuestUTextView*>(custom);
    customView->pFuncs = &funcs;
    customView->providerProperties = ProviderWritable;
    utext_freeze_nid_postfix(custom);
    customView->providerProperties |= ProviderWritable;
    Require(utext_isWritable_nid_postfix(custom) == 0, "tampered frozen custom stays read-only");
    status = UZeroError;
    Require(utext_replace_nid_postfix(custom, 0, 1, repl, 1, &status) == 0 && status == UNoWritePermission, "tampered frozen custom replace rejected");
    Require(utext_close(custom) == nullptr, "close frozen custom");
}

void TestOutOfRangeCursorOffsets() {
    const char utf8[] = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80Z";
    std::int32_t status = UZeroError;
    UText* ut = utext_openUTF8_nid_postfix(nullptr, utf8, 11, &status);
    Require(status == UZeroError && ut != nullptr, "open utf8 for cursor tamper test");
    Require(utext_next32_nid_postfix(ut) == 0x41, "advance past A");
    Require(utext_next32_nid_postfix(ut) == 0xE9, "advance past e-acute");

    auto* view = reinterpret_cast<GuestUTextView*>(ut);
    const std::int32_t savedOffset = view->chunkOffset;
    const std::int32_t savedLength = view->chunkLength;

    view->chunkOffset = -1;
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(ut); }), "negative chunkOffset getNativeIndex rejected");
    Require(ThrowsGuestFault([&]() { utext_next32_nid_postfix(ut); }), "negative chunkOffset next32 rejected");
    Require(ThrowsGuestFault([&]() { utext_current32_nid_postfix(ut); }), "negative chunkOffset current32 rejected");

    view->chunkOffset = savedLength + 1;
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(ut); }), "past-end chunkOffset getNativeIndex rejected");
    Require(ThrowsGuestFault([&]() { utext_next32_nid_postfix(ut); }), "past-end chunkOffset next32 rejected");
    status = UZeroError;
    char16_t buf[16]{};
    Require(ThrowsGuestFault([&]() { utext_extract_nid_postfix(ut, 0, 11, buf, 16, &status); }), "past-end chunkOffset extract rejected");
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_clone_nid_postfix(nullptr, ut, 0, 0, &status); }), "past-end chunkOffset clone rejected");

    view->chunkOffset = 999999;
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(ut); }), "huge chunkOffset getNativeIndex rejected");

    view->chunkOffset = savedOffset;
    view->chunkLength = savedLength + 100;
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(ut); }), "tampered chunkLength rejected");

    view->chunkLength = savedLength;
    Require(utext_getNativeIndex_nid_postfix(ut) == 3, "restored cursor works");
    Require(utext_current32_nid_postfix(ut) == 0x20AC, "restored cursor reads euro");
    Require(utext_close(ut) == nullptr, "close utf8 after cursor tamper test");
}

void TestPageBoundaryUtf8DeepClone() {
    SetUpPages();
    const char payload[] = "A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80Z";
    constexpr std::size_t len = sizeof(payload) - 1;
    char* edge = static_cast<char*>(GuardAddress()) - len;
    std::memcpy(edge, payload, len);

    std::int32_t status = UZeroError;
    UText* ut = utext_openUTF8_nid_postfix(nullptr, edge, static_cast<std::int64_t>(len), &status);
    Require(status == UZeroError && ut != nullptr, "open page-boundary utf8");
    utext_setNativeIndex_nid_postfix(ut, 3);
    Require(utext_current32_nid_postfix(ut) == 0x20AC, "page-boundary utf8 current32 euro");

    status = UZeroError;
    UText* deep = utext_clone_nid_postfix(nullptr, ut, 1, 1, &status);
    Require(status == UZeroError && deep != nullptr, "page-boundary utf8 deep clone succeeds");

    std::memset(edge, 'X', len);
    Require(utext_close(ut) == nullptr, "close page-boundary utf8 source");

    Require(utext_getNativeIndex_nid_postfix(deep) == 3, "deep clone preserves native index");
    Require(utext_next32_nid_postfix(deep) == 0x20AC, "deep clone euro after source mutated");
    Require(utext_next32_nid_postfix(deep) == 0x1F600, "deep clone emoji after source mutated");
    Require(utext_next32_nid_postfix(deep) == 0x5A, "deep clone Z after source mutated");

    char16_t out[16]{};
    status = UZeroError;
    const std::int32_t extracted = utext_extract_nid_postfix(deep, 0, static_cast<std::int64_t>(len), out, 16, &status);
    Require(status == UZeroError && extracted == 6, "deep clone extract length");
    Require(out[0] == 0x0041 && out[1] == 0x00E9 && out[2] == 0x20AC && out[3] == 0xD83D && out[4] == 0xDE00 && out[5] == 0x005A, "deep clone extract matches");

    status = UZeroError;
    UText* shallowOfDeep = utext_clone_nid_postfix(nullptr, deep, 0, 1, &status);
    Require(status == UZeroError && shallowOfDeep != nullptr, "shallow clone of deep utf8 clone");
    Require(utext_close(deep) == nullptr, "close deep utf8 clone");
    Require(utext_char32At_nid_postfix(shallowOfDeep, 0) == 0x41, "shallow of deep utf8 stays alive");
    Require(utext_close(shallowOfDeep) == nullptr, "close shallow of deep utf8 clone");

    TearDownPages();
}

void TestDeepCloneChunkIndependence() {
    std::vector<char16_t> srcUChars = {u'H', u'e', u'l', u'l', u'o', u'!'};
    std::int32_t status = UZeroError;
    UText* ut = utext_openUChars(nullptr, srcUChars.data(), static_cast<std::int64_t>(srcUChars.size()), &status);
    Require(status == UZeroError && ut != nullptr, "open uchars for deep clone independence");

    status = UZeroError;
    UText* deepUChars = utext_clone_nid_postfix(nullptr, ut, 1, 1, &status);
    Require(status == UZeroError && deepUChars != nullptr, "deep clone uchars");
    const auto* deepUCharsView = reinterpret_cast<const GuestUTextView*>(deepUChars);
    Require(deepUCharsView->chunkContents != srcUChars.data(), "deep clone uchars uses own chunk pointer");
    Require(utext_close(ut) == nullptr, "close source uchars");

    std::fill(srcUChars.begin(), srcUChars.end(), u'Z');
    Require(utext_next32_nid_postfix(deepUChars) == u'H', "deep uchars next32 H after source mutated");
    Require(utext_next32_nid_postfix(deepUChars) == u'e', "deep uchars next32 e after source mutated");
    Require(utext_char32At_nid_postfix(deepUChars, 5) == u'!', "deep uchars char32At ! after source mutated");
    char16_t out[16]{};
    status = UZeroError;
    const std::int32_t uLen = utext_extract_nid_postfix(deepUChars, 0, 6, out, 16, &status);
    Require(status == UZeroError && std::u16string(out, static_cast<std::size_t>(uLen)) == u"Hello!", "deep uchars extract matches");
    Require(utext_close(deepUChars) == nullptr, "close deep uchars");

    std::u16string longBuf = u"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    GuestUnicodeString longStr = MakeLongUnicodeString(longBuf);
    status = UZeroError;
    UText* utStr = utext_openConstUnicodeString(nullptr, &longStr, &status);
    Require(status == UZeroError && utStr != nullptr, "open long const UnicodeString for deep clone independence");
    status = UZeroError;
    UText* deepStr = utext_clone_nid_postfix(nullptr, utStr, 1, 0, &status);
    Require(status == UZeroError && deepStr != nullptr, "deep clone long const UnicodeString");
    const auto* deepStrView = reinterpret_cast<const GuestUTextView*>(deepStr);
    Require(deepStrView->chunkContents != longBuf.data(), "deep clone const UnicodeString uses own chunk pointer");
    Require(utext_close(utStr) == nullptr, "close source const UnicodeString");

    std::fill(longBuf.begin(), longBuf.end(), u'!');
    std::memset(&longStr, 0, sizeof(longStr));
    Require(utext_next32_nid_postfix(deepStr) == u'0', "deep const UnicodeString next32 0 after source mutated");
    Require(utext_char32At_nid_postfix(deepStr, 10) == u'A', "deep const UnicodeString char32At A after source mutated");
    char16_t outLong[48]{};
    status = UZeroError;
    const std::int32_t lLen = utext_extract_nid_postfix(deepStr, 0, 36, outLong, 48, &status);
    Require(status == UZeroError && std::u16string(outLong, static_cast<std::size_t>(lLen)) == u"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", "deep const UnicodeString extract matches");
    Require(utext_close(deepStr) == nullptr, "close deep const UnicodeString");
}

void TestShallowOfDeepCloneLifetimes() {
    std::vector<char16_t> srcUChars = {u'A', u'B', u'C', u'D', u'E'};
    std::int32_t status = UZeroError;
    UText* uSrc = utext_openUChars(nullptr, srcUChars.data(), static_cast<std::int64_t>(srcUChars.size()), &status);
    Require(status == UZeroError && uSrc != nullptr, "open uchars for shallow-of-deep test");
    UText* uDeep = utext_clone_nid_postfix(nullptr, uSrc, 1, 1, &status);
    Require(status == UZeroError && uDeep != nullptr, "deep clone uchars for shallow-of-deep test");
    Require(utext_close(uSrc) == nullptr, "close original uchars");
    std::fill(srcUChars.begin(), srcUChars.end(), u'X');

    UText* uShallow = utext_clone_nid_postfix(nullptr, uDeep, 0, 1, &status);
    Require(status == UZeroError && uShallow != nullptr, "shallow clone of deep uchars");
    UText* uShallow2 = utext_clone_nid_postfix(nullptr, uShallow, 0, 1, &status);
    Require(status == UZeroError && uShallow2 != nullptr, "second-level shallow clone of deep uchars");
    Require(utext_close(uDeep) == nullptr, "close deep uchars before shallow clones");

    Require(utext_next32_nid_postfix(uShallow) == u'A', "shallow of deep uchars next32 A");
    Require(utext_char32At_nid_postfix(uShallow, 4) == u'E', "shallow of deep uchars char32At E");
    char16_t uOut[16]{};
    status = UZeroError;
    const std::int32_t uLen = utext_extract_nid_postfix(uShallow, 0, 5, uOut, 16, &status);
    Require(status == UZeroError && std::u16string(uOut, static_cast<std::size_t>(uLen)) == u"ABCDE", "shallow of deep uchars extract");
    Require(utext_close(uShallow) == nullptr, "close first shallow uchars");
    Require(utext_char32At_nid_postfix(uShallow2, 2) == u'C', "second-level shallow uchars survives first shallow close");
    Require(utext_close(uShallow2) == nullptr, "close second shallow uchars");

    const std::u16string shortText = u"Short";
    const GuestUnicodeString shortStr = MakeShortUnicodeString(shortText);
    status = UZeroError;
    UText* sSrc = utext_openConstUnicodeString(nullptr, &shortStr, &status);
    Require(status == UZeroError && sSrc != nullptr, "open const UnicodeString for shallow-of-deep test");
    UText* sDeep = utext_clone_nid_postfix(nullptr, sSrc, 1, 0, &status);
    Require(status == UZeroError && sDeep != nullptr && utext_isWritable_nid_postfix(sDeep) == 1, "deep writable const UnicodeString");
    Require(utext_close(sSrc) == nullptr, "close original const UnicodeString");

    UText* sShallow = utext_clone_nid_postfix(nullptr, sDeep, 0, 0, &status);
    Require(status == UZeroError && sShallow != nullptr, "shallow clone of deep const UnicodeString");

    const std::u16string bigRepl(64, u'M');
    status = UZeroError;
    const std::int32_t delta = utext_replace_nid_postfix(sDeep, 0, 5, bigRepl.data(), static_cast<std::int32_t>(bigRepl.size()), &status);
    Require(status == UZeroError && delta == 59, "replace deep const UnicodeString forces heap reallocation");

    Require(utext_nativeLength_nid_postfix(sShallow) == 64, "shallow clone observes reallocated length");
    Require(utext_next32_nid_postfix(sShallow) == u'M', "shallow clone next32 after reallocation");
    Require(utext_close(sDeep) == nullptr, "close deep const UnicodeString before shallow");

    Require(utext_char32At_nid_postfix(sShallow, 63) == u'M', "shallow of deep const UnicodeString survives deep close");
    char16_t sOut[80]{};
    status = UZeroError;
    const std::int32_t sLen = utext_extract_nid_postfix(sShallow, 0, 64, sOut, 80, &status);
    Require(status == UZeroError && std::u16string(sOut, static_cast<std::size_t>(sLen)) == bigRepl, "shallow extract after deep close");
    const char16_t bang[] = {u'!'};
    status = UZeroError;
    Require(utext_replace_nid_postfix(sShallow, 0, 1, bang, 1, &status) == 0 && status == UZeroError, "shallow replace after deep close");
    Require(utext_char32At_nid_postfix(sShallow, 0) == u'!', "shallow updated content after deep close");
    Require(utext_close(sShallow) == nullptr, "close shallow const UnicodeString");

    const GuestUnicodeString emptyStr = MakeShortUnicodeString(u"");
    status = UZeroError;
    UText* emptySrc = utext_openConstUnicodeString(nullptr, &emptyStr, &status);
    Require(status == UZeroError && emptySrc != nullptr, "open empty const UnicodeString");
    UText* emptyDeep = utext_clone_nid_postfix(nullptr, emptySrc, 1, 0, &status);
    Require(status == UZeroError && emptyDeep != nullptr && utext_nativeLength_nid_postfix(emptyDeep) == 0, "deep clone empty const UnicodeString succeeds");
    Require(utext_close(emptySrc) == nullptr, "close empty source");
    Require(utext_close(emptyDeep) == nullptr, "close empty deep clone");
}

void TestSetupResetAndStaleRegistration() {
    GuestUTextView stack{};
    stack.magic = UtextMagic;
    stack.sizeOfStruct = UtextStructSize;
    auto* stackUt = reinterpret_cast<UText*>(&stack);

    const char utf8[] = "ResetMe";
    std::int32_t status = UZeroError;
    Require(utext_openUTF8_nid_postfix(stackUt, utf8, 7, &status) == stackUt && status == UZeroError, "open utf8 into stack utext");
    Require(utext_setup(stackUt, 0, &status) == stackUt && status == UZeroError, "utext_setup resets open builtin stack utext");
    Require(utext_close(stackUt) == stackUt, "utext_close after utext_setup on builtin stack utext succeeds");

    std::memset(&stack, 0, sizeof(stack));
    stack.magic = UtextMagic;
    stack.sizeOfStruct = UtextStructSize;
    const char16_t uchars[] = {u'X', u'Y', u'Z'};
    status = UZeroError;
    Require(utext_openUChars(stackUt, uchars, 3, &status) == stackUt && status == UZeroError, "open uchars into stack utext without closing");

    std::memset(&stack, 0, sizeof(stack));
    stack.magic = UtextMagic;
    stack.sizeOfStruct = UtextStructSize;
    status = UZeroError;
    Require(utext_setup(stackUt, 0, &status) == stackUt && status == UZeroError, "utext_setup clears stale builtin registration for not-open stack utext");

    CustomFuncs funcs{};
    funcs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    funcs.nativeLength = &CustomNativeLength;
    funcs.close = &CustomClose;
    stack.pFuncs = &funcs;
    const int closeBefore = CustomCloseCalls;
    Require(utext_nativeLength_nid_postfix(stackUt) == 7, "custom provider works at reused stack address");
    Require(utext_close(stackUt) == stackUt && CustomCloseCalls == closeBefore + 1, "custom provider closes cleanly at reused stack address");
}

void TestClonePreservesSourceState() {
    const char16_t nulUChars[] = {u'A', u'B', u'C', 0};
    std::int32_t status = UZeroError;
    UText* uSrc = utext_openUChars(nullptr, nulUChars, -1, &status);
    Require(status == UZeroError && uSrc != nullptr, "open nul-terminated uchars");

    status = UZeroError;
    UText* uDeep = utext_clone_nid_postfix(nullptr, uSrc, 1, 1, &status);
    Require(status == UZeroError && uDeep != nullptr, "deep clone nul-terminated uchars");
    Require(utext_next32_nid_postfix(uSrc) == u'A', "nul uchars source next32 A after deep clone");
    Require(utext_next32_nid_postfix(uSrc) == u'B', "nul uchars source next32 B after deep clone");
    Require(utext_next32_nid_postfix(uSrc) == u'C', "nul uchars source next32 C after deep clone");
    Require(utext_next32_nid_postfix(uSrc) == USentinel, "nul uchars source end after deep clone");
    Require(utext_next32_nid_postfix(uDeep) == u'A', "deep clone nul uchars next32 A");
    Require(utext_close(uDeep) == nullptr, "close deep nul uchars");
    Require(utext_close(uSrc) == nullptr, "close source nul uchars");

    status = UZeroError;
    UText* uFailSrc = utext_openUChars(nullptr, nulUChars, -1, &status);
    Require(status == UZeroError && uFailSrc != nullptr, "open nul uchars for OOM clone test");
    FailAllocs = true;
    status = UZeroError;
    UText* uFailClone = utext_clone_nid_postfix(nullptr, uFailSrc, 1, 1, &status);
    FailAllocs = false;
    Require(uFailClone == nullptr && status == UMemoryAllocationError, "OOM deep clone fails with memory allocation error");
    Require(utext_next32_nid_postfix(uFailSrc) == u'A', "nul uchars source remains usable after failed deep clone");
    Require(utext_close(uFailSrc) == nullptr, "close nul uchars after failed deep clone");

    const char nulUtf8[] = "Hi";
    status = UZeroError;
    UText* utf8Src = utext_openUTF8_nid_postfix(nullptr, nulUtf8, -1, &status);
    Require(status == UZeroError && utf8Src != nullptr, "open nul-terminated utf8");
    UText* utf8Deep = utext_clone_nid_postfix(nullptr, utf8Src, 1, 1, &status);
    Require(status == UZeroError && utf8Deep != nullptr, "deep clone nul-terminated utf8");
    Require(utext_isLengthExpensive_nid_postfix(utf8Src) == 1, "nul utf8 source metadata unchanged by deep clone");
    Require(utext_next32_nid_postfix(utf8Src) == u'H', "nul utf8 source next32 H after deep clone");
    Require(utext_next32_nid_postfix(utf8Deep) == u'H', "deep clone nul utf8 next32 H");
    Require(utext_close(utf8Deep) == nullptr, "close deep nul utf8");
    Require(utext_close(utf8Src) == nullptr, "close source nul utf8");

    const std::u16string shortText = u"Short";
    const GuestUnicodeString shortStr = MakeShortUnicodeString(shortText);
    status = UZeroError;
    UText* sSrc = utext_openConstUnicodeString(nullptr, &shortStr, &status);
    Require(status == UZeroError && sSrc != nullptr, "open const UnicodeString for shared growth clone test");
    UText* sDeep = utext_clone_nid_postfix(nullptr, sSrc, 1, 0, &status);
    Require(status == UZeroError && sDeep != nullptr, "deep clone const UnicodeString");
    Require(utext_close(sSrc) == nullptr, "close const UnicodeString source");
    UText* sShallow = utext_clone_nid_postfix(nullptr, sDeep, 0, 0, &status);
    Require(status == UZeroError && sShallow != nullptr, "shallow clone before shared growth");

    const std::u16string bigRepl(64, u'M');
    status = UZeroError;
    Require(utext_replace_nid_postfix(sDeep, 0, 5, bigRepl.data(), static_cast<std::int32_t>(bigRepl.size()), &status) == 59 && status == UZeroError, "grow shared UnicodeString");

    status = UZeroError;
    UText* sShallow2 = utext_clone_nid_postfix(nullptr, sShallow, 0, 0, &status);
    Require(status == UZeroError && sShallow2 != nullptr, "shallow clone of stale shallow source succeeds");
    status = UZeroError;
    UText* sDeep2 = utext_clone_nid_postfix(nullptr, sShallow, 1, 0, &status);
    Require(status == UZeroError && sDeep2 != nullptr, "deep clone of stale shallow source succeeds");
    Require(utext_next32_nid_postfix(sShallow) == u'M', "stale shallow source remains usable after cloning");
    Require(utext_nativeLength_nid_postfix(sShallow) == 64, "stale shallow source reports grown length");
    Require(utext_next32_nid_postfix(sShallow2) == u'M', "new shallow clone reads grown buffer");
    Require(utext_nativeLength_nid_postfix(sDeep2) == 64, "new deep clone copied grown buffer");
    Require(utext_close(sDeep2) == nullptr, "close sDeep2");
    Require(utext_close(sShallow2) == nullptr, "close sShallow2");
    Require(utext_close(sShallow) == nullptr, "close sShallow");
    Require(utext_close(sDeep) == nullptr, "close sDeep");
}

void TestSetupExtraStorageProvenance() {
    std::uint8_t sentinelBuf[64];
    std::memset(sentinelBuf, 0xA5, sizeof(sentinelBuf));

    GuestUTextView forgedStack{};
    forgedStack.magic = UtextMagic;
    forgedStack.sizeOfStruct = UtextStructSize;
    forgedStack.pExtra = sentinelBuf;
    forgedStack.extraSize = 32;
    std::int32_t status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_setup(reinterpret_cast<UText*>(&forgedStack), 0, &status); }), "setup rejects forged stack pExtra");
    for (std::uint8_t byte : sentinelBuf) {
        Require(byte == 0xA5, "forged stack pExtra target memory untouched");
    }

    GuestUTextView forgedHeapExtra{};
    forgedHeapExtra.magic = UtextMagic;
    forgedHeapExtra.sizeOfStruct = UtextStructSize;
    forgedHeapExtra.flags = UtextExtraHeapAllocated;
    forgedHeapExtra.pExtra = sentinelBuf;
    forgedHeapExtra.extraSize = 16;
    const int freesBefore = CustomFrees;
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_setup(reinterpret_cast<UText*>(&forgedHeapExtra), 64, &status); }), "setup rejects forged UtextExtraHeapAllocated");
    Require(CustomFrees == freesBefore, "forged UtextExtraHeapAllocated never freed");

    status = UZeroError;
    UText* heap = utext_setup(nullptr, 16, &status);
    Require(status == UZeroError && heap != nullptr, "setup heap utext with 16 extra");
    auto* heapView = reinterpret_cast<GuestUTextView*>(heap);
    void* realExtra = heapView->pExtra;
    std::memset(realExtra, 0x5A, 16);

    heapView->pExtra = sentinelBuf;
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_setup(heap, 0, &status); }), "setup rejects tampered heap pExtra");
    for (std::uint8_t byte : sentinelBuf) {
        Require(byte == 0xA5, "tampered heap pExtra target untouched");
    }
    heapView->pExtra = realExtra;

    heapView->extraSize = 32;
    status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_setup(heap, 0, &status); }), "setup rejects tampered heap extraSize");
    heapView->extraSize = 16;

    status = UZeroError;
    Require(utext_setup(heap, 8, &status) == heap && status == UZeroError, "setup accepts authentic retained extra");
    for (int i = 0; i < 16; ++i) {
        Require(static_cast<const std::uint8_t*>(realExtra)[i] == 0, "authentic retained extra zeroed");
    }
    Require(utext_close(heap) == nullptr, "close heap utext after provenance test");

    GuestUTextView stackTracked{};
    stackTracked.magic = UtextMagic;
    stackTracked.sizeOfStruct = UtextStructSize;
    status = UZeroError;
    Require(utext_setup(reinterpret_cast<UText*>(&stackTracked), 32, &status) == reinterpret_cast<UText*>(&stackTracked) && status == UZeroError, "setup stack utext with heap extra");
    GuestUTextView byteCopy = stackTracked;
    byteCopy.pFuncs = nullptr;
    const int freesBeforeCopyClose = CustomFrees;
    Require(ThrowsGuestFault([&]() { utext_close(reinterpret_cast<UText*>(&byteCopy)); }), "close rejects byte-copied tracked extra");
    Require(CustomFrees == freesBeforeCopyClose, "byte-copied tracked extra not freed");
    void* trackedExtraPtr = stackTracked.pExtra;
    stackTracked.pExtra = sentinelBuf;
    Require(ThrowsGuestFault([&]() { utext_close(reinterpret_cast<UText*>(&stackTracked)); }), "close rejects tampered tracked extra");
    Require(CustomFrees == freesBeforeCopyClose, "tampered tracked extra not freed");
    stackTracked.pExtra = trackedExtraPtr;
    Require(utext_close(reinterpret_cast<UText*>(&stackTracked)) == reinterpret_cast<UText*>(&stackTracked), "close authentic tracked stack extra");

    status = UZeroError;
    UText* growHeap = utext_setup(nullptr, 16, &status);
    Require(status == UZeroError && growHeap != nullptr, "setup heap utext for growth failure test");
    status = UZeroError;
    Require(utext_setup(growHeap, 32, &status) == growHeap && status == UZeroError, "grow heap utext to separate extra");
    auto* growView = reinterpret_cast<GuestUTextView*>(growHeap);
    void* grownExtraPtr = growView->pExtra;
    Require((growView->flags & UtextExtraHeapAllocated) != 0 && growView->extraSize == 32, "grown extra tracked");
    const int freesBeforeFailedGrow = CustomFrees;
    FailAllocs = true;
    status = UZeroError;
    Require(utext_setup(growHeap, 64, &status) == growHeap && status == UMemoryAllocationError, "failed growth reports memory error");
    FailAllocs = false;
    Require((growView->flags & UtextOpen) != 0, "failed growth keeps UText open");
    Require(growView->pExtra == grownExtraPtr && growView->extraSize == 32, "failed growth keeps existing extra");
    Require(CustomFrees == freesBeforeFailedGrow, "failed growth does not prematurely free existing extra");
    Require(utext_close(growHeap) == nullptr, "close heap utext succeeds after failed growth");
    Require(CustomFrees == freesBeforeFailedGrow + 2, "close after failed growth frees both extra and heap UText");

#ifdef _WIN32
    const std::size_t roPageSize = 4096;
    void* roPage = VirtualAlloc(nullptr, roPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    Require(roPage != nullptr, "allocate page for read-only close test");
#else
    const std::size_t roPageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
    void* roPage = mmap(nullptr, roPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(roPage != MAP_FAILED, "map page for read-only close test");
#endif
    auto* roView = static_cast<GuestUTextView*>(roPage);
    std::memset(roView, 0, sizeof(GuestUTextView));
    roView->magic = UtextMagic;
    roView->sizeOfStruct = UtextStructSize;
    auto* roUt = reinterpret_cast<UText*>(roView);
    status = UZeroError;
    Require(utext_setup(roUt, 32, &status) == roUt && status == UZeroError, "setup ro-page utext with separate extra");
    void* roExtraPtr = roView->pExtra;
    const int freesBeforeRoClose = CustomFrees;
#ifdef _WIN32
    DWORD roOldProt = 0;
    Require(VirtualProtect(roPage, roPageSize, PAGE_READONLY, &roOldProt) != 0, "make close target read-only");
#else
    Require(mprotect(roPage, roPageSize, PROT_READ) == 0, "make close target read-only");
#endif
    Require(ThrowsGuestFault([&]() { utext_close(roUt); }), "close faults on read-only UText");
    Require(CustomFrees == freesBeforeRoClose, "read-only close does not free extra");
#ifdef _WIN32
    Require(VirtualProtect(roPage, roPageSize, PAGE_READWRITE, &roOldProt) != 0, "restore close target writable");
#else
    Require(mprotect(roPage, roPageSize, PROT_READ | PROT_WRITE) == 0, "restore close target writable");
#endif
    status = UZeroError;
    Require(utext_setup(roUt, 16, &status) == roUt && status == UZeroError, "setup reuses extra after failed read-only close");
    Require(roView->pExtra == roExtraPtr && roView->extraSize == 32, "extra pointer preserved after failed read-only close");
    Require(utext_close(roUt) == roUt, "close ro-page utext after restoring writability");
    Require(CustomFrees == freesBeforeRoClose + 1, "ro-page extra freed on valid close");
#ifdef _WIN32
    VirtualFree(roPage, 0, MEM_RELEASE);
#else
    munmap(roPage, roPageSize);
#endif

    status = UZeroError;
    UText* liveHeap = utext_setup(nullptr, 16, &status);
    Require(status == UZeroError && liveHeap != nullptr, "setup live heap utext for cross-alias check");
    GuestUTextView forgedTargetingHeap{};
    forgedTargetingHeap.magic = UtextMagic;
    forgedTargetingHeap.sizeOfStruct = UtextStructSize;
    forgedTargetingHeap.flags = UtextOpen | UtextExtraHeapAllocated;
    forgedTargetingHeap.pExtra = liveHeap;
    forgedTargetingHeap.extraSize = 16;
    const int freesBeforeAliasHeap = CustomFrees;
    Require(ThrowsGuestFault([&]() { utext_close(reinterpret_cast<UText*>(&forgedTargetingHeap)); }), "close rejects forged pExtra targeting live heap UText");
    Require(CustomFrees == freesBeforeAliasHeap, "live heap UText not freed by forged pExtra");

    GuestUTextView hostForExtra{};
    hostForExtra.magic = UtextMagic;
    hostForExtra.sizeOfStruct = UtextStructSize;
    status = UZeroError;
    Require(utext_setup(reinterpret_cast<UText*>(&hostForExtra), 160, &status) == reinterpret_cast<UText*>(&hostForExtra) && status == UZeroError, "setup utext with 160-byte extra");
    auto* forgedInsideExtra = static_cast<GuestUTextView*>(hostForExtra.pExtra);
    std::memset(forgedInsideExtra, 0, sizeof(GuestUTextView));
    forgedInsideExtra->magic = UtextMagic;
    forgedInsideExtra->sizeOfStruct = UtextStructSize;
    forgedInsideExtra->flags = UtextOpen | UtextHeapAllocated;
    const int freesBeforeAliasExtra = CustomFrees;
    Require(ThrowsGuestFault([&]() { utext_close(reinterpret_cast<UText*>(forgedInsideExtra)); }), "close rejects forged heap UText built at live extra buffer");
    Require(CustomFrees == freesBeforeAliasExtra, "live extra buffer not freed as forged heap UText");
    Require(utext_close(reinterpret_cast<UText*>(&hostForExtra)) == reinterpret_cast<UText*>(&hostForExtra), "close authentic hostForExtra");
    Require(utext_close(liveHeap) == nullptr, "close authentic liveHeap");
}

void TestCustomCallbackProvenance() {
    std::int32_t status = UZeroError;
    UText* ut = utext_setup(nullptr, 0, &status);
    Require(status == UZeroError && ut != nullptr, "setup custom for callback provenance");
    auto* view = reinterpret_cast<GuestUTextView*>(ut);

    CustomFuncs icuExportFuncs{};
    icuExportFuncs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    icuExportFuncs.nativeLength = reinterpret_cast<std::int64_t (APS5_VABI*)(UText*)>(&utext_close);
    view->pFuncs = &icuExportFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(ut); }), "custom callback into libSceIcu rejected");

    CustomFuncs hostCrtFuncs{};
    hostCrtFuncs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    hostCrtFuncs.nativeLength = reinterpret_cast<std::int64_t (APS5_VABI*)(UText*)>(&std::free);
    view->pFuncs = &hostCrtFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(ut); }), "custom callback into host C runtime rejected");

#ifdef _WIN32
    void* anonExec = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Require(anonExec != nullptr, "allocate anonymous executable page");
    static_cast<std::uint8_t*>(anonExec)[0] = 0xC3;
    DWORD oldProt = 0;
    Require(VirtualProtect(anonExec, 4096, PAGE_EXECUTE_READ, &oldProt) != 0, "protect anonymous executable page");
#else
    const std::size_t execPageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE) > 0 ? sysconf(_SC_PAGESIZE) : 4096);
    void* anonExec = mmap(nullptr, execPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(anonExec != MAP_FAILED, "map anonymous executable page");
    static_cast<std::uint8_t*>(anonExec)[0] = 0xC3;
    Require(mprotect(anonExec, execPageSize, PROT_READ | PROT_EXEC) == 0, "protect anonymous executable page");
#endif
    CustomFuncs anonExecFuncs{};
    anonExecFuncs.tableSize = static_cast<std::int32_t>(sizeof(CustomFuncs));
    anonExecFuncs.nativeLength = reinterpret_cast<std::int64_t (APS5_VABI*)(UText*)>(anonExec);
    view->pFuncs = &anonExecFuncs;
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(ut); }), "custom callback into anonymous executable mapping rejected");

    view->pFuncs = nullptr;
    Require(utext_close(ut) == nullptr, "close custom provenance utext");
#ifdef _WIN32
    VirtualFree(anonExec, 0, MEM_RELEASE);
#else
    munmap(anonExec, execPageSize);
#endif
}

void TestGuestFaultsAndErrno() {
    SetUpPages();
    auto* badPtr = GuardAddress();
    auto* badStatus = static_cast<std::int32_t*>(badPtr);
    auto* badUt = static_cast<UText*>(badPtr);
    auto* badChars = static_cast<const char*>(badPtr);
    auto* badUChars = static_cast<char16_t*>(badPtr);

    errno = EIO;
    Require(ThrowsGuestFault([&]() { utext_setup(nullptr, 0, badStatus); }), "utext_setup bad status faults");
    Require(errno == EIO, "errno preserved after setup fault");

    std::int32_t status = UZeroError;
    Require(ThrowsGuestFault([&]() { utext_setup(badUt, 0, &status); }), "utext_setup bad ut faults");
    Require(ThrowsGuestFault([&]() { utext_close(badUt); }), "utext_close bad ut faults");
    Require(ThrowsGuestFault([&]() { utext_openUTF8_nid_postfix(nullptr, badChars, 4, &status); }), "utext_openUTF8 bad src faults");
    Require(ThrowsGuestFault([&]() { utext_openUTF8_nid_postfix(nullptr, "abc", 3, badStatus); }), "utext_openUTF8 bad status faults");
    Require(ThrowsGuestFault([&]() { utext_openUChars(nullptr, badUChars, 2, &status); }), "utext_openUChars bad src faults");
    Require(ThrowsGuestFault([&]() { utext_openConstUnicodeString(nullptr, badPtr, &status); }), "utext_openConstUnicodeString bad s faults");
    Require(ThrowsGuestFault([&]() { utext_nativeLength_nid_postfix(badUt); }), "utext_nativeLength bad ut faults");
    Require(ThrowsGuestFault([&]() { utext_next32_nid_postfix(badUt); }), "utext_next32 bad ut faults");
    Require(ThrowsGuestFault([&]() { utext_getNativeIndex_nid_postfix(badUt); }), "utext_getNativeIndex bad ut faults");
    Require(ThrowsGuestFault([&]() { utext_equals_nid_postfix(badUt, badUt); }), "utext_equals bad ut faults");

    status = UZeroError;
    UText* ut = utext_openUTF8_nid_postfix(nullptr, "hello", 5, &status);
    Require(status == UZeroError && ut != nullptr, "open utf8 for extract fault");
    Require(ThrowsGuestFault([&]() { utext_extract_nid_postfix(ut, 0, 5, badUChars, 5, &status); }), "utext_extract bad dest faults");
    Require(errno == EIO, "errno preserved after extract fault");
    Require(utext_close(ut) == nullptr, "close utf8 after fault test");

    TearDownPages();
}

} // namespace

int main() {
    try {
        std::int32_t initStatus = UZeroError;
        u_setMemoryFunctions_nid_postfix(nullptr, CustomAlloc, CustomRealloc, CustomFree, &initStatus);
        Require(initStatus == UZeroError, "install test memory functions");
        TestSetup();
        TestUtf8();
        TestUChars();
        TestConstUnicodeString();
        TestCustomProvider();
        TestHandleForgeryAndDispatchAuthority();
        TestTamperedFlagsAndWritePermissions();
        TestOutOfRangeCursorOffsets();
        TestPageBoundaryUtf8DeepClone();
        TestDeepCloneChunkIndependence();
        TestShallowOfDeepCloneLifetimes();
        TestSetupResetAndStaleRegistration();
        TestClonePreservesSourceState();
        TestSetupExtraStorageProvenance();
        TestCustomCallbackProvenance();
        TestGuestFaultsAndErrno();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
