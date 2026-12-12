# libcairo

## change Matrix constructors, transforms and multiplication check guest pointer reads and writes

- [Matrix.cpp](../../../core/libs/prx/libcairo/Matrix.cpp) - A point output that aliases a translation field of its input matrix can differ from pinned Cairo 1.18.0 because the wrapper copies the matrix before transforming the point. Matrix constructors, transforms and multiplication check guest pointer reads and writes while preserving `errno`, calling `GuestFault_nid_no_patch` on invalid or unwritable pointers. The console's error response to these pointers is unmeasured. Coordinate outputs are checked before any is written, but a concurrent page protection change can still invalidate a checked address.
