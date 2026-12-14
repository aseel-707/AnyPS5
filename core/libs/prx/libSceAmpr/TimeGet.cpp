#include "prx/libSceAmpr/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestLocale.hpp"
#include "prx/libc/include/GuestTime.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
extern std::uint64_t _ZNSt5ctypeIcE2idE_nid_postfix;
extern std::int32_t _ZNSt6locale2id7_Id_cntE_nid_postfix;
}

namespace {

constexpr std::size_t StreambufUnderflowSlot = 7;
constexpr std::size_t StreambufUflowSlot = 8;
constexpr std::int32_t IosEofBit = 0x1;
constexpr std::int32_t IosFailBit = 0x2;
constexpr short CtypeDigitMask = 0x20;
constexpr short CtypeSpaceMask = 0x44;
constexpr std::int32_t DateOrderNoOrder = 0;
constexpr std::int32_t DateOrderDmy = 1;
constexpr std::int32_t DateOrderMdy = 2;
constexpr std::int32_t DateOrderYmd = 3;
constexpr std::int32_t DateOrderYdm = 4;
constexpr std::size_t TimeCategoryMask = 5;

constexpr char kCharDays[] = ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday";
constexpr char kCharMonths[] = ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July:Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";
constexpr char kCharAmPm[] = ":AM:am:PM:pm";

struct GuestTimeGetCharFacet {
    GuestLocale::Facet base;
    const char* days;
    const char* months;
    const char* amPm;
    std::int32_t dateOrder;
    std::uint32_t reserved;
};

static_assert(offsetof(GuestTimeGetCharFacet, days) == 0x10);
static_assert(offsetof(GuestTimeGetCharFacet, months) == 0x18);
static_assert(offsetof(GuestTimeGetCharFacet, amPm) == 0x20);
static_assert(offsetof(GuestTimeGetCharFacet, dateOrder) == 0x28);
static_assert(sizeof(GuestTimeGetCharFacet) == 0x30);

struct ErrnoGuard {
    int saved{errno};
    ~ErrnoGuard() { errno = saved; }
};

struct GuestWriteScope {
    ErrnoGuard savedErrno;
    GuestArena::HostWrite write;
    bool ok = false;

    GuestWriteScope(void* address, std::size_t size) : write(address, size) {
        ok = address != nullptr && write.Open() && GuestWritable_nid_no_patch(address, size);
    }
};

void CopyIn(void* destination, const void* source, std::size_t bytes, const char* caller, const char* what) {
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(destination, source, bytes)) {
        throw std::invalid_argument(std::string(caller) + ": unreadable " + what);
    }
}

void CopyOut(void* destination, const void* source, std::size_t bytes, const char* caller, const char* what) {
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(destination, source, bytes)) {
        throw std::invalid_argument(std::string(caller) + ": unwritable " + what);
    }
}

template<typename TValue>
TValue Load(const void* source, const char* caller, const char* what) {
    TValue value{};
    CopyIn(&value, source, sizeof(value), caller, what);
    return value;
}

template<typename TValue>
void Store(void* destination, const TValue& value, const char* caller, const char* what) {
    CopyOut(destination, &value, sizeof(value), caller, what);
}

template<typename TValue>
bool TryLoad(const void* source, TValue& value) {
    const ErrnoGuard guard;
    return GuestCopyIn_nid_no_patch(&value, source, sizeof(value));
}

std::int32_t OrState(std::int32_t* state, std::int32_t bits, const char* caller) {
    const std::int32_t value = Load<std::int32_t>(state, caller, "state") | bits;
    Store(state, value, caller, "state");
    return value;
}

class GuestCharRange {
public:
    GuestCharRange(const char* first, std::size_t count, const char* caller, const char* what)
        : first(first), count(count), caller(caller), what(what) {}

    GuestCharRange(const GuestCharRange&) = delete;
    GuestCharRange& operator=(const GuestCharRange&) = delete;

    char operator[](std::size_t index) {
        if (index - start >= size) Fill(index);
        return buffer[index - start];
    }

private:
    void Fill(std::size_t index) {
        const auto address = reinterpret_cast<std::uintptr_t>(first) + index;
        const std::size_t toPageEnd = 4096u - address % 4096u;
        const std::size_t length = std::min({count - index, buffer.size(), std::max<std::size_t>(toPageEnd, 1u)});
        CopyIn(buffer.data(), first + index, length, caller, what);
        start = index;
        size = length;
    }

    std::array<char, 256> buffer{};
    const char* first;
    std::size_t count;
    const char* caller;
    const char* what;
    std::size_t start = 0;
    std::size_t size = 0;
};

