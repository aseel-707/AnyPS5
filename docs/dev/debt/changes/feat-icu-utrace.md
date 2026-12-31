# libSceIcu

## add Functional

- [Tracing](../../../core/libs/prx/libSceIcu/Trace.cpp) (libSceIcu) - the ten `utrace_*` exports are not compared with the console. They follow ICU 78.1 [utrace.cpp](https://github.com/unicode-org/icu/blob/049e0d6a420629ac7db77256987d083a563287b5/icu4c/source/common/utrace.cpp) and gave the results of ICU 68.2 and 74.2 on the same calls. No other export calls the functions set by `utrace_setFunctions`, as in an ICU built with `U_ENABLE_TRACING` 0; see [ResourceTracer](../../../core/libs/prx/libSceIcu/ResourceTracer.cpp) for why the console is taken to be one. A return type `utrace_exit` does not know, on which ICU aborts, and unreadable or unwritable memory call `GuestFault_nid_no_patch`. As in ICU, a `%v` vector of unknown type and length -1 never ends when the last `%l` or vector value before it was not 0.
