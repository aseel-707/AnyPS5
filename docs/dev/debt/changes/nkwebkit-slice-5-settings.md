# libSceNKWebKit

## add Functional

- [WebCore::Settings state table](../../../core/libs/prx/libSceNKWebKit/src/Settings.cpp) (libSceNKWebKit) - not compared with a console module. The 56 `WebCore::Settings` getters, setters, and `WTF::Optional<bool>` inspector overrides store per-instance values in a host-side map keyed by guest `Settings*` (because PS5 `SettingsValues` field offsets are unrecovered) and omit `Page`/frame style, layout, compositor, and timer invalidation callbacks. `WTF::Optional<bool>` uses engaged at byte 0 and value at byte 1; null or unreadable guest pointers (`self`, `WTF::String`, `WTF::URL`, `StringImpl`) fault through `GuestFault_nid_no_patch`. Closes when: console `SettingsValues` offsets and invalidation side effects are measured.

## remove | `_ZN7WebCore8Settings16setImagesEnabledEb` | `BJKpbkn0Rto` |

## remove | `_ZN7WebCore8Settings17setPluginsEnabledEb` | `KcsG+O4IWSU` |

## remove | `_ZN7WebCore8Settings18setFrameFlatteningENS_15FrameFlatteningE` | `TJkl66wcxuo` |

## remove | `_ZN7WebCore8Settings19setShowDebugBordersEb` | `2RVlVZ1oJAw` |

## remove | `_ZN7WebCore8Settings20setCoreMathMLEnabledEb` | `vBhjjg+rbsQ` |

## remove | `_ZN7WebCore8Settings20setMediaTypeOverrideERKN3WTF6StringE` | `y5C1ublO8hg` |

## remove | `_ZN7WebCore8Settings21setColorFilterEnabledEb` | `D189LBn9o-0` |

## remove | `_ZN7WebCore8Settings21setShowRepaintCounterEb` | `14QyV2LP+tE` |

## remove | `_ZN7WebCore8Settings23setUsesBackForwardCacheEb` | `TlX0LQPNYFs` |

## remove | `_ZN7WebCore8Settings24setDNSPrefetchingEnabledEb` | `-aG0k61CdWY` |

## remove | `_ZN7WebCore8Settings24setTextAreasAreResizableEb` | `WxVd11+n+HQ` |

## remove | `_ZN7WebCore8Settings24setVisualViewportEnabledEb` | `Wxxk5GbijWc` |

## remove | `_ZN7WebCore8Settings25setUserStyleSheetLocationERKN3WTF3URLE` | `uNCARQQDkbg` |

## remove | `_ZN7WebCore8Settings29setAsyncFrameScrollingEnabledEb` | `KdkNXmhyLOM` |

## remove | `_ZN7WebCore8Settings29setAuthorAndUserStylesEnabledEb` | `Pays4s+a5y8` |

## remove | `_ZN7WebCore8Settings30setResourceUsageOverlayVisibleEb` | `xS5S5V+3uQ4` |

## remove | `_ZN7WebCore8Settings31setICECandidateFilteringEnabledEb` | `sJrQ1OIhBYw` |

## remove | `_ZN7WebCore8Settings32setAcceleratedCompositingEnabledEb` | `9rw-dYdn3bA` |

## remove | `_ZN7WebCore8Settings32setAsyncOverflowScrollingEnabledEb` | `YWD+zZlCA8k` |

## remove | `_ZN7WebCore8Settings32setShouldAllowUserInstalledFontsEb` | `VsjLgu8EHe8` |

## remove | `_ZN7WebCore8Settings33setFontFallbackPrefersPictographsEb` | `JKsefjJ5H7A` |

## remove | `_ZN7WebCore8Settings35setBackgroundShouldExtendBeyondPageEb` | `bhz5NSDEBqU` |

## remove | `_ZN7WebCore8Settings37setPunchOutWhiteBackgroundsInDarkModeEb` | `50TB0tEQ3g4` |

## remove | `_ZN7WebCore8Settings38setHiddenPageDOMTimerThrottlingEnabledEb` | `4Dp8cC4noCs` |

## remove | `_ZN7WebCore8Settings38setLayoutViewportHeightExpansionFactorEd` | `g8sFOa+vaUU` |

## remove | `_ZN7WebCore8Settings41setAcceleratedCompositedAnimationsEnabledEb` | `1Iv-JJC7joU` |

## remove | `_ZN7WebCore8Settings42setHiddenPageCSSAnimationSuspensionEnabledEb` | `Bja9Lr9ZuyA` |

## remove | `_ZN7WebCore8Settings44setClientCoordinatesRelativeToLayoutViewportEb` | `bWYhKmtyu1M` |

## remove | `_ZN7WebCore8Settings44setHiddenPageDOMTimerThrottlingAutoIncreasesEb` | `4BAhWOEnY4M` |

## remove | `_ZNK7WebCore8Settings15isScriptEnabledEv` | `qDQ3PKPFeKc` |

## remove | `_ZNK7WebCore8Settings16areImagesEnabledEv` | `nNudbOEqKVI` |

## remove | `_ZNK7WebCore8Settings16showDebugBordersEv` | `jXkt81d8RC8` |

## remove | `_ZNK7WebCore8Settings18showRepaintCounterEv` | `1xbdPOXWMkY` |

## remove | `_ZNK7WebCore8Settings18webSecurityEnabledEv` | `ZThM23+9DUQ` |

## remove | `_ZNK7WebCore8Settings23needsSiteSpecificQuirksEv` | `ueZqqz5clfg` |

## remove | `_ZNK7WebCore8Settings26authorAndUserStylesEnabledEv` | `yP8syAvWyWI` |

## remove | `_ZNK7WebCore8Settings28iceCandidateFilteringEnabledEv` | `4QzvMaxdGlw` |