const GuestLocale::TimeGetVtable* LoadTimeGetVtable(const GuestLocale::Facet* self, const char* caller) {
    return Load<const GuestLocale::TimeGetVtable*>(self, caller, "facet vtable");
}

template<typename TSlot>
TSlot LoadTimeGetSlot(const GuestLocale::TimeGetVtable* vtable, TSlot GuestLocale::TimeGetVtable::*slot, const char* caller) {
    if (vtable == nullptr) GuestFault_nid_no_patch(caller);
    const TSlot function = Load<TSlot>(&(vtable->*slot), caller, "facet vtable");
    if (function == nullptr) GuestFault_nid_no_patch(caller);
    return function;
}

std::vector<char> CopyFacetTable(const char* table, const char* caller) {
    if (table == nullptr) GuestFault_nid_no_patch(caller);
    GuestCharRange source(table, SIZE_MAX, caller, "facet table");
    std::vector<char> copy;
    for (std::size_t index = 0;; ++index) {
        copy.push_back(source[index]);
        if (copy.back() == '\0') return copy;
    }
}

GuestLocale::Streambuf* IteratorBuffer(const GuestLocale::InputIterator& it) {
    return reinterpret_cast<GuestLocale::Streambuf*>(it.words[0]);
}

bool IteratorGot(const GuestLocale::InputIterator& it) {
    return (it.words[1] & 0xffu) != 0;
}

char IteratorValue(const GuestLocale::InputIterator& it) {
    return static_cast<char>(static_cast<unsigned char>((it.words[1] >> 8) & 0xffu));
}

void SetIteratorEof(GuestLocale::InputIterator& it) {
    it.words[0] = 0;
    it.words[1] = 0;
}

void SetIteratorCached(GuestLocale::InputIterator& it, char value) {
    it.words[1] = 1ull | (static_cast<std::uint64_t>(static_cast<unsigned char>(value)) << 8);
}

char** StreambufGetNext(GuestLocale::Streambuf* buffer) {
    const void* raw = nullptr;
    if (!TryLoad(&buffer->reserved[6], raw)) return nullptr;
    return reinterpret_cast<char**>(const_cast<void*>(raw));
}

char** StreambufGetEnd(GuestLocale::Streambuf* buffer) {
    const void* raw = nullptr;
    if (!TryLoad(&buffer->reservedCounts[2], raw)) return nullptr;
    return reinterpret_cast<char**>(const_cast<void*>(raw));
}

int CallStreambufVirtual(GuestLocale::Streambuf* buffer, std::size_t slot) {
    const GuestLocale::StreambufVtable* vtable = nullptr;
    if (!TryLoad(&buffer->vtable, vtable) || vtable == nullptr) return -1;
    std::uintptr_t entry = 0;
    if (!TryLoad(reinterpret_cast<const std::uintptr_t*>(vtable) + slot, entry) || entry == 0) return -1;
    using VirtualGet = int (APS5_VABI*)(GuestLocale::Streambuf*);
    return reinterpret_cast<VirtualGet>(entry)(buffer);
}

char Peek(GuestLocale::InputIterator& it) {
    if (IteratorGot(it)) return IteratorValue(it);
    GuestLocale::Streambuf* buffer = IteratorBuffer(it);
    if (buffer == nullptr) {
        SetIteratorEof(it);
        return '\0';
    }
    char** getNext = StreambufGetNext(buffer);
    char** getEnd = StreambufGetEnd(buffer);
    char* nextPtr = nullptr;
    char* endPtr = nullptr;
    if (getNext != nullptr && getEnd != nullptr && TryLoad(getNext, nextPtr) && TryLoad(getEnd, endPtr) &&
        nextPtr != nullptr && endPtr != nullptr && endPtr > nextPtr) {
        char value = '\0';
        if (TryLoad(nextPtr, value)) {
            SetIteratorCached(it, value);
            return value;
        }
    }
    const int ch = CallStreambufVirtual(buffer, StreambufUnderflowSlot);
    if (ch == -1) {
        SetIteratorEof(it);
        return '\0';
    }
    const char value = static_cast<char>(ch);
    SetIteratorCached(it, value);
    return value;
}

void Inc(GuestLocale::InputIterator& it) {
    GuestLocale::Streambuf* buffer = IteratorBuffer(it);
    if (buffer == nullptr) return;
    char** getNext = StreambufGetNext(buffer);
    char** getEnd = StreambufGetEnd(buffer);
    char* nextPtr = nullptr;
    char* endPtr = nullptr;
    if (getNext != nullptr && getEnd != nullptr && TryLoad(getNext, nextPtr) && TryLoad(getEnd, endPtr) &&
        nextPtr != nullptr && endPtr != nullptr && endPtr > nextPtr) {
        char* updated = nextPtr + 1;
        Store(getNext, updated, "Inc", "streambuf cursor");
        it.words[1] = 0;
        return;
    }
    if (CallStreambufVirtual(buffer, StreambufUflowSlot) == -1) {
        SetIteratorEof(it);
    } else {
        it.words[1] = 0;
    }
}

