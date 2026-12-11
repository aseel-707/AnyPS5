# libSceJsc

## add Functional

- [JSC::Yarr::YarrPattern, byteCompile and interpret](../../../core/libs/prx/libSceJsc/src/YarrPattern.cpp) (libSceJsc) - not compared with a console module; console JSC version and `YarrPattern` (200B) / `BytecodePattern` (80B) layouts are unverified. Follow pinned [YarrPattern.h](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrPattern.h) and [YarrInterpreter.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrInterpreter.cpp) using QuickJS `libregexp` (throws `NotImplemented` above 254 capturing groups) and a 64 MiB guest string copy budget; `YarrPattern` populates `captureGroupNames`/`namedGroupToParenIndex` and tracks bytecode in a host registry rather than `BumpPointerAllocator` pools. Invalid guest pointers throw where WebKit faults. Closes when: compared with a console module.

- [JSC::Yarr::unicodeMatchProperty and unicodeMatchPropertyValue](../../../core/libs/prx/libSceJsc/src/YarrUnicodeProperties.cpp) (libSceJsc) - not compared with a console module; console JSC Unicode data version is unverified. Follow pinned [YarrUnicodeProperties.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrUnicodeProperties.cpp) and [generateYarrUnicodePropertyTables.py](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/generateYarrUnicodePropertyTables.py) with case-sensitive matching and generated `BuiltInCharacterClassID` indices for binary properties, `gc`, `sc`, and `scx`, returning 8-byte non-trivially-copyable `Optional<BuiltInCharacterClassID>` indirectly. Invalid guest pointers throw where WebKit faults. Closes when: compared with a console module.

## remove | `_ZN3JSC4Yarr11YarrPatternC1ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE` | `g7Id6p6fdis` |

## remove | `_ZN3JSC4Yarr11YarrPatternC2ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE` | `7YAFidwFyxs` |

## remove | `_ZN3JSC4Yarr11byteCompileERNS0_11YarrPatternEPN3WTF20BumpPointerAllocatorERNS0_9ErrorCodeEPNS3_4LockE` | `AHTpMEo172c` |

## remove | `_ZN3JSC4Yarr20unicodeMatchPropertyEN3WTF6StringE` | `sxI9MUSKmsM` |

## remove | `_ZN3JSC4Yarr25unicodeMatchPropertyValueEN3WTF6StringES2_` | `cYr5gmGlS+s` |

## remove | `_ZN3JSC4Yarr9interpretEPNS0_15BytecodePatternERKN3WTF6StringEjPj` | `M8LF3jjsskg` |
