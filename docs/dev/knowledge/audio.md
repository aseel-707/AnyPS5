# Audio

Sound in God of War Ragnarök (`PPSA08330`) and other titles on Windows: AudioOut2 contexts and ports, AJM decoders and the SDL host output. Reports for this area go on issue 365.

## AudioOut2 mixing

### 2026-12-27: object ports played in the centre
- Problem: every AudioOut2 object port (type 0x100, mono) was mixed into both host channels at full level, whatever position the title gave it, so 3D sounds had no left or right. Found by code reading, not heard in a game.
- Cause: `sceAudioOut2PortSetAttributes` kept only attributes 0 (PCM) and 1 (volume) and ignored the rest.
- Fix: attribute 3 (x, y, z floats, from KytyPS5) on a mono object port now pans it by its horizontal direction. Distance, height and spread are not modelled.
- PRs: see issue 365 (draft, `[needs game test]`).
- Numbers: none yet. God of War Ragnarök's attribute ids are not traced yet; run it once with `APS5_TRACE_AUDIOOUT2=1`.
- Status: draft.
- Do not change: a port that never set a position still plays in the centre at the old level, and `sceAudioOut2UserGetSupportedAttributes` still reports only data and volume.