bool Equal(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last) {
    if (!IteratorGot(first)) Peek(first);
    if (!IteratorGot(last)) Peek(last);
    return (IteratorBuffer(first) == nullptr) == (IteratorBuffer(last) == nullptr);
}

std::uint64_t EnsureFacetId(std::uint64_t& id) {
    std::atomic_ref<std::uint64_t> slot(id);
    if (slot.load() == 0) {
        _Locksyslock_nid_postfix();
        if (slot.load() == 0) slot.store(static_cast<std::uint64_t>(++_ZNSt6locale2id7_Id_cntE_nid_postfix));
        _Unlocksyslock_nid_postfix();
    }
    return slot.load();
}

const GuestLocale::Facet* FindCtypeFacet(const GuestLocale::IosBase* stream, GuestLocale::GlobalLocaleHold& hold) {
    const std::uint64_t index = EnsureFacetId(_ZNSt5ctypeIcE2idE_nid_postfix);
    if (stream == nullptr) return nullptr;
    GuestLocale::Implementation** localeSlot = nullptr;
    if (!TryLoad(&stream->locale, localeSlot) || localeSlot == nullptr) return nullptr;
    const GuestLocale::Implementation* locale = nullptr;
    if (!TryLoad(localeSlot, locale) || locale == nullptr) return nullptr;
    GuestLocale::Implementation localLocale{};
    if (!TryLoad(locale, localLocale)) return nullptr;
    const GuestLocale::Facet* facet = nullptr;
    if (index < localLocale.facetCount && localLocale.facets != nullptr) {
        TryLoad(localLocale.facets + index, facet);
    }
    if (facet != nullptr || !localLocale.transparent) return facet;
    return hold.Find(index);
}

bool CtypeIs(const GuestLocale::Facet* ctype, short mask, char ch) {
    if (ctype != nullptr) {
        const std::int16_t* table = nullptr;
        const auto* ct = reinterpret_cast<const GuestLocale::CtypeFacet*>(ctype);
        if (TryLoad(&ct->classification, table) && table != nullptr) {
            std::int16_t entry = 0;
            if (TryLoad(table + static_cast<unsigned char>(ch), entry)) {
                return (entry & mask) != 0;
            }
        }
    }
    return (_Getpctype_nid_postfix()[static_cast<unsigned char>(ch)] & mask) != 0;
}

char CtypeNarrow(const GuestLocale::Facet* ctype, char ch, char fallback) {
    if (ctype != nullptr) {
        const GuestLocale::FacetVtable* baseVtable = nullptr;
        if (TryLoad(&ctype->vtable, baseVtable) && baseVtable != nullptr) {
            const auto* vt = reinterpret_cast<const GuestLocale::CtypeVtable*>(baseVtable);
            char (APS5_VABI *narrowFn)(const GuestLocale::Facet*, char, char) = nullptr;
            if (TryLoad(&vt->narrow, narrowFn) && narrowFn != nullptr) {
                return narrowFn(ctype, ch, fallback);
            }
        }
    }
    return ch;
}

char CtypeToLower(const GuestLocale::Facet* ctype, char ch) {
    if (ctype != nullptr) {
        const GuestLocale::FacetVtable* baseVtable = nullptr;
        if (TryLoad(&ctype->vtable, baseVtable) && baseVtable != nullptr) {
            const auto* vt = reinterpret_cast<const GuestLocale::CtypeVtable*>(baseVtable);
            const void* method = nullptr;
            if (TryLoad(&vt->caseMethods[0], method) && method != nullptr) {
                using DoToLower = char (APS5_VABI*)(const GuestLocale::Facet*, char);
                return reinterpret_cast<DoToLower>(const_cast<void*>(method))(ctype, ch);
            }
        }
        const std::int16_t* lowerTable = nullptr;
        const auto* ct = reinterpret_cast<const GuestLocale::CtypeFacet*>(ctype);
        if (TryLoad(&ct->lower, lowerTable) && lowerTable != nullptr) {
            std::int16_t mapped = 0;
            if (TryLoad(lowerTable + static_cast<unsigned char>(ch), mapped)) {
                return static_cast<char>(mapped);
            }
        }
    }
    return static_cast<char>(_Getptolower_nid_postfix()[static_cast<unsigned char>(ch)]);
}

