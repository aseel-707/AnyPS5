# libSceNKWebKit

## add Functional

- [WebCore::ScrollableArea methods](../../../core/libs/prx/libSceNKWebKit/src/ScrollableAreaMethods.cpp) (libSceNKWebKit) - unverified on console; follows PS5-WebKit-11.x (`80f77e94`) and `WebKit@c55364d5`. Implements 19 self-contained exports via a mutex-guarded host side-table keyed by `this` (rejecting new admissions above 65,536 via `NotImplemented_nid_no_patch` without evicting live records): `C2`/`D1`/`D2`, live resize, scrollbar attach/detach/overlay style, `contentsResized`, `availableContentSizeChanged`, `adjustScrollStepForFixedContent`, and base `ScrollbarsController` hooks (validating `sret` for `*ScrollbarStateForTesting`); invalid guest pointers fault via `GuestFault_nid_no_patch`. The remaining 24 exports throw `NotImplemented` pending validated `WTF::fastFree` ownership (`D0`), guest vtable/scroll-origin access (`scrollOffsetFromPosition`/`scrollPositionFromOffset`, geometry, scroll mutators, `scrollbarStyleChanged`), and `ScrollAnimator`/`Scrollbar`/`GraphicsLayer`.

## remove | `_ZN7WebCore14ScrollableArea15contentsResizedEv` | `srbMS5I5r+w` |

## remove | `_ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE` | `W0VwyqKSJy4` |

## remove | `_ZN7WebCore14ScrollableArea17willEndLiveResizeEv` | `jadS3Vb4gdk` |

## remove | `_ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE` | `zYdHFbS40bA` |

## remove | `_ZN7WebCore14ScrollableArea19willStartLiveResizeEv` | `le8u-T8QXYQ` |

## remove | `_ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE` | `Nl2rJlORyIc` |

## remove | `_ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE` | `97V-KpyIRRw` |

## remove | `_ZN7WebCore14ScrollableAreaC2Ev` | `8DA2XBZ-VqY` |

## remove | `_ZN7WebCore14ScrollableAreaD1Ev` | `OC-U7LadwqI` |

## remove | `_ZN7WebCore14ScrollableAreaD2Ev` | `Rl7DmeuWZ08` |

## remove | `_ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv` | `ris-XwSqzyM` |

## remove | `_ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE` | `etZLnoayRdo` |

## remove | `_ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv` | `mBMPV-oC2EU` |

## remove | `_ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv` | `J6I-dnVtvEc` |

## remove | `_ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv` | `xUxaNqgIvEI` |

## remove | `_ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv` | `xXe+Dc3g6Lc` |

## remove | `_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv` | `tlIqwG4H+zs` |

## remove | `_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv` | `tyIYDSPN1WA` |
