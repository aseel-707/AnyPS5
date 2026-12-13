#include "prx/libSceIme/include/Api.hpp"
#include "SceTypes.hpp"

#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr int ErrorBusy = static_cast<int>(0x80bc0001u);
constexpr int ErrorNotOpened = static_cast<int>(0x80bc0002u);
constexpr int ErrorNoMemory = static_cast<int>(0x80bc0003u);
constexpr int ErrorInvalidText = static_cast<int>(0x80bc0006u);
constexpr int ErrorInvalidUserId = static_cast<int>(0x80bc0010u);
constexpr int ErrorInvalidPosX = static_cast<int>(0x80bc0018u);
constexpr int ErrorInvalidPosY = static_cast<int>(0x80bc0019u);
constexpr int ErrorInvalidHorizontalAlignment = static_cast<int>(0x80bc001au);
constexpr int ErrorInvalidVerticalAlignment = static_cast<int>(0x80bc001bu);
constexpr int ErrorInvalidParam = static_cast<int>(0x80bc0030u);
constexpr int ErrorInvalidAddress = static_cast<int>(0x80bc0031u);

constexpr std::size_t VshParamSize = 256;
constexpr std::size_t MaxVshContexts = 64;
constexpr std::size_t PreeditMetaInfoSize = 8;
constexpr std::size_t DictionaryWordSize = 224;
constexpr std::size_t DictionaryMaxWords = 50;
constexpr std::size_t DictionaryMaxTotalWords = 1000;

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "GuestImeSlice1 failed: %s\n", message);
    std::abort();
}

template <typename TCall>
void RequireNotImplemented(TCall call, const std::string& name) {
    try {
        call();
    } catch (const std::runtime_error& error) {
        Require(std::string(error.what()) == name + " not implemented", "unexpected exception from NotImplemented");
        return;
    }
    Require(false, "expected NotImplemented exception");
}

void APS5_VABI DummyHandler(void*, const ImeEvent*) {}

void CheckModuleLifecycle() {
    Require(InitializeImeModule_nid_postfix() == 0, "InitializeImeModule first call");
    Require(InitializeImeModule_nid_postfix() == 0, "InitializeImeModule idempotent call");

    KeyboardParam kbParam{};
    kbParam.handler = DummyHandler;
    Require(sceImeKeyboardOpenInternal(1, DummyHandler, &kbParam) == 0, "open keyboard before finalize");

    alignas(8) std::array<std::uint8_t, VshParamSize> vshParam{};
    ImeVshContext* ctx = nullptr;
    Require(sceImeVshOpen(&ctx, reinterpret_cast<const ImeVshParameter*>(vshParam.data()), u"init") == 0, "open vsh before finalize");
    Require(ctx != nullptr, "vsh context non-null");

    Require(FinalizeImeModule_nid_postfix() == 0, "FinalizeImeModule");
    Require(sceImeKeyboardClose(1) == ErrorNotOpened, "finalize closed keyboard");
    Require(sceImeVshClose(ctx) == ErrorNotOpened, "finalize closed vsh context");
    Require(FinalizeImeModule_nid_postfix() == 0, "FinalizeImeModule when already finalized");
    Require(InitializeImeModule_nid_postfix() == 0, "re-initialize module");

    ImeVshContext* ctxAfterFinalize = nullptr;
    Require(sceImeVshOpen(&ctxAfterFinalize, reinterpret_cast<const ImeVshParameter*>(vshParam.data()), u"after") == 0, "open vsh after finalize");
    Require(ctxAfterFinalize != nullptr && ctxAfterFinalize != ctx, "vsh handle not reused after finalize");
    Require(sceImeVshClose(ctx) == ErrorNotOpened, "stale handle before finalize does not close new context");
    Require(sceImeVshUpdate(ctxAfterFinalize) == 0, "new context remains open after stale close");
    Require(sceImeVshClose(ctxAfterFinalize) == 0, "close vsh context after finalize");
}