std::int32_t GetInt(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last, int lo, int hi, int& val, int& digitsRead, const GuestLocale::Facet* ctype) {
    int hiDigits = 1;
    if (hi >= 10) {
        for (int limit = hi; limit >= 10; limit /= 10) ++hiDigits;
    }
    char ac[32];
    char* ptr = ac;
    digitsRead = 0;

    while (!Equal(first, last) && digitsRead < hiDigits && CtypeIs(ctype, CtypeSpaceMask, Peek(first))) {
        Inc(first);
        ++digitsRead;
    }

    if (!Equal(first, last) && digitsRead < hiDigits) {
        const char sign = CtypeNarrow(ctype, Peek(first), '\0');
        if (sign == '+' || sign == '-') {
            *ptr++ = sign;
            Inc(first);
        }
    }

    while (!Equal(first, last) && digitsRead < hiDigits && CtypeNarrow(ctype, Peek(first), '\0') == '0') {
        Inc(first);
        ++digitsRead;
    }

    if (digitsRead > 0) *ptr++ = '0';

    char* const endLimit = &ac[sizeof(ac) - 1];
    while (!Equal(first, last) && digitsRead < hiDigits) {
        const char ch = CtypeNarrow(ctype, Peek(first), '\0');
        if (ch < '0' || ch > '9') break;
        if (ptr < endLimit) *ptr++ = ch;
        ++digitsRead;
        Inc(first);
    }

    if (digitsRead == 0) ptr = ac;

    *ptr = '\0';
    char* endPtr = nullptr;
    int errnoVal = 0;
    const std::int64_t ans = _Stolx_nid_postfix(ac, &endPtr, 10, &errnoVal);
    std::int32_t state = 0;
    if (Equal(first, last)) state |= IosEofBit;
    if (endPtr == ac || errnoVal != 0 || ans < lo || ans > hi) {
        state |= IosFailBit;
    } else {
        val = static_cast<int>(ans);
    }
    return state;
}

char FoldAscii(char ch) {
    const auto u = static_cast<unsigned char>(ch);
    if (u >= 'A' && u <= 'Z') return static_cast<char>(u + ('a' - 'A'));
    return ch;
}

int GetLocaleText(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last, const char* ptr) {
    if (IteratorBuffer(first) == nullptr) return -2;
    const char sep = ptr[0];
    if (sep == '\0') return -2;
    std::vector<std::size_t> fieldStarts;
    for (std::size_t off = 0; ptr[off] != '\0'; ++off) {
        if (ptr[off] == sep) fieldStarts.push_back(off);
    }
    const std::size_t numFields = fieldStarts.size();
    if (numFields == 0) return -2;

    std::string skip(numFields, '\0');
    int ans = -2;
    for (std::size_t col = 1; col < 128; ++col) {
        bool prefix = false;
        for (std::size_t field = 0; field < numFields; ++field) {
            if (skip[field] != '\0') continue;
            const char tableChar = ptr[fieldStarts[field] + col];
            if (tableChar == sep || tableChar == '\0') {
                skip[field] = static_cast<char>(col);
                ans = static_cast<int>(field);
            } else if (Equal(first, last) || FoldAscii(tableChar) != FoldAscii(Peek(first))) {
                skip[field] = static_cast<char>(col);
            } else {
                prefix = true;
            }
        }
        if (!prefix || Equal(first, last)) break;
        Inc(first);
        ans = -1;
    }
    return ans;
}

std::int32_t GetTimeField(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last, int lo, int hi, int* field, int& digitsRead, const GuestLocale::Facet* ctype, const char* caller) {
    int value = 0;
    const std::int32_t result = GetInt(first, last, lo, hi, value, digitsRead, ctype);
    if ((result & IosFailBit) == 0) Store(field, value, caller, "time");
    return result;
}

void SkipDateSeparator(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last, const GuestLocale::Facet* ctype) {
    while (!Equal(first, last) && CtypeIs(ctype, CtypeSpaceMask, Peek(first))) Inc(first);
    if (!Equal(first, last)) {
        const char ch = CtypeNarrow(ctype, Peek(first), '\0');
        if (ch == ':' || ch == ',' || ch == '/') Inc(first);
    }
    while (!Equal(first, last) && CtypeIs(ctype, CtypeSpaceMask, Peek(first))) Inc(first);
}

void ParseDateMonth(GuestLocale::InputIterator& first, GuestLocale::InputIterator& last, std::int32_t* state, GuestTm* time, const GuestLocale::Facet* ctype, const char* caller) {
    int dummyDigits = 0;
    int month = 0;
    const std::int32_t result = GetInt(first, last, 1, 12, month, dummyDigits, ctype);
    OrState(state, result, caller);
    if ((result & IosFailBit) == 0) Store(&time->tm_mon, month - 1, caller, "time");
}

