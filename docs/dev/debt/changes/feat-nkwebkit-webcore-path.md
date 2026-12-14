# libSceNKWebKit

## add Functional

- [WebCore::Path](../../../core/libs/prx/libSceNKWebKit/src/Path.cpp) (libSceNKWebKit) - console ABI is unmeasured; follows pinned WebKit `c55364d53f97` Cairo `Path` (`sizeof == 8`, single guest-owned `CairoPath*` handle backed by a host-registered `libcairo` context on a 1x1 ARGB32 surface), `PathElement` (`FloatPoint[3]` + `uint8_t` `type`, 28 bytes), and `WTF::Function` vtable slot 2 for `apply`. Quadratic curves elevate to Cairo cubics; rounded rects use Bezier approximation (`0.448f`) or `cairo_rectangle` when unrenderable. Null, unreadable, unwritable, or unregistered handles fault via `GuestFault_nid_no_patch`. Closes when: compared with a console module.

## remove | `_ZN7WebCore4Path12closeSubpathEv` | `7QDa1ULaJ7k` |

## remove | `_ZN7WebCore4Path14addQuadCurveToERKNS_10FloatPointES3_` | `F16solOlH-M` |

## remove | `_ZN7WebCore4Path6moveToERKNS_10FloatPointE` | `bsxd9YWqXzE` |

## remove | `_ZN7WebCore4Path9addLineToERKNS_10FloatPointE` | `JePhOKqxF-A` |

## remove | `_ZN7WebCore4PathC1ERKS0_` | `YGF3QRMwOME` |

## remove | `_ZN7WebCore4PathC2ERKS0_` | `WgmTo8l6bAM` |

## remove | `_ZN7WebCore4PathaSERKS0_` | `Ae7Kk0Xypu0` |

## remove | `_ZNK7WebCore4Path16fastBoundingRectEv` | `deHBNJOPqkQ` |