void CheckKeyboardInternalAndUpdate() {
    RequireNotImplemented([] { sceImeKeyboardUpdate(DummyHandler); }, "sceImeKeyboardUpdate");
    RequireNotImplemented([] { sceImeKeyboardUpdate(nullptr); }, "sceImeKeyboardUpdate");

    KeyboardParam param{};
    param.option = 0;
    param.arg = nullptr;
    param.handler = DummyHandler;

    errno = EINVAL;
    Require(sceImeKeyboardOpenInternal(1, DummyHandler, nullptr) == ErrorInvalidAddress, "open internal null param");
    Require(errno == EINVAL, "errno preserved on null param");

    errno = EINVAL;
    Require(sceImeKeyboardOpenInternal(1, DummyHandler, reinterpret_cast<const KeyboardParam*>(0x10)) == ErrorInvalidAddress, "open internal unmapped param");
    Require(errno == EINVAL, "errno preserved on unmapped param");

    Require(sceImeKeyboardOpenInternal(-1, DummyHandler, &param) == ErrorInvalidUserId, "open internal invalid user");
    Require(sceImeKeyboardOpenInternal(7, DummyHandler, &param) == 0, "open internal valid");
    Require(sceImeKeyboardOpenInternal(7, DummyHandler, &param) == ErrorBusy, "open internal duplicate user");

    RequireNotImplemented([] { sceImeKeyboardUpdate(nullptr); }, "sceImeKeyboardUpdate");
    RequireNotImplemented([] { sceImeKeyboardUpdate(DummyHandler); }, "sceImeKeyboardUpdate");

    Require(sceImeKeyboardOpenInternal(8, nullptr, &param) == 0, "open internal fallback to param handler");

    Require(sceImeKeyboardClose(7) == 0, "close keyboard 7");
    Require(sceImeKeyboardClose(8) == 0, "close keyboard 8");
    RequireNotImplemented([] { sceImeKeyboardUpdate(DummyHandler); }, "sceImeKeyboardUpdate");
}

