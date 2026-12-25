# libSceIcu

## add Data and C break iteration

- [Source-built data](../../../cmake/IcuData.cmake) for [libSceIcu](../../../core/libs/prx/libSceIcu/Availability.cpp) is not compared with console data. Tools from ICU 78.1's pinned submodule run its `BUILDRULES.py` through `icutools.databuilder`, then `icupkg` and `genccode` link a common package through ICU's standard `icudt78_dat` entry point. The [additive filter](../../../cmake/IcuDataFilter.json) retains all break rules, dictionaries, break locales, locale availability and parent/alias resources, converter aliases, normalization, layout, emoji and miscellaneous dependencies. Optional LSTM and AdaBoost models are excluded: ICU falls back to dictionary segmentation; console model selection is unverified. Other locale resources and API families are excluded; widen the filter for follow-ups. Guest file I/O remains disabled as in #13578; `udata_setFileAccess` stores the policy without validating it or consulting status, as ICU's setter does. Closes when: compared with console data.

- [Native host tools](../../../cmake/icu-host/CMakeLists.txt) for [libSceIcu](../../../core/libs/prx/libSceIcu/CMakeLists.txt) use a separate CMake build even for cross builds. They run on Linux (GCC 15) and Windows (MinGW GCC 15.2, Python 3.12); macOS execution remains unverified. Closes when: tested on macOS.