GuestLocale::InputIterator DoGetFmt(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase* stream, std::int32_t* state, GuestTm* time, const char* fmtfirst, const char* caller) {
    if (self == nullptr || state == nullptr || time == nullptr || fmtfirst == nullptr) GuestFault_nid_no_patch(caller);
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    const auto* vtable = LoadTimeGetVtable(self, caller);

    for (std::size_t index = 0; fmtfirst[index] != '\0'; ++index) {
        if (Equal(first, last)) {
            OrState(state, IosFailBit, caller);
            break;
        }
        const char character = fmtfirst[index];
        if (character == '%') {
            if (fmtfirst[++index] == '\0') {
                OrState(state, IosFailBit, caller);
                break;
            }
            first = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::get, caller)(self, first, last, stream, state, time, fmtfirst[index], '\0');
            if ((Load<std::int32_t>(state, caller, "state") & IosFailBit) != 0) break;
        } else if (character == ' ') {
            while (!Equal(first, last) && CtypeIs(ctype, CtypeSpaceMask, Peek(first))) Inc(first);
        } else if (CtypeNarrow(ctype, Peek(first), '\0') != character) {
            OrState(state, IosFailBit, caller);
            break;
        } else {
            Inc(first);
        }
    }
    if (Equal(first, last)) OrState(state, IosEofBit, caller);
    return first;
}

extern const GuestLocale::TimeGetVtable g_charTimeGetVtable;

const char* CharFieldTable(const GuestLocale::Facet* self, const char* GuestTimeGetCharFacet::*field, const char* fallback, const char* caller) {
    if (self != nullptr && LoadTimeGetVtable(self, caller) == &g_charTimeGetVtable) {
        return Load<const char*>(&(reinterpret_cast<const GuestTimeGetCharFacet*>(self)->*field), caller, "facet");
    }
    return fallback;
}

void APS5_VABI TimeGetDestroy_nid_no_patch(GuestLocale::Facet* self) {
    if (self == nullptr) GuestFault_nid_no_patch(__func__);
}

void APS5_VABI TimeGetDelete_nid_no_patch(GuestLocale::Facet* self) {
    if (self == nullptr) GuestFault_nid_no_patch(__func__);
    _ZdlPv_nid_postfix(self);
}

void APS5_VABI TimeGetRetain_nid_no_patch(GuestLocale::Facet* self) {
    if (self == nullptr) GuestFault_nid_no_patch(__func__);
    auto* refAddress = &self->references;
    if (reinterpret_cast<std::uintptr_t>(refAddress) % alignof(std::uint32_t) != 0) GuestFault_nid_no_patch(__func__);
    const GuestWriteScope write(refAddress, sizeof(std::uint32_t));
    if (!write.ok) GuestFault_nid_no_patch(__func__);
    std::atomic_ref<std::uint32_t>(*refAddress).fetch_add(1);
}

GuestLocale::Facet* APS5_VABI TimeGetRelease_nid_no_patch(GuestLocale::Facet* self) {
    if (self == nullptr) GuestFault_nid_no_patch(__func__);
    auto* refAddress = &self->references;
    if (reinterpret_cast<std::uintptr_t>(refAddress) % alignof(std::uint32_t) != 0) GuestFault_nid_no_patch(__func__);
    const GuestWriteScope write(refAddress, sizeof(std::uint32_t));
    if (!write.ok) GuestFault_nid_no_patch(__func__);
    return std::atomic_ref<std::uint32_t>(*refAddress).fetch_sub(1) == 1 ? self : nullptr;
}