void CheckDictionaryApi() {
    std::array<std::uint8_t, DictionaryWordSize> emptyWord{};
    std::array<std::uint8_t, DictionaryWordSize> wordA{};
    std::array<std::uint8_t, DictionaryWordSize> wordB{};
    std::array<std::uint8_t, DictionaryWordSize> wordC{};
    wordA[0] = 0x41;
    wordA[1] = 0x00;
    wordB[0] = 0x42;
    wordB[223] = 0x7f;
    wordC[0] = 0x43;

    std::array<std::uint8_t, DictionaryWordSize * DictionaryMaxWords> outBuf{};

    Require(sceImeDicGetWords(-1, 1, reinterpret_cast<ImeDictionaryWord*>(outBuf.data())) == ErrorInvalidUserId, "get words invalid user");
    Require(sceImeDicGetWords(1, 1, nullptr) == ErrorInvalidAddress, "get words null output");
    errno = EINVAL;
    Require(sceImeDicGetWords(1, 1, reinterpret_cast<ImeDictionaryWord*>(0x10)) == ErrorInvalidAddress, "get words unmapped output");
    Require(errno == EINVAL, "errno preserved on get words unmapped");

    Require(sceImeDicAddWord(-1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == ErrorInvalidUserId, "add word invalid user");
    Require(sceImeDicAddWord(1, 1, nullptr) == ErrorInvalidAddress, "add word null");
    errno = EINVAL;
    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(0x10)) == ErrorInvalidAddress, "add word unmapped");
    Require(errno == EINVAL, "errno preserved on add word unmapped");
    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(emptyWord.data())) == ErrorInvalidParam, "add empty word");

    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == 0, "add word A");
    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == ErrorBusy, "add duplicate word A");
    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordB.data())) == 0, "add word B");
    Require(sceImeDicAddWord(2, 1, reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == 0, "add word C for user 2");

    std::memset(outBuf.data(), 0xcc, outBuf.size());
    Require(sceImeDicGetWords(1, 1, reinterpret_cast<ImeDictionaryWord*>(outBuf.data())) == 0, "get words user 1");
    Require(std::memcmp(outBuf.data(), wordA.data(), DictionaryWordSize) == 0, "slot 0 matches word A");
    Require(std::memcmp(outBuf.data() + DictionaryWordSize, wordB.data(), DictionaryWordSize) == 0, "slot 1 matches word B");
    Require(std::memcmp(outBuf.data() + 2 * DictionaryWordSize, emptyWord.data(), DictionaryWordSize) == 0, "slot 2 zeroed");

    Require(sceImeDicReplaceWord(-1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == ErrorInvalidUserId, "replace invalid user");
    Require(sceImeDicReplaceWord(1, 1, nullptr, reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == ErrorInvalidAddress, "replace null old");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), nullptr) == ErrorInvalidAddress, "replace null new");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(0x10), reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == ErrorInvalidAddress, "replace unmapped old");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), reinterpret_cast<const ImeDictionaryWord*>(0x10)) == ErrorInvalidAddress, "replace unmapped new");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(emptyWord.data()), reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == ErrorInvalidParam, "replace empty old");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), reinterpret_cast<const ImeDictionaryWord*>(emptyWord.data())) == ErrorInvalidParam, "replace empty new");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordC.data()), reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == ErrorInvalidParam, "replace missing word");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), reinterpret_cast<const ImeDictionaryWord*>(wordB.data())) == ErrorBusy, "replace with duplicate word");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data()), reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == 0, "replace word A with C");
    Require(sceImeDicReplaceWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordC.data()), reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == 0, "replace word C with itself");

    Require(sceImeDicGetWords(1, 1, reinterpret_cast<ImeDictionaryWord*>(outBuf.data())) == 0, "get words after replace");
    Require(std::memcmp(outBuf.data(), wordC.data(), DictionaryWordSize) == 0, "slot 0 updated to word C");

    Require(sceImeDicDeleteWord(-1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == ErrorInvalidUserId, "delete invalid user");
    Require(sceImeDicDeleteWord(1, 1, nullptr) == ErrorInvalidAddress, "delete null word");
    Require(sceImeDicDeleteWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(0x10)) == ErrorInvalidAddress, "delete unmapped word");
    Require(sceImeDicDeleteWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(emptyWord.data())) == ErrorInvalidParam, "delete empty word");
    Require(sceImeDicDeleteWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == ErrorInvalidParam, "delete missing word");
    Require(sceImeDicDeleteWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(wordC.data())) == 0, "delete word C");

    for (std::size_t i = 0; i < DictionaryMaxWords - 1; ++i) {
        std::array<std::uint8_t, DictionaryWordSize> fillWord{};
        fillWord[0] = static_cast<std::uint8_t>(i + 1);
        fillWord[1] = 0x55;
        Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(fillWord.data())) == 0, "fill dictionary to capacity");
    }
    std::array<std::uint8_t, DictionaryWordSize> overflowWord{};
    overflowWord[0] = 0xfe;
    overflowWord[1] = 0xfe;
    Require(sceImeDicAddWord(1, 1, reinterpret_cast<const ImeDictionaryWord*>(overflowWord.data())) == ErrorNoMemory, "dictionary capacity overflow");

    Require(sceImeDicDeleteLearnDics(-1) == ErrorInvalidUserId, "delete learn dics invalid user");
    Require(sceImeDicDeleteLearnDics(1) == 0, "delete learn dics user 1");

    Require(sceImeDicDeleteUserDics(-1) == ErrorInvalidUserId, "delete user dics invalid user");
    Require(sceImeDicDeleteUserDics(1) == 0, "delete user dics user 1");

    Require(sceImeDicGetWords(1, 1, reinterpret_cast<ImeDictionaryWord*>(outBuf.data())) == 0, "get words user 1 after delete");
    Require(std::memcmp(outBuf.data(), emptyWord.data(), DictionaryWordSize) == 0, "user 1 cleared");

    Require(sceImeDicGetWords(2, 1, reinterpret_cast<ImeDictionaryWord*>(outBuf.data())) == 0, "get words user 2 unaffected");
    Require(std::memcmp(outBuf.data(), wordC.data(), DictionaryWordSize) == 0, "user 2 preserved");
    Require(sceImeDicDeleteUserDics(2) == 0, "cleanup user 2 dics");

    const std::size_t fullDictionaries = DictionaryMaxTotalWords / DictionaryMaxWords;
    for (std::size_t dic = 0; dic < fullDictionaries; ++dic) {
        for (std::size_t idx = 0; idx < DictionaryMaxWords; ++idx) {
            std::array<std::uint8_t, DictionaryWordSize> entry{};
            entry[0] = static_cast<std::uint8_t>((dic & 0xffu) + 1u);
            entry[1] = static_cast<std::uint8_t>((idx & 0xffu) + 1u);
            entry[2] = 0x99;
            Require(sceImeDicAddWord(10, static_cast<std::uint64_t>(dic + 1), reinterpret_cast<const ImeDictionaryWord*>(entry.data())) == 0,
                    "fill process-wide dictionary store");
        }
    }
    std::array<std::uint8_t, DictionaryWordSize> aggregateOverflowWord{};
    aggregateOverflowWord[0] = 0xaa;
    aggregateOverflowWord[1] = 0xbb;
    Require(sceImeDicAddWord(10, static_cast<std::uint64_t>(fullDictionaries + 1),
                             reinterpret_cast<const ImeDictionaryWord*>(aggregateOverflowWord.data())) == ErrorNoMemory,
            "aggregate dictionary limit returns ErrorNoMemory for new selector");
    Require(sceImeDicAddWord(11, 1, reinterpret_cast<const ImeDictionaryWord*>(aggregateOverflowWord.data())) == ErrorNoMemory,
            "aggregate dictionary limit returns ErrorNoMemory across users");

    std::array<std::uint8_t, DictionaryWordSize> firstEntry{};
    firstEntry[0] = 1;
    firstEntry[1] = 1;
    firstEntry[2] = 0x99;
    Require(sceImeDicDeleteWord(10, 1, reinterpret_cast<const ImeDictionaryWord*>(firstEntry.data())) == 0,
            "delete one word to free aggregate capacity");
    Require(sceImeDicAddWord(11, 1, reinterpret_cast<const ImeDictionaryWord*>(aggregateOverflowWord.data())) == 0,
            "add word succeeds after freeing one slot");
    Require(sceImeDicAddWord(11, 2, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == ErrorNoMemory,
            "aggregate dictionary limit enforced again after refill");
    Require(sceImeDicDeleteUserDics(10) == 0, "cleanup user 10 dics");
    Require(sceImeDicDeleteUserDics(11) == 0, "cleanup user 11 dics");
    Require(sceImeDicAddWord(11, 2, reinterpret_cast<const ImeDictionaryWord*>(wordA.data())) == 0,
            "add word succeeds after bulk delete frees aggregate capacity");
    Require(sceImeDicDeleteUserDics(11) == 0, "final cleanup user 11 dics");
}

