# libSceNKWebKit

## add Functional

- [WebCore::Settings state table](../../../core/libs/prx/libSceNKWebKit/src/Settings.cpp) (libSceNKWebKit) - not compared with a console module. The 15 paired `WebCore::Settings` getters, bool setters, and `WTF::Optional<bool>` inspector overrides store per-instance state in a bounded host map (`4096` live entries) keyed by guest `Settings*` and `(vptr, m_page)` header (PS5 `SettingsValues` offsets are unrecovered). Setters throw `NotImplemented` before mutating when `m_page` at offset 8 is non-null (instead of running `Page` invalidation) or when the 4096-entry cap is full after pruning unreadable/reused entries; address reuse with identical `(vptr, m_page)` cannot be distinguished without a `Settings` ctor/dtor export. `WTF::Optional<bool>` is taken by address (`engaged` at 0, `value` at 1); null or unreadable `self`/`overrideValue` pointers fault via `GuestFault_nid_no_patch`. Closes when: console `SettingsValues` offsets and `Page` invalidation side effects are measured.

## remove | `_ZN7WebCore8Settings16setImagesEnabledEb` | `BJKpbkn0Rto` |

## remove | `_ZN7WebCore8Settings19setShowDebugBordersEb` | `2RVlVZ1oJAw` |

## remove | `_ZN7WebCore8Settings21setShowRepaintCounterEb` | `14QyV2LP+tE` |

## remove | `_ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb` | `Pays4s+a5y8` |

## remove | `_ZN7WebCore8Settings31setICECandidateFilteringEnabledEb` | `sJrQ1OIhBYw` |

## remove | `_ZNK7WebCore8Settings16areImagesEnabledEv` | `nNudbOEqKVI` |

## remove | `_ZNK7WebCore8Settings16showDebugBordersEv` | `jXkt81d8RC8` |

## remove | `_ZNK7WebCore8Settings18showRepaintCounterEv` | `1xbdPOXWMkY` |

## remove | `_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv` | `yP8syAvWyWI` |

## remove | `_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv` | `4QzvMaxdGlw` |
