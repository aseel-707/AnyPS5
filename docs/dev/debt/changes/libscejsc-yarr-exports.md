# libSceJsc

## add Functional

- [JSC::Yarr::YarrPattern, byteCompile and interpret](../../../core/libs/prx/libSceJsc/src/YarrPattern.cpp) (libSceJsc) - not compared with a console module; the console JavaScriptCore version and internal `YarrPattern` (200 bytes) and `BytecodePattern` (80 bytes) layouts are unverified. They follow pinned [YarrPattern.h](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrPattern.h) and [YarrInterpreter.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrInterpreter.cpp) using QuickJS `libregexp` bytecode; `YarrPattern` and `BytecodePattern` are tracked in a host registry rather than populating WebKit AST vectors or using guest `BumpPointerAllocator` pools, and `PatternFlags` uses the 8-bit `c55364d53f97` layout. Null or invalid guest pointers throw where WebKit faults. Closes when: compared with a console module.

- [JSC::Yarr::unicodeMatchProperty and unicodeMatchPropertyValue](../../../core/libs/prx/libSceJsc/src/YarrUnicodeProperties.cpp) (libSceJsc) - not compared with a console module; console JavaScriptCore Unicode data version is unverified. They follow pinned [YarrUnicodeProperties.cpp](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/YarrUnicodeProperties.cpp) and [generateYarrUnicodePropertyTables.py](https://github.com/WebKit/WebKit/blob/c55364d53f971f63a709976f168d932d558b8909/Source/JavaScriptCore/yarr/generateYarrUnicodePropertyTables.py) with exact case-sensitive matching and generated `BuiltInCharacterClassID` indices for ECMA-262 binary properties, `General_Category` (`gc`), `Script` (`sc`), and `Script_Extensions` (`scx`) values and aliases, returning 8-byte non-trivially-copyable `Optional<BuiltInCharacterClassID>` indirectly. Null or unreadable guest pointers throw where WebKit faults. Closes when: compared with a console module.

## remove | `_ZN3JSC4Yarr11YarrPatternC1ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE` | `g7Id6p6fdis` |

## remove | `_ZN3JSC4Yarr11YarrPatternC2ERKN3WTF6StringENS2_9OptionSetINS0_5FlagsEEERNS0_9ErrorCodeE` | `7YAFidwFyxs` |

## remove | `_ZN3JSC4Yarr11byteCompileERNS0_11YarrPatternEPN3WTF20BumpPointerAllocatorERNS0_9ErrorCodeEPNS3_4LockE` | `AHTpMEo172c` |

## remove | `_ZN3JSC4Yarr20unicodeMatchPropertyEN3WTF6StringE` | `sxI9MUSKmsM` |

## remove | `_ZN3JSC4Yarr25unicodeMatchPropertyValueEN3WTF6StringES2_` | `cYr5gmGlS+s` |

## remove | `_ZN3JSC4Yarr9interpretEPNS0_15BytecodePatternERKN3WTF6StringEjPj` | `M8LF3jjsskg` |
