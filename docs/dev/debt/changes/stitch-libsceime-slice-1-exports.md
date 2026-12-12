# libSceIme

## change [sceImeVshUpdate, sceImeVshClose, sceImeVshSetParam, sceImeVshGetPanelPositionAndForm, sceImeVshSetPanelPosition]

- [sceImeVshOpen, sceImeVshClose, sceImeVshUpdate, sceImeVshSetParam, sceImeVshGetPanelPositionAndForm, sceImeVshSetPanelPosition](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - implemented as host-managed `ImeVshContext` handles with 256-byte parameter storage, UTF-16 text validation, and panel position/form tracking (`793x408` default size, coordinates clamped to `3840x2160`, alignment `0..2`). Console VSH IPC framing and exact error precedence remain unmeasured. Closes when: measured on a PS5

## change [sceImeVshUpdateContext, sceImeVshUpdateContext2, sceImeVshNotifySetText, sceImeVshSetSelectionText, sceImeVshInformConfirmdString, sceImeVshInformConfirmdString2, sceImeVshNotifyDeleteText, sceImeVshNotifyUpdateCaretText]

- [sceImeVshUpdateContext, sceImeVshUpdateContext2, sceImeVshNotifySetText, sceImeVshSetSelectionText, sceImeVshInformConfirmdString, sceImeVshInformConfirmdString2, sceImeVshNotifyDeleteText, sceImeVshNotifyUpdateCaretText](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - update host `ImeVshContext` UTF-16 text, caret, selection, and confirmed-string state with surrogate-pair validation and guest pointer checks. Exact console VSH parameter indices and IPC side effects remain unmeasured. Closes when: measured on a PS5

## change [sceImeVshClearPreedit, sceImeVshConfirmPreedit, sceImeVshSetCaretIndexInPreedit, sceImeVshSetCaretGeometry, sceImeVshSetPreeditGeometry, sceImeVshSetSelectGeometry, sceImeVshSendTextInfo, sceImeVshCheckAutoReConvertingPreeditText, sceImeVshNotifyPreeditMetaInfo]

- [sceImeVshClearPreedit, sceImeVshConfirmPreedit, sceImeVshSetCaretIndexInPreedit, sceImeVshSetCaretGeometry, sceImeVshSetPreeditGeometry, sceImeVshSetSelectGeometry, sceImeVshSendTextInfo, sceImeVshCheckAutoReConvertingPreeditText, sceImeVshNotifyPreeditMetaInfo](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - manage host `ImeVshContext` preedit, reconversion, 16-byte geometry structs, 8-byte preedit metadata, and raw text-info payloads. Console VSH rendering and clipping behaviour remain unmeasured. Closes when: measured on a PS5

## change [sceImeKeyboardUpdate, sceImeKeyboardOpenInternal]

- [sceImeKeyboardUpdate, sceImeKeyboardOpenInternal](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - share the per-user `KeyboardSession` table with `sceImeKeyboardOpen`; `sceImeKeyboardUpdate` drains queued events for matching handlers and returns `0x80bc0002` when no keyboard is open or `0x80bc0022` for a null handler. Console keyboard event delivery remains unmeasured. Closes when: measured on a PS5

## change [InitializeImeModule, FinalizeImeModule]

- [InitializeImeModule, FinalizeImeModule](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - track module initialization state and release any active IME session, open keyboards, and VSH contexts on finalize. Console module entry-point error codes remain unmeasured. Closes when: measured on a PS5

## change [sceImeDicGetWords, sceImeDicAddWord, sceImeDicDeleteWord, sceImeDicReplaceWord, sceImeDicDeleteLearnDics, sceImeDicDeleteUserDics]

- [sceImeDicGetWords, sceImeDicAddWord, sceImeDicDeleteWord, sceImeDicReplaceWord, sceImeDicDeleteLearnDics, sceImeDicDeleteUserDics](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) - backed by an in-memory per-user, per-dictionary store using 224-byte records and a 50-record (11200-byte) `GetWords` buffer. Persistence across runs, learned-dictionary population, and exact console error codes remain unmeasured. Closes when: measured on a PS5
