# libSceIcu

## add Functional

- [ICU converter C API](../../../core/libs/prx/libSceIcu/Converter.cpp) implements 39 `ucnv_*` exports (open/openU/openCCSID/close/safeClone, getName/reset*/fallback/substChars/substString, min/maxCharSize/type/CCSID/platform/starters, invalidChars/invalidUChars/isAmbiguous/isFixedWidth, pending counts, getNextUChar, fromUnicode/toUnicode/toUChars/fromUChars/convert/convertEx, from/toAlgorithmic, cbToUWriteSub/cbToUWriteUChars, and `ucnv_io_*`) over bundled ICU 78.1 with checked guest copies and `errno` preservation. `ucnv_safeClone` always heap-allocates; data-backed legacy charsets require `cnvalias.icu`/`.cnv` data. Console ABI is unverified. Closes when: compared with the console.

## remove | `ucnv_close` | `JTIHqYZFMQE` |

## remove | `ucnv_convertEx` | `lPKKDtEmEgM` |

## remove | `ucnv_fromUnicode` | `6ZIjQAWKeRs` |

## remove | `ucnv_getName` | `7pCOClUrUmM` |

## remove | `ucnv_open` | `AKenFQbXGE0` |

## remove | `ucnv_reset` | `5O8bmW45o0U` |

## remove | `ucnv_setFallback` | `iEe61PaW1pg` |

## remove | `ucnv_setSubstChars` | `Ku0Rs703XaI` |

## remove | `ucnv_toUChars` | `LvSzmTZ0Mss` |

## remove | `ucnv_toUnicode` | `O1eMKYxVlTs` |
