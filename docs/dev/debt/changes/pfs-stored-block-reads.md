# libScePfs

## change [scePfsPread, scePfsPreadDecompressBlock]

- [scePfsPread, scePfsPreadDecompressBlock](../../../core/libs/prx/libScePfs/Export.cpp) (libScePfs) - decompresses stored and Oodle Kraken-compressed PFSC v2 halves and v3 plain blocks (raw, memset, whole-match, tANS, 3-/6-stream Huffman, RLE, recursive/multi-array, and NewLZ quantums); v3 non-zero shuffle layouts return `0x8a780004` (`UnsupportedLayout`), non-Kraken or checksum-flagged (`b1 & 0x80`) blocks return `0x8a780002` (`UnsupportedFormat`), and malformed streams/extents return `0x8a780003` (`InvalidTable`). Stored v2 halves and v3 plain blocks were compared with the PPSA28050 module on Linux; compressed blocks, checksum-flagged quanta, v3 shuffle modes, other revisions, physical-console behavior, partial scratch buffers after errors and invalid guest spans have not been compared.
