# libSceNKWebKit

## add Functional

- [WebCore::ScrollableArea methods](../../../core/libs/prx/libSceNKWebKit/src/ScrollableAreaMethods.cpp) (libSceNKWebKit) - unverified on console; follows PS5-WebKit-11.x (`80f77e94`) `ScrollableArea.cpp`/`ScrollbarsController.h` and `WebKit@c55364d5` (`adjustScrollStepForFixedContent`). Implements 37 exports using a mutex-guarded host side-table keyed by `this` (avoiding 3.20 vs 11.x layout assumptions): lifecycle (`C2`/`D0`/`D1`/`D2`), offset/position/origin math, edge predicates, contents/intrusion/visible-rect queries, live resize, scrollbar attach/detach/style, and PlayStation base `ScrollbarsController` hooks; invalid guest pointers fault via `GuestFault_nid_no_patch`. The other 6 exports (`scrollAnimator`, `handleWheelEvent`, `scrollToOffsetWithAnimation`, `scroll`, `invalidateScrollbar`, `invalidateScrollCorner`) stay `NotImplemented` pending `ScrollAnimator`/`Scrollbar`/`GraphicsLayer`.

## remove | `_ZN7WebCore14ScrollableArea15contentsResizedEv` | `srbMS5I5r+w` |

## remove | `_ZN7WebCore14ScrollableArea15didAddScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE` | `W0VwyqKSJy4` |

## remove | `_ZN7WebCore14ScrollableArea17willEndLiveResizeEv` | `jadS3Vb4gdk` |

## remove | `_ZN7WebCore14ScrollableArea19willRemoveScrollbarEPNS_9ScrollbarENS_20ScrollbarOrientationE` | `zYdHFbS40bA` |

## remove | `_ZN7WebCore14ScrollableArea19willStartLiveResizeEv` | `le8u-T8QXYQ` |

## remove | `_ZN7WebCore14ScrollableArea21scrollbarStyleChangedENS_14ScrollbarStyleEb` | `xUt7yXvFz3M` |

## remove | `_ZN7WebCore14ScrollableArea24setScrollbarOverlayStyleENS_21ScrollbarOverlayStyleE` | `Nl2rJlORyIc` |

## remove | `_ZN7WebCore14ScrollableArea27availableContentSizeChangedENS0_25AvailableSizeChangeReasonE` | `97V-KpyIRRw` |

## remove | `_ZN7WebCore14ScrollableArea27notifyScrollPositionChangedERKNS_8IntPointE` | `7nhDWYNO3lw` |

## remove | `_ZN7WebCore14ScrollableArea28setScrollOffsetFromInternalsERKNS_8IntPointE` | `IqcrfZx0zKs` |

## remove | `_ZN7WebCore14ScrollableArea30scrollToOffsetWithoutAnimationERKNS_10FloatPointENS_14ScrollClampingE` | `3JU1ZUdvOO8` |

## remove | `_ZN7WebCore14ScrollableAreaC2Ev` | `8DA2XBZ-VqY` |

## remove | `_ZN7WebCore14ScrollableAreaD0Ev` | `BVaird4y-R8` |

## remove | `_ZN7WebCore14ScrollableAreaD1Ev` | `OC-U7LadwqI` |

## remove | `_ZN7WebCore14ScrollableAreaD2Ev` | `Rl7DmeuWZ08` |

## remove | `_ZNK7WebCore14ScrollableArea12scrollOffsetEv` | `Wk00PLpcA8M` |

## remove | `_ZNK7WebCore14ScrollableArea13scrolledToTopEv` | `ERhlT6vYvfA` |

## remove | `_ZNK7WebCore14ScrollableArea14scrolledToLeftEv` | `u9XQPaGXOiI` |

## remove | `_ZNK7WebCore14ScrollableArea15scrolledToRightEv` | `wnmjinMVP1o` |

## remove | `_ZNK7WebCore14ScrollableArea16scrolledToBottomEv` | `5H2j5vefKBg` |

## remove | `_ZNK7WebCore14ScrollableArea17totalContentsSizeEv` | `tWKhEaNvFCc` |

## remove | `_ZNK7WebCore14ScrollableArea18scrollbarIntrusionEv` | `UxRFBHALbSI` |

## remove | `_ZNK7WebCore14ScrollableArea18visibleContentRectENS0_26VisibleContentRectBehaviorE` | `W6uqyYgfehY` |

## remove | `_ZNK7WebCore14ScrollableArea20contentAreaWillPaintEv` | `ris-XwSqzyM` |

## remove | `_ZNK7WebCore14ScrollableArea21mouseEnteredScrollbarEPNS_9ScrollbarE` | `etZLnoayRdo` |

## remove | `_ZNK7WebCore14ScrollableArea21scrollbarsCanBeActiveEv` | `mBMPV-oC2EU` |

## remove | `_ZNK7WebCore14ScrollableArea22mouseExitedContentAreaEv` | `J6I-dnVtvEc` |

## remove | `_ZNK7WebCore14ScrollableArea23mouseEnteredContentAreaEv` | `xUxaNqgIvEI` |

## remove | `_ZNK7WebCore14ScrollableArea23mouseMovedInContentAreaEv` | `xXe+Dc3g6Lc` |

## remove | `_ZNK7WebCore14ScrollableArea24scrollOffsetFromPositionENS_8IntPointE` | `fsf54xvCbtM` |

## remove | `_ZNK7WebCore14ScrollableArea24scrollPositionFromOffsetENS_8IntPointE` | `0GkIAcBgKFg` |

## remove | `_ZNK7WebCore14ScrollableArea26reachableTotalContentsSizeEv` | `5TazKXr9t+Q` |

## remove | `_ZNK7WebCore14ScrollableArea26visibleContentRectInternalENS0_36VisibleContentRectIncludesScrollbarsENS0_26VisibleContentRectBehaviorE` | `ODZh5zCuc9E` |

## remove | `_ZNK7WebCore14ScrollableArea32verticalScrollbarStateForTestingEv` | `tlIqwG4H+zs` |

## remove | `_ZNK7WebCore14ScrollableArea34horizontalScrollbarStateForTestingEv` | `tyIYDSPN1WA` |

## remove | `_ZNK7WebCore14ScrollableArea37visibleContentRectIncludingScrollbarsENS0_26VisibleContentRectBehaviorE` | `ya10xz-PpUs` |