void CheckVshApi() {
    alignas(8) std::array<std::uint8_t, VshParamSize> paramBytes{};
    paramBytes[0] = 1;
    const auto* param = reinterpret_cast<const ImeVshParameter*>(paramBytes.data());
    ImeVshContext* ctx = nullptr;

    Require(sceImeVshOpen(nullptr, param, u"abc") == ErrorInvalidAddress, "vsh open null ctx out");
    Require(sceImeVshOpen(&ctx, nullptr, u"abc") == ErrorInvalidAddress, "vsh open null param");
    errno = EINVAL;
    Require(sceImeVshOpen(reinterpret_cast<ImeVshContext**>(0x10), param, u"abc") == ErrorInvalidAddress, "vsh open unmapped ctx out");
    Require(errno == EINVAL, "errno preserved on vsh open unmapped ctx");
    Require(sceImeVshOpen(&ctx, reinterpret_cast<const ImeVshParameter*>(0x10), u"abc") == ErrorInvalidAddress, "vsh open unmapped param");
    Require(sceImeVshOpen(&ctx, param, reinterpret_cast<const char16_t*>(0x10)) == ErrorInvalidAddress, "vsh open unmapped text");

    const char16_t badSurrogate[] = {0xd800, 0};
    Require(sceImeVshOpen(&ctx, param, badSurrogate) == ErrorInvalidText, "vsh open unpaired surrogate");
    Require(ctx == nullptr, "ctx unchanged on open failure");

    Require(sceImeVshOpen(&ctx, param, u"hello") == 0, "vsh open valid");
    Require(ctx != nullptr, "vsh open produced context");

    Require(sceImeVshUpdate(nullptr) == ErrorInvalidAddress, "vsh update null");
    Require(sceImeVshUpdate(ctx) == 0, "vsh update valid");

    Require(sceImeVshSetParam(nullptr, param) == ErrorInvalidAddress, "vsh set param null ctx");
    Require(sceImeVshSetParam(ctx, nullptr) == ErrorInvalidAddress, "vsh set param null param");
    Require(sceImeVshSetParam(ctx, reinterpret_cast<const ImeVshParameter*>(0x10)) == ErrorInvalidAddress, "vsh set param unmapped");
    Require(sceImeVshSetParam(ctx, param) == 0, "vsh set param valid");

    PositionAndForm form{};
    Require(sceImeVshGetPanelPositionAndForm(nullptr, &form) == ErrorInvalidAddress, "vsh get form null ctx");
    Require(sceImeVshGetPanelPositionAndForm(ctx, nullptr) == ErrorInvalidAddress, "vsh get form null form");
    Require(sceImeVshGetPanelPositionAndForm(ctx, reinterpret_cast<PositionAndForm*>(0x10)) == ErrorInvalidAddress, "vsh get form unmapped");
    Require(sceImeVshGetPanelPositionAndForm(ctx, &form) == 0, "vsh get form default");
    Require(form.width == 793u && form.height == 408u, "vsh default panel size");

    Require(sceImeVshSetPanelPosition(nullptr, 10.0f, 20.0f, 0, 0) == ErrorInvalidAddress, "vsh set pos null ctx");
    Require(sceImeVshSetPanelPosition(ctx, -1.0f, 20.0f, 0, 0) == ErrorInvalidPosX, "vsh set pos negative x");
    Require(sceImeVshSetPanelPosition(ctx, 3840.0f, 20.0f, 0, 0) == ErrorInvalidPosX, "vsh set pos overflow x");
    Require(sceImeVshSetPanelPosition(ctx, std::numeric_limits<float>::quiet_NaN(), 20.0f, 0, 0) == ErrorInvalidPosX, "vsh set pos nan x");
    Require(sceImeVshSetPanelPosition(ctx, 10.0f, -1.0f, 0, 0) == ErrorInvalidPosY, "vsh set pos negative y");
    Require(sceImeVshSetPanelPosition(ctx, 10.0f, 2160.0f, 0, 0) == ErrorInvalidPosY, "vsh set pos overflow y");
    Require(sceImeVshSetPanelPosition(ctx, 10.0f, 20.0f, 3, 0) == ErrorInvalidHorizontalAlignment, "vsh set pos bad halign");
    Require(sceImeVshSetPanelPosition(ctx, 10.0f, 20.0f, 0, 3) == ErrorInvalidVerticalAlignment, "vsh set pos bad valign");
    Require(sceImeVshSetPanelPosition(ctx, 120.5f, 240.5f, 1, 2) == 0, "vsh set pos valid");
    Require(sceImeVshGetPanelPositionAndForm(ctx, &form) == 0, "vsh get form after set pos");
    Require(form.posx == 120.5f && form.posy == 240.5f && form.horizontal_alignment == 1u && form.vertical_alignment == 2u, "vsh form reflects set pos");

    Require(sceImeVshUpdateContext(nullptr, u"world", 5) == ErrorInvalidAddress, "vsh update context null ctx");
    Require(sceImeVshUpdateContext(ctx, badSurrogate, 0) == ErrorInvalidText, "vsh update context bad text");
    Require(sceImeVshUpdateContext(ctx, u"world", 6) == ErrorInvalidParam, "vsh update context caret out of range");
    Require(sceImeVshUpdateContext(ctx, u"world", 3) == 0, "vsh update context valid");
    Require(sceImeVshUpdateContext2(ctx, nullptr, 2) == 0, "vsh update context2 caret only");
    Require(sceImeVshUpdateContext2(ctx, nullptr, 10) == ErrorInvalidParam, "vsh update context2 caret out of range");

    Require(sceImeVshNotifySetText(nullptr, u"text", 4) == ErrorInvalidAddress, "vsh notify set text null ctx");
    Require(sceImeVshNotifySetText(ctx, nullptr, 4) == ErrorInvalidAddress, "vsh notify set text null text");
    Require(sceImeVshNotifySetText(ctx, reinterpret_cast<const char16_t*>(0x10), 4) == ErrorInvalidAddress, "vsh notify set text unmapped");
    Require(sceImeVshNotifySetText(ctx, badSurrogate, 1) == ErrorInvalidText, "vsh notify set text bad surrogate");
    Require(sceImeVshNotifySetText(ctx, u"abcdef", 4) == 0, "vsh notify set text valid");

    Require(sceImeVshSetSelectionText(nullptr, u"ab", 2) == ErrorInvalidAddress, "vsh set selection null ctx");
    Require(sceImeVshSetSelectionText(ctx, nullptr, 2) == ErrorInvalidAddress, "vsh set selection null text");
    Require(sceImeVshSetSelectionText(ctx, badSurrogate, 1) == ErrorInvalidText, "vsh set selection bad surrogate");
    Require(sceImeVshSetSelectionText(ctx, u"ab", 2) == 0, "vsh set selection valid");

    ImeVshCaretGeometry caretGeo{10, 20, 30, 2};
    ImeVshTextGeometry textGeo{1, 2, 100, 24};
    Require(sceImeVshSetCaretGeometry(ctx, nullptr) == ErrorInvalidAddress, "vsh caret geo null");
    Require(sceImeVshSetCaretGeometry(ctx, reinterpret_cast<const ImeVshCaretGeometry*>(0x10)) == ErrorInvalidAddress, "vsh caret geo unmapped");
    Require(sceImeVshSetCaretGeometry(ctx, &caretGeo) == 0, "vsh caret geo valid");

    Require(sceImeVshSetPreeditGeometry(ctx, nullptr) == ErrorInvalidAddress, "vsh preedit geo null");
    Require(sceImeVshSetPreeditGeometry(ctx, reinterpret_cast<const ImeVshTextGeometry*>(0x10)) == ErrorInvalidAddress, "vsh preedit geo unmapped");
    Require(sceImeVshSetPreeditGeometry(ctx, &textGeo) == 0, "vsh preedit geo valid");

    Require(sceImeVshSetSelectGeometry(ctx, nullptr) == ErrorInvalidAddress, "vsh select geo null");
    Require(sceImeVshSetSelectGeometry(ctx, reinterpret_cast<const ImeVshTextGeometry*>(0x10)) == ErrorInvalidAddress, "vsh select geo unmapped");
    Require(sceImeVshSetSelectGeometry(ctx, &textGeo) == 0, "vsh select geo valid");

    const std::array<std::uint8_t, 16> rawInfo{1, 2, 3, 4};
    Require(sceImeVshSendTextInfo(ctx, nullptr, 4) == ErrorInvalidAddress, "vsh send text info null");
    Require(sceImeVshSendTextInfo(ctx, reinterpret_cast<const void*>(0x10), 4) == ErrorInvalidAddress, "vsh send text info unmapped");
    Require(sceImeVshSendTextInfo(ctx, rawInfo.data(), 70000) == ErrorInvalidParam, "vsh send text info too large");
    Require(sceImeVshSendTextInfo(ctx, nullptr, 0) == 0, "vsh send text info zero size");
    Require(sceImeVshSendTextInfo(ctx, rawInfo.data(), static_cast<std::uint32_t>(rawInfo.size())) == 0, "vsh send text info valid");

    Require(sceImeVshInformConfirmdString(ctx, nullptr, 1) == ErrorInvalidAddress, "vsh inform confirmed null");
    Require(sceImeVshInformConfirmdString(ctx, badSurrogate, 1) == ErrorInvalidText, "vsh inform confirmed bad surrogate");
    Require(sceImeVshInformConfirmdString(ctx, u"done", 1) == 0, "vsh inform confirmed valid");
    Require(sceImeVshInformConfirmdString2(ctx, u"done2", 1, 2, 3) == 0, "vsh inform confirmed2 valid");

    Require(sceImeVshNotifyCurrentTextInfo(ctx, nullptr, 0, 0, 0, 0, 0) == ErrorInvalidAddress, "vsh current text info null");
    Require(sceImeVshNotifyCurrentTextInfo(ctx, u"abcdef", -1, 0, 0, 0, 0) == ErrorInvalidParam, "vsh current text info negative caret");
    Require(sceImeVshNotifyCurrentTextInfo(ctx, u"abcdef", 7, 0, 0, 0, 0) == ErrorInvalidParam, "vsh current text info caret overflow");
    Require(sceImeVshNotifyCurrentTextInfo(ctx, u"abcdef", 4, 1, 3, 0, 0) == 0, "vsh current text info valid");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"bcd") == 0, "not auto reconverting before reconvert notify");

    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, u"abcdef", 4, 1, 3, 0, 0, 1) == 0, "vsh reconvert text info valid");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"bcd") == 1, "auto reconverting matches preedit");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"xyz") == 0, "auto reconverting mismatch");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, nullptr) == ErrorInvalidAddress, "auto reconverting null text");

    const char16_t emojiText[] = {0xd83d, 0xde00, 0};
    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, emojiText, 2, 0, 1, 0, 0, 1) == ErrorInvalidParam, "preedit end splits surrogate pair");
    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, emojiText, 2, 1, 1, 0, 0, 1) == ErrorInvalidParam, "preedit start splits surrogate pair");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"bcd") == 1, "rejected surrogate split keeps prior preedit");
    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, emojiText, 2, 0, 2, 0, 0, 1) == 0, "preedit full surrogate pair valid");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, emojiText) == 1, "auto reconverting matches full surrogate pair");
    Require(sceImeVshConfirmPreedit(ctx) == 0, "confirm full surrogate pair preedit");
    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, u"abcdef", 4, 1, 3, 0, 0, 1) == 0, "restore preedit for caret test");

    Require(sceImeVshSetCaretIndexInPreedit(ctx, -1) == ErrorInvalidParam, "preedit caret negative");
    Require(sceImeVshSetCaretIndexInPreedit(ctx, 4) == ErrorInvalidParam, "preedit caret out of range");
    Require(sceImeVshSetCaretIndexInPreedit(ctx, 2) == 0, "preedit caret valid");

    alignas(8) std::array<std::uint8_t, PreeditMetaInfoSize> metaBytes{1, 2, 3, 4, 5, 6, 7, 8};
    Require(sceImeVshNotifyPreeditMetaInfo(ctx, nullptr) == ErrorInvalidAddress, "preedit meta info null");
    Require(sceImeVshNotifyPreeditMetaInfo(ctx, reinterpret_cast<const ImePreeditMetaInfo*>(0x10)) == ErrorInvalidAddress, "preedit meta info unmapped");
    Require(sceImeVshNotifyPreeditMetaInfo(ctx, reinterpret_cast<const ImePreeditMetaInfo*>(metaBytes.data())) == 0, "preedit meta info valid");

    Require(sceImeVshConfirmPreedit(ctx) == 0, "vsh confirm preedit");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"bcd") == 0, "auto reconverting cleared after confirm");
    Require(sceImeVshSetCaretIndexInPreedit(ctx, 1) == ErrorInvalidParam, "preedit empty after confirm");

    Require(sceImeVshNotifyCurrentTextInfoForReconvertText(ctx, u"hello", 5, 0, 5, 0, 0, 1) == 0, "re-populate preedit");
    Require(sceImeVshClearPreedit(ctx) == 0, "vsh clear preedit");
    Require(sceImeVshCheckAutoReConvertingPreeditText(ctx, u"hello") == 0, "cleared preedit no longer auto reconverting");

    Require(sceImeVshNotifyDeleteText(ctx, nullptr, -1, 0) == ErrorInvalidParam, "vsh delete text negative len");
    Require(sceImeVshNotifyDeleteText(ctx, nullptr, 2, 0) == 0, "vsh delete text in-place");
    Require(sceImeVshNotifyDeleteText(ctx, u"he", 2, 0) == 0, "vsh delete text sync");

    Require(sceImeVshNotifyUpdateCaretText(ctx, nullptr, -1, 0) == ErrorInvalidParam, "vsh update caret text negative len");
    Require(sceImeVshNotifyUpdateCaretText(ctx, u"hello", 5, 3) == 0, "vsh update caret text valid");

    Require(sceImeVshClose(nullptr) == ErrorInvalidAddress, "vsh close null");
    Require(sceImeVshClose(ctx) == 0, "vsh close valid");
    Require(sceImeVshClose(ctx) == ErrorNotOpened, "vsh close double-close");
    Require(sceImeVshUpdate(ctx) == ErrorNotOpened, "vsh update after close");
    Require(sceImeVshGetPanelPositionAndForm(ctx, &form) == ErrorNotOpened, "vsh get form after close");

    ImeVshContext* reopened = nullptr;
    Require(sceImeVshOpen(&reopened, param, u"fresh") == 0, "vsh reopen valid");
    Require(reopened != nullptr && reopened != ctx, "vsh handle not reused after close");
    Require(sceImeVshClose(ctx) == ErrorNotOpened, "stale closed handle cannot erase reopened context");
    Require(sceImeVshUpdate(reopened) == 0, "reopened context remains active");
    Require(sceImeVshClose(reopened) == 0, "close reopened vsh context");

    std::vector<ImeVshContext*> contexts;
    contexts.reserve(MaxVshContexts);
    for (std::size_t i = 0; i < MaxVshContexts - 1; ++i) {
        ImeVshContext* handle = nullptr;
        Require(sceImeVshOpen(&handle, param, u"slot") == 0, "open vsh context up to limit minus one");
        Require(handle != nullptr, "opened vsh handle non-null");
        contexts.push_back(handle);
    }
    Require(sceImeVshOpen(reinterpret_cast<ImeVshContext**>(0x10), param, u"bad-out") == ErrorInvalidAddress,
            "failed CopyOut rolls back vsh slot");
    ImeVshContext* lastHandle = nullptr;
    Require(sceImeVshOpen(&lastHandle, param, u"last") == 0, "open final vsh context slot");
    Require(lastHandle != nullptr, "final vsh handle non-null");
    contexts.push_back(lastHandle);

    ImeVshContext* overflowHandle = reinterpret_cast<ImeVshContext*>(0x1234);
    Require(sceImeVshOpen(&overflowHandle, param, u"overflow") == ErrorNoMemory,
            "vsh open at limit returns ErrorNoMemory");
    Require(overflowHandle == reinterpret_cast<ImeVshContext*>(0x1234),
            "vsh output handle unchanged on ErrorNoMemory");

    Require(sceImeVshClose(contexts.back()) == 0, "close one vsh context to free slot");
    contexts.pop_back();
    ImeVshContext* replacementHandle = nullptr;
    Require(sceImeVshOpen(&replacementHandle, param, u"replacement") == 0,
            "vsh open succeeds after closing one context");
    Require(replacementHandle != nullptr, "replacement vsh handle non-null");
    contexts.push_back(replacementHandle);

    for (ImeVshContext* handle : contexts) {
        Require(sceImeVshClose(handle) == 0, "close pooled vsh context");
    }
}

}

int main() {
    CheckModuleLifecycle();
    CheckKeyboardInternalAndUpdate();
    CheckDictionaryApi();
    CheckVshApi();
    return 0;
}
