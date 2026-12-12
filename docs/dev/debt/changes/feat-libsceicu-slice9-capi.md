# libSceIcu

## add Functional
- [udtitvfmt_formatCalendarToResult](../../../core/libs/prx/libSceIcu/DateIntervalFormat.cpp) authenticates `formatter`/`result` and validates null `UCalendar*`, but throws `NotImplemented_nid_no_patch` on non-null `UCalendar*` until `ucal_open` provides authenticated calendar handles.
- [uenum_openFromStringEnumeration](../../../core/libs/prx/libSceIcu/LegacyExports.cpp) remains `NotImplemented_nid_no_patch` because it takes a guest C++ `icu_68::StringEnumeration*` whose ABI layout is unrecovered.