std::int32_t APS5_VABI TimeGetDateOrder_nid_no_patch(const GuestLocale::Facet* self) {
    if (self == nullptr) GuestFault_nid_no_patch(__func__);
    return Load<std::int32_t>(reinterpret_cast<const std::byte*>(self) + offsetof(GuestTimeGetCharFacet, dateOrder), __func__, "facet");
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGetTime_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase* stream, std::int32_t* state, GuestTm* time) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    int dummyDigits = 0;
    std::int32_t current = GetTimeField(first, last, 0, 23, &time->tm_hour, dummyDigits, ctype, __func__);
    current |= Load<std::int32_t>(state, __func__, "state");

    if (current != 0 || CtypeNarrow(ctype, Peek(first), '\0') != ':') {
        current |= IosFailBit;
    } else {
        Inc(first);
        current |= GetTimeField(first, last, 0, 59, &time->tm_min, dummyDigits, ctype, __func__);
    }

    if (current != 0 || CtypeNarrow(ctype, Peek(first), '\0') != ':') {
        current |= IosFailBit;
    } else {
        Inc(first);
        current |= GetTimeField(first, last, 0, 60, &time->tm_sec, dummyDigits, ctype, __func__);
    }

    Store(state, current, __func__, "state");
    return first;
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGetDate_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase* stream, std::int32_t* state, GuestTm* time) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    const auto* vtable = LoadTimeGetVtable(self, __func__);
    const auto dateOrder = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::dateOrder, __func__);
    const auto getMonthname = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::getMonthname, __func__);
    const auto getYear = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::getYear, __func__);
    int dummyDigits = 0;
    std::int32_t dorder = dateOrder(self);
    if (dorder == DateOrderNoOrder) dorder = DateOrderMdy;

    if (!Equal(first, last)) {
        if (!CtypeIs(ctype, CtypeDigitMask, Peek(first))) {
            first = getMonthname(self, first, last, stream, state, time);
            dorder = DateOrderMdy;
        } else if (dorder == DateOrderMdy) {
            ParseDateMonth(first, last, state, time, ctype, __func__);
        } else if (dorder == DateOrderDmy) {
            OrState(state, GetTimeField(first, last, 1, 31, &time->tm_mday, dummyDigits, ctype, __func__), __func__);
        } else {
            first = getYear(self, first, last, stream, state, time);
        }
    }

    SkipDateSeparator(first, last, ctype);

    if (!Equal(first, last)) {
        if (!CtypeIs(ctype, CtypeDigitMask, Peek(first))) {
            if (dorder == DateOrderMdy) {
                OrState(state, IosFailBit, __func__);
            } else {
                first = getMonthname(self, first, last, stream, state, time);
                if (dorder == DateOrderYdm) dorder = DateOrderYmd;
            }
        } else if (dorder == DateOrderDmy || dorder == DateOrderYmd) {
            ParseDateMonth(first, last, state, time, ctype, __func__);
        } else {
            OrState(state, GetTimeField(first, last, 1, 31, &time->tm_mday, dummyDigits, ctype, __func__), __func__);
        }
    }

    SkipDateSeparator(first, last, ctype);

    if (Equal(first, last)) {
        OrState(state, IosFailBit, __func__);
    } else if (!CtypeIs(ctype, CtypeDigitMask, Peek(first))) {
        if (dorder != DateOrderYdm) {
            OrState(state, IosFailBit, __func__);
        } else {
            first = getMonthname(self, first, last, stream, state, time);
        }
    } else if (dorder == DateOrderYdm) {
        ParseDateMonth(first, last, state, time, ctype, __func__);
    } else if (dorder == DateOrderYmd) {
        OrState(state, GetTimeField(first, last, 1, 31, &time->tm_mday, dummyDigits, ctype, __func__), __func__);
    } else {
        first = getYear(self, first, last, stream, state, time);
    }

    if (Equal(first, last)) OrState(state, IosEofBit, __func__);
    return first;
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGetWeekday_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase*, std::int32_t* state, GuestTm* time) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    const std::vector<char> names = CopyFacetTable(CharFieldTable(self, &GuestTimeGetCharFacet::days, kCharDays, __func__), __func__);
    const int num = GetLocaleText(first, last, names.data());
    if (num < 0) {
        OrState(state, IosFailBit, __func__);
    } else {
        Store(&time->tm_wday, num >> 1, __func__, "time");
    }
    return first;
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGetMonthname_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase*, std::int32_t* state, GuestTm* time) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    const std::vector<char> names = CopyFacetTable(CharFieldTable(self, &GuestTimeGetCharFacet::months, kCharMonths, __func__), __func__);
    const int num = GetLocaleText(first, last, names.data());
    if (num < 0) {
        OrState(state, IosFailBit, __func__);
    } else {
        Store(&time->tm_mon, num >> 1, __func__, "time");
    }
    return first;
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGetYear_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase* stream, std::int32_t* state, GuestTm* time) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    int ans = 0;
    int digitsRead = 0;
    const std::int32_t res = GetInt(first, last, 0, 9999, ans, digitsRead, ctype);
    OrState(state, res, __func__);
    if ((res & IosFailBit) == 0) {
        Store(&time->tm_year, digitsRead <= 2 ? (ans < 69 ? ans + 100 : ans) : (ans - 1900), __func__, "time");
    }
    return first;
}

