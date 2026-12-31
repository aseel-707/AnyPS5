#include "prx/libcurl/src/CurlHost.hpp"
#include "prx/libcurl/libcurl.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/Api.hpp"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <initializer_list>
#include <source_location>
#include <stdexcept>
#include <string>
#include <unordered_set>

static void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "curl form test failed at line %u\n", location.line());
    std::abort();
}

static size_t APS5_VABI AppendForm(void* arg, const char* buffer, size_t length) {
    static_cast<std::string*>(arg)->append(buffer, length);
    return length;
}

static size_t APS5_VABI RefuseForm(void*, const char*, size_t length) {
    return length - 1;
}

static guest_curl_slist* GuestNode(const char* text, guest_curl_slist* next) {
    auto* node = static_cast<guest_curl_slist*>(malloc_nid_postfix(sizeof(guest_curl_slist)));
    Require(node != nullptr);
    node->data = strdup_nid_postfix(text);
    node->next = next;
    return node;
}

static void FreeGuestForms(guest_curl_httppost* form) {
    while (form) {
        auto* const next = form->next;
        if (!(form->flags & CURL_HTTPPOST_PTRNAME)) free_nid_postfix(form->name);
        if (!(form->flags & (CURL_HTTPPOST_PTRCONTENTS | CURL_HTTPPOST_BUFFER | CURL_HTTPPOST_CALLBACK)))
            free_nid_postfix(form->contents);
        free_nid_postfix(form->contenttype);
        free_nid_postfix(form->showfilename);
        free_nid_postfix(form);
        form = next;
    }
}

static guest_curl_httppost* GuestFormNode(const char* name, const char* contents,
    guest_curl_httppost* next, guest_curl_httppost* more, std::int64_t flags = 0) {
    auto* form = static_cast<guest_curl_httppost*>(calloc_nid_postfix(1, sizeof(guest_curl_httppost)));
    Require(form != nullptr);
    form->name = name ? (flags & CURL_HTTPPOST_PTRNAME ? const_cast<char*>(name) : strdup_nid_postfix(name)) : nullptr;
    form->contents = contents ? (flags & (CURL_HTTPPOST_PTRCONTENTS | CURL_HTTPPOST_BUFFER | CURL_HTTPPOST_CALLBACK)
        ? const_cast<char*>(contents) : strdup_nid_postfix(contents)) : nullptr;
    form->contenttype = strdup_nid_postfix("text/plain");
    form->showfilename = strdup_nid_postfix("form.txt");
    form->next = next;
    form->more = more;
    form->flags = flags;
    return form;
}

template <typename Call>
static bool Faults(Call call) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        return std::string(error.what()).find("faults on") != std::string::npos;
    }
    return false;
}

