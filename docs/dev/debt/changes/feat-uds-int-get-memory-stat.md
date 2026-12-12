# libSceNpUniversalDataSystem

## change [Record builders]

- [Record builders](../../../core/libs/prx/libSceNpUniversalDataSystem/src/Record.cpp) (libSceNpUniversalDataSystem) - the console record store, serialization and size estimate are unmeasured: `IntInitialize` ignores its `{size, memory}` pool (other sizes `0x80553112`). `IntRecordDataEstimateSize` and `IntGetMemoryStat` use the host MessagePack size (`Uds::MessagePackSize`), not console byte counts (`pool_size` is 0; `current_inuse_size`/`max_inuse_size` track live/peak record sizes; unwritable `stat` returns `0x80553102` preserving `errno`). The record model, error codes `0x80553116`-`0x80553118` and check order are unverified; other codes come from 11.00 wrappers. `IntDestroyRecordData` forwards to `IntDestroyRecordObject`.