GuestLocale::InputIterator APS5_VABI TimeGetDoGet_nid_no_patch(const GuestLocale::Facet* self, GuestLocale::InputIterator first, GuestLocale::InputIterator last, GuestLocale::IosBase* stream, std::int32_t* state, GuestTm* time, char specifier, char) {
    if (self == nullptr || state == nullptr || time == nullptr) GuestFault_nid_no_patch(__func__);
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    const auto* vtable = LoadTimeGetVtable(self, __func__);
    int ans = 0;
    int dummyDigits = 0;
    Store(state, std::int32_t{0}, __func__, "state");

    switch (specifier) {
    case 'a':
    case 'A':
        first = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::getWeekday, __func__)(self, first, last, stream, state, time);
        break;
    case 'b':
    case 'B':
    case 'h':
        first = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::getMonthname, __func__)(self, first, last, stream, state, time);
        break;
    case 'c':
        first = DoGetFmt(self, first, last, stream, state, time, "%a %b %e %T %Y", __func__);
        break;
    case 'C':
        if ((OrState(state, GetInt(first, last, 0, 99, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_year, ans * 100 - 1900, __func__, "time");
        }
        break;
    case 'd':
    case 'e':
        OrState(state, GetTimeField(first, last, 1, 31, &time->tm_mday, dummyDigits, ctype, __func__), __func__);
        break;
    case 'D':
    case 'x':
        first = DoGetFmt(self, first, last, stream, state, time, "%m / %d / %y", __func__);
        break;
    case 'H':
        OrState(state, GetTimeField(first, last, 0, 23, &time->tm_hour, dummyDigits, ctype, __func__), __func__);
        break;
    case 'I':
        if ((OrState(state, GetInt(first, last, 1, 12, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_hour, ans == 12 ? 0 : ans, __func__, "time");
        }
        break;
    case 'j':
        if ((OrState(state, GetInt(first, last, 1, 366, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_yday, ans - 1, __func__, "time");
        }
        break;
    case 'm':
        if ((OrState(state, GetInt(first, last, 1, 12, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_mon, ans - 1, __func__, "time");
        }
        break;
    case 'M':
        OrState(state, GetTimeField(first, last, 0, 59, &time->tm_min, dummyDigits, ctype, __func__), __func__);
        break;
    case 'n':
    case 't':
        first = DoGetFmt(self, first, last, stream, state, time, " ", __func__);
        break;
    case 'p': {
        const std::vector<char> amPm = CopyFacetTable(CharFieldTable(self, &GuestTimeGetCharFacet::amPm, kCharAmPm, __func__), __func__);
        ans = GetLocaleText(first, last, amPm.data());
        if (ans < 0) {
            OrState(state, IosFailBit, __func__);
        } else if (ans > 1) {
            Store(&time->tm_hour, Load<int>(&time->tm_hour, __func__, "time") + 12, __func__, "time");
        }
        break;
    }
    case 'r':
        first = DoGetFmt(self, first, last, stream, state, time, "%I : %M : %S %p", __func__);
        break;
    case 'R':
        first = DoGetFmt(self, first, last, stream, state, time, "%H : %M", __func__);
        break;
    case 'S':
        OrState(state, GetTimeField(first, last, 0, 60, &time->tm_sec, dummyDigits, ctype, __func__), __func__);
        break;
    case 'T':
    case 'X':
        first = DoGetFmt(self, first, last, stream, state, time, "%H : %M : %S", __func__);
        break;
    case 'U':
    case 'W':
        OrState(state, GetTimeField(first, last, 0, 53, &time->tm_yday, dummyDigits, ctype, __func__), __func__);
        break;
    case 'w':
        OrState(state, GetTimeField(first, last, 0, 6, &time->tm_wday, dummyDigits, ctype, __func__), __func__);
        break;
    case 'y':
        if ((OrState(state, GetInt(first, last, 0, 99, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_year, ans < 69 ? ans + 100 : ans, __func__, "time");
        }
        break;
    case 'Y':
        if ((OrState(state, GetInt(first, last, 0, 9999, ans, dummyDigits, ctype), __func__) & IosFailBit) == 0) {
            Store(&time->tm_year, ans - 1900, __func__, "time");
        }
        break;
    case '%':
        if (Equal(first, last) || CtypeNarrow(ctype, Peek(first), '\0') != '%') {
            OrState(state, IosFailBit, __func__);
        } else {
            Inc(first);
        }
        break;
    default:
        OrState(state, IosFailBit, __func__);
        break;
    }

    if (Equal(first, last)) OrState(state, IosEofBit, __func__);
    return first;
}

const GuestLocale::TimeGetVtable g_charTimeGetVtable{
    {TimeGetDestroy_nid_no_patch, TimeGetDelete_nid_no_patch, TimeGetRetain_nid_no_patch, TimeGetRelease_nid_no_patch},
    TimeGetDateOrder_nid_no_patch,
    TimeGetDoGetTime_nid_no_patch,
    TimeGetDoGetDate_nid_no_patch,
    TimeGetDoGetWeekday_nid_no_patch,
    TimeGetDoGetMonthname_nid_no_patch,
    TimeGetDoGetYear_nid_no_patch,
    TimeGetDoGet_nid_no_patch,
};

struct ScopedClassicLocinfo {
    GuestLocale::LocinfoStorage storage{};
    bool active = false;

    explicit ScopedClassicLocinfo(const char* localeName) {
        const ErrnoGuard guard;
        _ZNSt8_LocinfoC1EPKc_nid_postfix(&storage, localeName);
        active = true;
    }

    ~ScopedClassicLocinfo() {
        const ErrnoGuard guard;
        if (active) _ZNSt8_LocinfoD1Ev_nid_postfix(&storage);
    }
};

}

extern "C" {

GuestLocale::InputIterator APS5_VABI _ZNKSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE3getES3_S3_RSt8ios_baseRNSt5_IosbIiE8_IostateEP2tmPKcSE__nid_postfix(
    const GuestLocale::Facet* self,
    GuestLocale::InputIterator first,
    GuestLocale::InputIterator last,
    GuestLocale::IosBase* stream,
    std::int32_t* state,
    GuestTm* time,
    const char* fmtfirst,
    const char* fmtlast) {
    if (self == nullptr || state == nullptr || time == nullptr || (fmtfirst == nullptr) != (fmtlast == nullptr) || fmtlast < fmtfirst) {
        GuestFault_nid_no_patch(__func__);
    }
    const ErrnoGuard guard;
    GuestLocale::GlobalLocaleHold hold;
    const GuestLocale::Facet* ctype = FindCtypeFacet(stream, hold);
    const auto* vtable = LoadTimeGetVtable(self, __func__);
    const auto count = static_cast<std::size_t>(fmtlast - fmtfirst);
    GuestCharRange format(fmtfirst, count, __func__, "format");
    std::int32_t current = 0;
    Store(state, current, __func__, "state");
    const auto fail = [&](std::int32_t value) { Store(state, current = value, __func__, "state"); };

    for (std::size_t index = 0; index != count; ++index) {
        if (current != 0) break;
        if (Equal(first, last)) {
            fail(IosEofBit | IosFailBit);
            break;
        }
        const char character = format[index];
        if (CtypeNarrow(ctype, character, '\0') != '%') {
            if (CtypeIs(ctype, CtypeSpaceMask, character)) {
                while (!Equal(first, last) && CtypeIs(ctype, CtypeSpaceMask, Peek(first))) Inc(first);
            } else if (CtypeToLower(ctype, Peek(first)) != CtypeToLower(ctype, character)) {
                fail(current | IosFailBit);
                break;
            } else {
                Inc(first);
            }
        } else if (++index == count) {
            fail(IosFailBit);
            break;
        } else {
            char specifier = CtypeNarrow(ctype, format[index], '\0');
            char modifier = '\0';
            if (specifier == 'E' || specifier == 'O' || specifier == 'Q' || specifier == '#') {
                if (++index == count) {
                    fail(IosFailBit);
                    break;
                }
                modifier = specifier;
                specifier = CtypeNarrow(ctype, format[index], '\0');
            }
            first = LoadTimeGetSlot(vtable, &GuestLocale::TimeGetVtable::get, __func__)(self, first, last, stream, state, time, specifier, modifier);
            current = Load<std::int32_t>(state, __func__, "state");
        }
    }
    return first;
}

std::size_t APS5_VABI _ZNSt8time_getIcSt19istreambuf_iteratorIcSt11char_traitsIcEEE7_GetcatEPPKNSt6locale5facetEPKS5__nid_postfix(
    GuestLocale::Facet** facet,
    const GuestLocale::Implementation* const* locale) {
    const ErrnoGuard guard;
    if (facet != nullptr) {
        GuestLocale::Facet* existing = Load<GuestLocale::Facet*>(facet, __func__, "facet");
        if (existing == nullptr) {
            if (locale == nullptr) GuestFault_nid_no_patch(__func__);
            const GuestLocale::Implementation* impl = Load<const GuestLocale::Implementation*>(locale, __func__, "locale");
            if (impl == nullptr) GuestFault_nid_no_patch(__func__);
            const char* localeName = Load<const char*>(&impl->name, __func__, "locale");
            ScopedClassicLocinfo locinfo(localeName);
            struct FacetGuard {
                void* ptr;
                ~FacetGuard() {
                    if (ptr != nullptr) _ZdlPv_nid_postfix(ptr);
                }
            } allocation{_Znwm_nid_postfix(sizeof(GuestTimeGetCharFacet))};
            const GuestTimeGetCharFacet constructed{
                {&g_charTimeGetVtable.facet, 0, 0},
                kCharDays,
                kCharMonths,
                kCharAmPm,
                DateOrderMdy,
                0,
            };
            Store(allocation.ptr, constructed, __func__, "facet");
            auto* created = static_cast<GuestLocale::Facet*>(allocation.ptr);
            Store(facet, created, __func__, "facet");
            allocation.ptr = nullptr;
        }
    }
    return TimeCategoryMask;
}

}
