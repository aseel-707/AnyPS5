# libSceIcu

## change [ICU collator exports](../../../core/libs/prx/libSceIcu/Collator.cpp)

- [ICU collator exports](../../../core/libs/prx/libSceIcu/Collator.cpp) (`ucol_open`, `ucol_close`, `ucol_getAttribute`, `ucol_setAttribute`, `ucol_getStrength`, `ucol_setStrength`, `ucol_strcoll`, `ucol_strcollUTF8`, `ucol_strcollIter`, `ucol_getReorderCodes`, `ucol_getRules`, `ucol_getTailoredSet`, `ucol_getContractionsAndExpansions`, `ucol_getKeywordValues`, `ucol_getKeywordValuesForLocale`) delegate to vendored ICU 78.1 `icu_i18n` rather than console ICU 68.2; unverified on a console. Invalid or unmapped guest pointers, forged handles, and negative `ucol_getAvailable` indices fault via `GuestFault_nid_no_patch`. Closes when: compared against a PS5 console.

## add Functional

- [ICU currency exports](../../../core/libs/prx/libSceIcu/Currency.cpp) (`ucurr_countCurrencies`, `ucurr_forLocale`, `ucurr_forLocaleAndDate`, `ucurr_getDefaultFractionDigits`, `ucurr_getDefaultFractionDigitsForUsage`, `ucurr_getKeywordValuesForLocale`, `ucurr_getName`, `ucurr_getNumericCode`, `ucurr_getPluralName`, `ucurr_getRoundingIncrement`, `ucurr_getRoundingIncrementForUsage`, `ucurr_isAvailable`, `ucurr_openISOCurrencies`, `ucurr_register`, `ucurr_unregister`) delegate to vendored ICU 78.1 `icu_common` rather than console ICU 68.2; unverified on a console. Invalid guest pointers fault via `GuestFault_nid_no_patch`. `ucurr_countCurrencies` and `ucurr_forLocaleAndDate` throw `NotImplemented_nid_no_patch` when a locale's `CurrencyMap` contains an entry missing `from` (or missing `to` when `size > 2`, such as `en_US`'s `USN` entry) to avoid an upstream ICU 78.1 null dereference while console behavior is unknown. Closes when: compared against a PS5 console.
