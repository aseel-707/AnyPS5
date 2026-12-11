# libScePfs

## change [scePfsPread, scePfsPreadDecompressBlock]

- [scePfsPread, scePfsPreadDecompressBlock](../../../core/libs/prx/libScePfs/Export.cpp) (libScePfs) - decompresses stored and Kraken-compressed PFSC v2 halves and v3 plain blocks (raw, memset, whole-match, RLE, Huffman, multi-array, and LZ quantums); v3 non-zero shuffle layouts return `0x8a780004` (`UnsupportedLayout`) and malformed compressed streams return `0x8a780003` (`InvalidTable`). Stored v2 halves and v3 plain blocks were compared with the PPSA28050 module on Linux; compressed blocks, v3 shuffle modes, other module revisions, physical-console behavior, partially written scratch buffers after errors and invalid guest spans have not been compared.
