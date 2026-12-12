# libSceNKWebKit

## add Functional

- [WebCore::HitTestResult lifecycle and DOM accessors](../../../core/libs/prx/libSceNKWebKit/src/WebCoreHitTestResult.cpp) (libSceNKWebKit) - unverified on console; the 136-byte `HitTestResult`, 24-byte `ListHashSet`, and 16-byte `TreeScope` layouts follow PS5-WebKit-11.x (`80f77e94`). Implements 20 exports (`C1`/`C2` default, `LayoutPoint`, padded `LayoutPoint`, `HitTestLocation`, `LayoutRect`, copy; `D1`/`D2`; `operator=`; `setInnerNode`; `listBasedTestResult`; `innerNonSharedElement`; `targetElement`; `innerNodeFrame`). `setInnerNode` omits `PseudoElement::hostElement` redirection, `targetElement` omits `ShadowRoot` crossing, and non-null `scrollbar` or `Node::removedLastRef` throws `NotImplemented`. The other 22 `HitTestResult` exports remain stubs pending DOM/RenderTree/Frame/Selection/Media subsystems.

## remove | `_ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE` | `SCoaMrvikBA` |

## remove | `_ZN7WebCore13HitTestResultC1ERKNS_10LayoutRectE` | `Eheq1igFqCM` |

## remove | `_ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE` | `8IR1mG6ZOnM` |

## remove | `_ZN7WebCore13HitTestResultC1ERKNS_15HitTestLocationE` | `g5S0kerYDgw` |

## remove | `_ZN7WebCore13HitTestResultC1ERKS0_` | `Xb4BaqIusJk` |

## remove | `_ZN7WebCore13HitTestResultC1Ev` | `IfIiHBio398` |

## remove | `_ZN7WebCore13HitTestResultC2ERKNS_10LayoutRectE` | `ATPVUw7-QEM` |

## remove | `_ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointE` | `32MZ7PBVe1k` |

## remove | `_ZN7WebCore13HitTestResultC2ERKNS_15HitTestLocationE` | `mQwyBMwgRRw` |

## remove | `_ZN7WebCore13HitTestResultC2ERKS0_` | `UHPYA2oZS2A` |

## remove | `_ZN7WebCore13HitTestResultC2Ev` | `WqDGv5ILjDI` |

## remove | `_ZN7WebCore13HitTestResultD1Ev` | `-1CenoQjRY4` |

## remove | `_ZN7WebCore13HitTestResultD2Ev` | `C3UpIfLGRbA` |

## remove | `_ZN7WebCore13HitTestResultaSERKS0_` | `0qgA9UUOBaM` |

## remove | `_ZNK7WebCore13HitTestResult13targetElementEv` | `0n26Y1SBD7Y` |

## remove | `_ZNK7WebCore13HitTestResult14innerNodeFrameEv` | `sngv+7kclEc` |

## remove | `_ZNK7WebCore13HitTestResult19listBasedTestResultEv` | `wMZWLJunf5c` |

## remove | `_ZNK7WebCore13HitTestResult21innerNonSharedElementEv` | `B5icjC5-YJ0` |
