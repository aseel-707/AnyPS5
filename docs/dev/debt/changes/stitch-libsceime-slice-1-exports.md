# libSceIme

## change [sceImeVshUpdate, sceImeVshClose, sceImeVshSetParam, sceImeVshGetPanelPositionAndForm, sceImeVshSetPanelPosition]

- [sceImeVshOpen, sceImeVshClose, sceImeVshUpdate, sceImeVshSetParam, sceImeVshGetPanelPositionAndForm, sceImeVshSetPanelPosition](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - console VSH IPC framing, parameter validation, coordinate space, and exact error precedence remain unmeasured. The host manages opaque non-reused context handles (capped at 64 live contexts) with 256-byte parameter storage, UTF-16 validation, and panel geometry tracking (default 793x408, coordinates in 3840x2160, alignment 0..2). Closes when: measured on a PS5

## change [sceImeVshUpdateContext, sceImeVshUpdateContext2, sceImeVshNotifySetText, sceImeVshSetSelectionText, sceImeVshInformConfirmdString, sceImeVshInformConfirmdString2, sceImeVshNotifyDeleteText, sceImeVshNotifyUpdateCaretText]

- [sceImeVshUpdateContext, sceImeVshUpdateContext2, sceImeVshNotifySetText, sceImeVshSetSelectionText, sceImeVshInformConfirmdString, sceImeVshInformConfirmdString2, sceImeVshNotifyDeleteText, sceImeVshNotifyUpdateCaretText](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - console VSH IPC side effects, producer/consumer direction, and exact integer parameter meanings remain unmeasured. The host updates UTF-16 text, caret, selection, and confirmed-string state on the opaque VSH context with surrogate-pair and guest-pointer checks. Closes when: measured on a PS5

## change [sceImeVshClearPreedit, sceImeVshConfirmPreedit, sceImeVshSetCaretIndexInPreedit, sceImeVshSetCaretGeometry, sceImeVshSetPreeditGeometry, sceImeVshSetSelectGeometry, sceImeVshSendTextInfo, sceImeVshCheckAutoReConvertingPreeditText, sceImeVshNotifyPreeditMetaInfo]

- [sceImeVshClearPreedit, sceImeVshConfirmPreedit, sceImeVshSetCaretIndexInPreedit, sceImeVshSetCaretGeometry, sceImeVshSetPreeditGeometry, sceImeVshSetSelectGeometry, sceImeVshSendTextInfo, sceImeVshCheckAutoReConvertingPreeditText, sceImeVshNotifyPreeditMetaInfo](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - console VSH rendering, clipping, and geometry validation rules remain unmeasured, and no system-shell preedit is drawn on the host. The host tracks preedit text, reconversion state, 16-byte geometry structs, 8-byte preedit metadata, and raw text-info payloads per VSH context. Closes when: measured on a PS5

## change [sceImeKeyboardUpdate, sceImeKeyboardOpenInternal]

- [sceImeKeyboardUpdate, sceImeKeyboardOpenInternal](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - console keyboard event delivery and the exact relation between `sceImeKeyboardOpenInternal` and `sceImeKeyboardOpen` remain unmeasured. `sceImeKeyboardUpdate` stays `NotImplemented_nid_no_patch` because no IME keyboard event producer exists; `sceImeKeyboardOpenInternal` registers a per-user session in the table shared with `sceImeKeyboardOpen`. Closes when: measured on a PS5

## change [InitializeImeModule, FinalizeImeModule]

- [InitializeImeModule, FinalizeImeModule](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - console module entry-point callers, failure conditions, and error codes remain unmeasured. The host tracks module initialization state and closes active IME sessions, open keyboards, and VSH contexts on finalize. Closes when: measured on a PS5

## change [sceImeDicGetWords, sceImeDicAddWord, sceImeDicDeleteWord, sceImeDicReplaceWord, sceImeDicDeleteLearnDics, sceImeDicDeleteUserDics]

- [sceImeDicGetWords, sceImeDicAddWord, sceImeDicDeleteWord, sceImeDicReplaceWord, sceImeDicDeleteLearnDics, sceImeDicDeleteUserDics](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - persistence across runs, dictionary selector values, 224-byte record field layout, and exact console error codes remain unmeasured; as a known host limitation, nothing populates `g_learnDictionaries`, so `sceImeDicDeleteLearnDics` only ever sees an empty store. User-dictionary calls use an in-memory per-user store (224-byte records, 50-record `GetWords` buffer, 1000-record process-wide cap). Closes when: measured on a PS5