template <typename Call>
static bool Throws(Call call) {
    try {
        call();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

class ProtectableSlot {
public:
    ProtectableSlot() {
#ifdef _WIN32
        page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Require(page != nullptr);
#else
        page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(page != MAP_FAILED);
#endif
        *Get() = nullptr;
    }
    ~ProtectableSlot() {
#ifdef _WIN32
        VirtualFree(page, 0, MEM_RELEASE);
#else
        munmap(page, 4096);
#endif
    }
    ProtectableSlot(const ProtectableSlot&) = delete;
    ProtectableSlot& operator=(const ProtectableSlot&) = delete;
    guest_curl_httppost** Get() const { return static_cast<guest_curl_httppost**>(page); }
    void MakeReadOnly() const {
#ifdef _WIN32
        DWORD previous = 0;
        Require(VirtualProtect(page, 4096, PAGE_READONLY, &previous) != 0);
#else
        Require(mprotect(page, 4096, PROT_READ) == 0);
#endif
    }

private:
    void* page = nullptr;
};

struct FaultingFormState {
    const ProtectableSlot* slotToProtect = nullptr;
    void* hostNode = nullptr;
    std::unordered_set<void*> freedPointers;
};

static FaultingFormState faultingFormState;

static void* APS5_VABI FaultingFormMalloc(size_t size) {
    auto* const pointer = malloc_nid_postfix(size);
    if (pointer) faultingFormState.freedPointers.erase(pointer);
    return pointer;
}

static void APS5_VABI FaultingFormFree(void* pointer) {
    if (faultingFormState.slotToProtect && pointer && pointer == faultingFormState.hostNode) {
        auto* const slot = faultingFormState.slotToProtect;
        faultingFormState.slotToProtect = nullptr;
        faultingFormState.hostNode = nullptr;
        slot->MakeReadOnly();
    }
    if (pointer) faultingFormState.freedPointers.insert(pointer);
    free_nid_postfix(pointer);
}

static void* APS5_VABI FaultingFormRealloc(void* pointer, size_t size) {
    auto* const resized = realloc_nid_postfix(pointer, size);
    if (resized) faultingFormState.freedPointers.erase(resized);
    return resized;
}

static char* APS5_VABI FaultingFormStrdup(const char* text) {
    auto* const copy = strdup_nid_postfix(text);
    if (copy) faultingFormState.freedPointers.erase(copy);
    return copy;
}

static void* APS5_VABI FaultingFormCalloc(size_t count, size_t size) {
    auto* const pointer = calloc_nid_postfix(count, size);
    if (pointer) {
        faultingFormState.freedPointers.erase(pointer);
        if (faultingFormState.slotToProtect && !faultingFormState.hostNode &&
            count == 1 && size == sizeof(curl_httppost))
            faultingFormState.hostNode = pointer;
    }
    return pointer;
}

class GuardedPage {
public:
    GuardedPage() {
#ifdef _WIN32
        base = static_cast<char*>(VirtualAlloc(nullptr, 2 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Require(base != nullptr);
        DWORD previous = 0;
        Require(VirtualProtect(base + 4096, 4096, PAGE_NOACCESS, &previous) != 0);
#else
        void* const mapped = mmap(nullptr, 2 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        base = static_cast<char*>(mapped);
        Require(mprotect(base + 4096, 4096, PROT_NONE) == 0);
#endif
    }
    ~GuardedPage() {
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, 2 * 4096);
#endif
    }
    GuardedPage(const GuardedPage&) = delete;
    GuardedPage& operator=(const GuardedPage&) = delete;
    char* End() const { return base + 4096; }

private:
    char* base = nullptr;
};

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    {
        guest_curl_httppost* form = nullptr;
        guest_curl_httppost* last = nullptr;
        auto* firstName = strdup_nid_postfix("first");
        auto* firstContents = strdup_nid_postfix("one");
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, firstName,
            CURLFORM_COPYCONTENTS, firstContents, CURLFORM_END) == CURL_FORMADD_OK);
        free_nid_postfix(firstName);
        free_nid_postfix(firstContents);
        Require(form != nullptr && last == form && std::strcmp(form->name, "first") == 0 &&
            std::strcmp(form->contents, "one") == 0);
        auto* secondName = strdup_nid_postfix("second");
        auto* secondContents = strdup_nid_postfix("two");
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, secondName,
            CURLFORM_COPYCONTENTS, secondContents, CURLFORM_END) == CURL_FORMADD_OK);
        free_nid_postfix(secondName);
        free_nid_postfix(secondContents);
        Require(form->next == last && last != form && std::strcmp(last->name, "second") == 0 &&
            std::strcmp(last->contents, "two") == 0);
        const guest_curl_forms arrayOptions[] = {
            {CURLFORM_COPYNAME, strdup_nid_postfix("array")},
            {CURLFORM_COPYCONTENTS, strdup_nid_postfix("three")},
            {CURLFORM_END, nullptr},
        };
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_ARRAY, arrayOptions, CURLFORM_END) == CURL_FORMADD_OK);
        free_nid_postfix(const_cast<char*>(arrayOptions[0].value));
        free_nid_postfix(const_cast<char*>(arrayOptions[1].value));
        Require(form->next->next == last && last->next == nullptr && std::strcmp(last->name, "array") == 0 &&
            std::strcmp(last->contents, "three") == 0);
        const char binaryName[] = {'b', 'i', 'n', 'X'};
        const char binaryContents[] = {'a', '\0', 'b'};
        auto* const previous = last;
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, binaryName, CURLFORM_NAMELENGTH, std::int64_t{3},
            CURLFORM_COPYCONTENTS, binaryContents, CURLFORM_CONTENTSLENGTH, std::int64_t{3}, CURLFORM_END) == CURL_FORMADD_OK);
        Require(previous->next == last && last != previous && last->namelength == 3 && last->contentlen == 3 &&
            (last->flags & CURL_HTTPPOST_LARGE) && last->name != binaryName && last->contents != binaryContents &&
            std::memcmp(last->name, "bin", 3) == 0 && std::memcmp(last->contents, binaryContents, 3) == 0);
        auto* const tail = last;
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "named", CURLFORM_COPYCONTENTS, "value",
            CURLFORM_ARRAY, static_cast<const guest_curl_forms*>(nullptr), CURLFORM_END) == CURL_FORMADD_NULL);
        Require(last == tail && tail->next == nullptr);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "named", CURLFORM_COPYNAME, "again",
            CURLFORM_ARRAY, static_cast<const guest_curl_forms*>(nullptr), CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(last == tail && tail->next == nullptr);
        auto* const unmappedSlot = reinterpret_cast<guest_curl_httppost**>(std::uintptr_t{1});
        Require(Faults([&] { curl_formadd_nid_postfix(&form, unmappedSlot, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        const auto* const unmappedForms = reinterpret_cast<const guest_curl_forms*>(~std::uintptr_t{0xFFF});
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_COPYNAME, "y", CURLFORM_ARRAY, unmappedForms, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        auto* const unmappedText = reinterpret_cast<const char*>(std::uintptr_t{1});
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, unmappedText, CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, unmappedText, CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_CONTENTSLENGTH, std::int64_t{3}, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_NAMELENGTH, std::int64_t{1} << 30, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_ARRAY, unmappedForms, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, unmappedText, CURLFORM_COPYNAME, unmappedText, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, unmappedText, CURLFORM_END) == CURL_FORMADD_INCOMPLETE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_INCOMPLETE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, unmappedText, CURLFORM_COPYCONTENTS, "y",
            CURLFORM_ARRAY, static_cast<const guest_curl_forms*>(nullptr), CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "a\0b", CURLFORM_NAMELENGTH, std::int64_t{3},
            CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "a\0b", CURLFORM_NAMELENGTH, std::int64_t{0},
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        Require(Faults([&] {
            curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, "abc", CURLFORM_NAMELENGTH, std::int64_t{3},
                CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END);
        }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, "a\0b", CURLFORM_NAMELENGTH, std::int64_t{3},
            CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, "a\0b", CURLFORM_NAMELENGTH, std::int64_t{0},
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        Require(Faults([&] {
            curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, unmappedText, CURLFORM_NAMELENGTH, std::int64_t{3},
                CURLFORM_COPYCONTENTS, "y", CURLFORM_END);
        }));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, unmappedText, CURLFORM_COPYCONTENTS, "y", CURLFORM_END);
        }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, unmappedText,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_END) == CURL_FORMADD_INCOMPLETE);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_PTRNAME, unmappedText, CURLFORM_END) == CURL_FORMADD_INCOMPLETE);
        GuardedPage guarded;
        char* const nameEdge = guarded.End() - 3;
        std::memcpy(nameEdge, "abc", 3);
        guest_curl_httppost* guardedForm = nullptr;
        guest_curl_httppost* guardedLast = nullptr;
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, nameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{0}, CURLFORM_NAMELENGTH, std::int64_t{3},
            CURLFORM_COPYCONTENTS, "v", CURLFORM_END) == CURL_FORMADD_OK);
        Require(guardedForm != nullptr && guardedLast == guardedForm && guardedLast->namelength == 3 &&
            std::memcmp(guardedLast->name, "abc", 3) == 0);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_PTRNAME, nameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "p", CURLFORM_END) == CURL_FORMADD_OK);
        Require(guardedLast->name == nameEdge && guardedLast->namelength == 3 &&
            (guardedLast->flags & CURL_HTTPPOST_PTRNAME));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, nameEdge,
                CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_FILE, "a", CURLFORM_FILE, "b",
                CURLFORM_COPYNAME, nameEdge, CURLFORM_NAMELENGTH, std::int64_t{4}, CURLFORM_END);
        }));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "x", CURLFORM_FILE, "a",
                CURLFORM_FILE, "b", CURLFORM_COPYNAME, "y", CURLFORM_ARRAY, unmappedForms, CURLFORM_END);
        }));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "x", CURLFORM_FILE, "a",
                CURLFORM_CONTENTTYPE, "t1", CURLFORM_CONTENTTYPE, "t2", CURLFORM_COPYCONTENTS, "c",
                CURLFORM_ARRAY, unmappedForms, CURLFORM_END);
        }));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, nameEdge,
                CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_FILE, "a",
                CURLFORM_CONTENTTYPE, "text/plain", CURLFORM_CONTENTTYPE, "image/png",
                CURLFORM_COPYNAME, nameEdge, CURLFORM_NAMELENGTH, std::int64_t{4}, CURLFORM_END);
        }));
        char* const shortNameEdge = guarded.End() - 2;
        std::memcpy(shortNameEdge, "a", 2);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, shortNameEdge,
            CURLFORM_FILE, "a", CURLFORM_FILE, "b", CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_END) == CURL_FORMADD_OK);
        Require(std::strcmp(guardedLast->name, "a") == 0 && guardedLast->more != nullptr);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_PTRNAME, shortNameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "v", CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_PTRNAME, shortNameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, shortNameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "v", CURLFORM_END) == CURL_FORMADD_NULL);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, shortNameEdge,
            CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_END) == CURL_FORMADD_NULL);
        std::memcpy(shortNameEdge, "ab", 2);
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_PTRNAME, shortNameEdge,
                CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "v", CURLFORM_END);
        }));
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, shortNameEdge,
                CURLFORM_NAMELENGTH, std::int64_t{3}, CURLFORM_COPYCONTENTS, "v", CURLFORM_END);
        }));
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "overwritten_file",
            CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_FILECONTENT, "f", CURLFORM_END) == CURL_FORMADD_OK);
        Require(std::strcmp(guardedLast->contents, "f") == 0);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "overwritten_buf",
            CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_BUFFERPTR, "buf", CURLFORM_BUFFER, "b.bin",
            CURLFORM_BUFFERLENGTH, std::int64_t{3}, CURLFORM_END) == CURL_FORMADD_OK);
        Require(std::strcmp(guardedLast->buffer, "buf") == 0 && guardedLast->bufferlength == 3);
        char streamUser = 's';
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "overwritten_stream",
            CURLFORM_COPYCONTENTS, unmappedText, CURLFORM_STREAM, &streamUser, CURLFORM_END) == CURL_FORMADD_OK);
        Require(guardedLast->userp == &streamUser);
        char* const contentEdge = guarded.End() - 1;
        *contentEdge = 'z';
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "f1",
            CURLFORM_COPYCONTENTS, contentEdge, CURLFORM_CONTENTSLENGTH, std::int64_t{4096},
            CURLFORM_CONTENTLEN, std::int64_t{1}, CURLFORM_END) == CURL_FORMADD_OK);
        Require(guardedLast->contentlen == 1 && std::memcmp(guardedLast->contents, "z", 1) == 0);
        Require(curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "f2",
            CURLFORM_COPYCONTENTS, contentEdge, CURLFORM_CONTENTLEN, std::int64_t{4096},
            CURLFORM_CONTENTSLENGTH, std::int64_t{1}, CURLFORM_END) == CURL_FORMADD_OK);
        Require(guardedLast->contentlen == 1 && std::memcmp(guardedLast->contents, "z", 1) == 0);
        auto* const guardedTail = guardedLast;
        Require(Faults([&] {
            curl_formadd_nid_postfix(&guardedForm, &guardedLast, CURLFORM_COPYNAME, "f3",
                CURLFORM_COPYCONTENTS, contentEdge, CURLFORM_CONTENTSLENGTH, std::int64_t{1},
                CURLFORM_CONTENTLEN, std::int64_t{0}, CURLFORM_END);
        }));
        Require(guardedLast == guardedTail && guardedTail->next == nullptr);
        curl_formfree_nid_postfix(guardedForm);
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_NAMELENGTH, std::int64_t{1}, CURLFORM_NAMELENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_FILE, unmappedText, CURLFORM_NAMELENGTH, std::int64_t{1}, CURLFORM_NAMELENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_NAMELENGTH, std::int64_t{1}, CURLFORM_NAMELENGTH, std::int64_t{2}, CURLFORM_FILE, unmappedText, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        for (const auto option : {CURLFORM_FILE, CURLFORM_FILECONTENT, CURLFORM_CONTENTTYPE, CURLFORM_FILENAME, CURLFORM_BUFFER})
            Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", option, unmappedText, CURLFORM_END); }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_FILECONTENT, "f", CURLFORM_FILECONTENT, unmappedText, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_NAMELENGTH, std::int64_t{0}, CURLFORM_NAMELENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_BUFFERLENGTH, std::int64_t{1}, CURLFORM_BUFFERLENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_BUFFERLENGTH, std::int64_t{0}, CURLFORM_BUFFERLENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_CONTENTSLENGTH, std::int64_t{1}, CURLFORM_CONTENTSLENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_CONTENTSLENGTH, std::int64_t{0}, CURLFORM_CONTENTSLENGTH, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_CONTENTLEN, std::int64_t{1}, CURLFORM_CONTENTLEN, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(&form, &last, CURLFORM_COPYNAME, "x", CURLFORM_CONTENTLEN, std::int64_t{0}, CURLFORM_CONTENTLEN, std::int64_t{2}, CURLFORM_ARRAY, unmappedForms, CURLFORM_END); }));
        Require(last == tail && tail->next == nullptr);
        guest_curl_httppost* emptyLast = nullptr;
        Require(Faults([&] { curl_formadd_nid_postfix(unmappedSlot, &emptyLast, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        Require(emptyLast == nullptr);
        Require(curl_formadd_nid_postfix(&form, nullptr, CURLFORM_COPYNAME, "x", CURLFORM_COPYNAME, "y", CURLFORM_END) == CURL_FORMADD_OPTION_TWICE);
        Require(Faults([&] { curl_formadd_nid_postfix(&form, nullptr, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        Require(Faults([&] { curl_formadd_nid_postfix(nullptr, &emptyLast, CURLFORM_COPYNAME, "x", CURLFORM_COPYCONTENTS, "y", CURLFORM_END); }));
        Require(emptyLast == nullptr);
        Require(last == tail && tail->next == nullptr);
        std::string serialized;
        Require(curl_formget_nid_postfix(form, &serialized, AppendForm) == CURLE_OK);
        Require(serialized.find("Content-Disposition: form-data; name=\"first\"\r\n\r\none\r\n") != std::string::npos);
        Require(serialized.find("name=\"array\"\r\n\r\nthree\r\n") != std::string::npos);
        Require(serialized.find(std::string("name=\"bin\"\r\n\r\na\0b\r\n", 19)) != std::string::npos);
        Require(serialized.find("name=\"second\"") < serialized.find("name=\"array\""));
        Require(serialized.ends_with("--\r\n"));
        Require(curl_formget_nid_postfix(form, nullptr, RefuseForm) == CURLE_READ_ERROR);
        Require(curl_formget_nid_postfix(form, nullptr, nullptr) == CURLE_BAD_FUNCTION_ARGUMENT);
        tail->next = form;
        Require(curl_formget_nid_postfix(form, &serialized, AppendForm) == CURLE_BAD_FUNCTION_ARGUMENT);
        tail->next = nullptr;
        tail->more = tail;
        Require(curl_formget_nid_postfix(form, &serialized, AppendForm) == CURLE_BAD_FUNCTION_ARGUMENT);
        tail->more = nullptr;
        tail->next = reinterpret_cast<guest_curl_httppost*>(~std::uintptr_t{0xFFF});
        Require(Faults([&] { curl_formget_nid_postfix(form, &serialized, AppendForm); }));
        Require(Faults([&] { curl_formget_nid_postfix(tail->next, &serialized, AppendForm); }));
        tail->next = nullptr;
        FreeGuestForms(form);
    }
    for (const std::size_t length : {1023, 1024, 5000}) {
        const std::string longName(length, 'n');
        for (const auto option : {CURLFORM_FILE, CURLFORM_FILECONTENT}) {
            guest_curl_httppost* head = nullptr;
            guest_curl_httppost* tail = nullptr;
            Require(curl_formadd_nid_postfix(&head, &tail, CURLFORM_COPYNAME, "file", option, ("/app0/" + longName).c_str(), CURLFORM_END) == CURL_FORMADD_OK);
            std::string unread;
            Require(curl_formget_nid_postfix(head, &unread, AppendForm) == CURLE_READ_ERROR);
            Require(unread.empty());
            curl_formfree_nid_postfix(head);
        }
        auto* const mime = curl_mime_init_nid_postfix(nullptr);
        Require(mime != nullptr);
        auto* const part = curl_mime_addpart_nid_postfix(mime);
        Require(part != nullptr);
        bool rejected = false;
        try {
            Require(curl_mime_filedata_nid_postfix(part, longName.c_str()) == CURLE_READ_ERROR);
        } catch (const std::length_error&) {
            rejected = true;
        }
        Require(rejected == (length >= 1024));
        curl_mime_free_nid_postfix(mime);
    }
    {
        guest_curl_httppost* head = nullptr;
        guest_curl_httppost* tail = nullptr;
        Require(curl_formadd_nid_postfix(&head, &tail, CURLFORM_COPYNAME, "head", CURLFORM_COPYCONTENTS, "h", CURLFORM_END) == CURL_FORMADD_OK);
        auto* const first = tail;
        Require(curl_formadd_nid_postfix(nullptr, &tail, CURLFORM_COPYNAME, "next", CURLFORM_COPYCONTENTS, "n", CURLFORM_END) == CURL_FORMADD_OK);
        Require(head == first && first->next == tail && tail != first && std::strcmp(tail->name, "next") == 0);
        curl_formfree_nid_postfix(head);
    }
    {
        auto* borrowed = GuestFormNode("borrowed name", "borrowed contents", nullptr, nullptr,
            CURL_HTTPPOST_PTRNAME | CURL_HTTPPOST_PTRCONTENTS | CURL_HTTPPOST_BUFFER | CURL_HTTPPOST_CALLBACK);
        borrowed->buffer = const_cast<char*>("borrowed buffer");
        auto* form = GuestFormNode("root", "root contents", borrowed,
            GuestFormNode("child", "child contents", nullptr, nullptr));
        curl_formfree_nid_postfix(form);
        curl_formfree_nid_postfix(nullptr);

        auto rejectsInvalid = [](auto&& call) {
            errno = 71;
            bool threw = false;
            try {
                call();
            } catch (const std::invalid_argument&) {
                threw = true;
            }
            Require(threw && errno == 71);
        };
        auto* const badNode = reinterpret_cast<guest_curl_httppost*>(std::uintptr_t{0x10});
        rejectsInvalid([&] { curl_formfree_nid_postfix(badNode); });

        auto* badMore = GuestFormNode("more-root", "root-contents", nullptr, badNode,
            CURL_HTTPPOST_PTRNAME | CURL_HTTPPOST_PTRCONTENTS);
        rejectsInvalid([&] { curl_formfree_nid_postfix(badMore); });
        badMore->more = nullptr;
        FreeGuestForms(badMore);

        auto* badNext = GuestFormNode("next-root", "root-contents", badNode, nullptr,
            CURL_HTTPPOST_PTRNAME | CURL_HTTPPOST_PTRCONTENTS);
        rejectsInvalid([&] { curl_formfree_nid_postfix(badNext); });
    }
    CURL* easy = curl_easy_init_nid_postfix();
    Require(easy != nullptr);
    curl_mime* mime = curl_mime_init_nid_postfix(easy);
    Require(mime != nullptr);
    curl_mimepart* part = curl_mime_addpart_nid_postfix(mime);
    Require(part != nullptr);
    Require(curl_mime_name_nid_postfix(part, "field") == CURLE_OK);
    const char bytes[] = {'a', '\0', 'b'};
    Require(curl_mime_data_nid_postfix(part, bytes, sizeof(bytes)) == CURLE_OK);
    Require(curl_mime_type_nid_postfix(part, "application/octet-stream") == CURLE_OK);
    Require(curl_mime_filename_nid_postfix(part, "upload.bin") == CURLE_OK);
    for (const char* encoder : {"binary", "8bit", "7bit", "base64", "quoted-printable"})
        Require(curl_mime_encoder_nid_postfix(part, encoder) == CURLE_OK);
    Require(curl_mime_encoder_nid_postfix(part, "unknown") == CURLE_BAD_FUNCTION_ARGUMENT);
    auto* owned = GuestNode("X-Mime: yes", GuestNode("X-Second: no", nullptr));
    Require(owned != nullptr);
    Require(curl_mime_headers_nid_postfix(part, owned, 1) == CURLE_OK);
    Require(curl_mime_headers_nid_postfix(part, nullptr, 0) == CURLE_OK);
    auto* sub = curl_mime_init_nid_postfix(easy);
    Require(sub != nullptr);
    auto* subpart = curl_mime_addpart_nid_postfix(sub);
    Require(subpart != nullptr);
    Require(curl_mime_data_nid_postfix(subpart, "nested", CURL_ZERO_TERMINATED) == CURLE_OK);
    auto* container = curl_mime_addpart_nid_postfix(mime);
    Require(container != nullptr);
    Require(curl_mime_subparts_nid_postfix(container, sub) == CURLE_OK);
    const char* filename = "curl-mime-test.tmp";
    auto* file = std::fopen(filename, "wb");
    Require(file != nullptr);
    Require(std::fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes));
    Require(std::fclose(file) == 0);
    Require(curl_mime_filedata_nid_postfix(part, filename) == CURLE_OK);
    Require(curl_mime_filedata_nid_postfix(part, nullptr) == CURLE_OK);
    Require(std::remove(filename) == 0);
    Require(curl_mime_data_nid_postfix(nullptr, "x", 1) == CURLE_BAD_FUNCTION_ARGUMENT);
    Require(curl_mime_subparts_nid_postfix(nullptr, nullptr) == CURLE_BAD_FUNCTION_ARGUMENT);
    curl_mime_free_nid_postfix(mime);
    curl_mime_free_nid_postfix(nullptr);
    curl_easy_cleanup_nid_postfix(easy);
    curl_global_cleanup_nid_postfix();
    {
        Require(curl_global_init_mem_nid_postfix(CURL_GLOBAL_DEFAULT, FaultingFormMalloc, FaultingFormFree,
            FaultingFormRealloc, FaultingFormStrdup, FaultingFormCalloc) == CURLE_OK);
        ProtectableSlot lastSlot;
        guest_curl_httppost* form = nullptr;
        faultingFormState.freedPointers.clear();
        faultingFormState.slotToProtect = &lastSlot;
        Require(Throws([&] {
            curl_formadd_nid_postfix(&form, lastSlot.Get(), CURLFORM_COPYNAME, "published",
                CURLFORM_COPYCONTENTS, "kept", CURLFORM_END);
        }));
        Require(faultingFormState.slotToProtect == nullptr);
        Require(form != nullptr);
        Require(!faultingFormState.freedPointers.contains(form));
        Require(*lastSlot.Get() == nullptr);
        Require(std::strcmp(form->name, "published") == 0 && std::strcmp(form->contents, "kept") == 0);
        curl_formfree_nid_postfix(form);
        Require(faultingFormState.freedPointers.contains(form));
        curl_global_cleanup_nid_postfix();
    }
}
