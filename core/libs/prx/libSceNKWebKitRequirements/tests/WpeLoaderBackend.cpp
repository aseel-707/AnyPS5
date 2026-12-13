#include "prx/libSceNKWebKitRequirements/include/InventoryExports.hpp"

#include <cstring>

#ifdef _WIN32
#define WPE_TEST_EXPORT [[gnu::dllexport]]
#else
#define WPE_TEST_EXPORT [[gnu::visibility("default")]]
#endif

namespace {

#if defined(WPE_TEST_BACKEND_LOADER_INTERFACE) || defined(WPE_TEST_BACKEND_DIRECT_SYMBOL)

int backendMarker = 42;

void* APS5_VABI BackendInitialize(NKWebKit::WpePasteboard*) {
    return &backendMarker;
}

void APS5_VABI BackendGetTypes(void*, NKWebKit::WpePasteboardStringVector*) {}

void APS5_VABI BackendGetString(void* data, const char*, NKWebKit::WpePasteboardString* outString) {
    if (data != &backendMarker || !outString) return;
#if defined(WPE_TEST_BACKEND_LOADER_INTERFACE)
    static char value[] = "loader-value";
#else
    static char value[] = "direct-value";
#endif
    outString->data = value;
    outString->length = std::strlen(value);
}

void APS5_VABI BackendWrite(void*, NKWebKit::WpePasteboardStringMap*) {}

NKWebKit::WpePasteboardInterface BackendPasteboardInterface{
    BackendInitialize,
    BackendGetTypes,
    BackendGetString,
    BackendWrite,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

#endif

#if defined(WPE_TEST_BACKEND_LOADER_INTERFACE)
void* APS5_VABI BackendLoadObject(const char* objectName) {
    if (objectName && std::strcmp(objectName, "_wpe_pasteboard_interface") == 0) {
        return &BackendPasteboardInterface;
    }
    return nullptr;
}
#endif

} // namespace

extern "C" {

#if defined(WPE_TEST_BACKEND_LOADER_INTERFACE)
WPE_TEST_EXPORT NKWebKit::WpeLoaderInterface _wpe_loader_interface{
    BackendLoadObject,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};
#elif defined(WPE_TEST_BACKEND_DIRECT_SYMBOL)
WPE_TEST_EXPORT NKWebKit::WpePasteboardInterface _wpe_pasteboard_interface = BackendPasteboardInterface;
#else
WPE_TEST_EXPORT int wpe_test_empty_backend_symbol = 1;
#endif

}
