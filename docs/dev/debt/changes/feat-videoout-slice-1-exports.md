# libSceVideoOut

## remove [sceVideoOutCursorSet2xMagnify]

## remove | `sceVideoOutConfigureOptionsInitialize_` |

## remove | `sceVideoOutCursorIsUpdatePending` |

## remove | `sceVideoOutDriverDecrementBufferLabel` |

## remove | `sceVideoOutDriverGetBufferLabelAddress` |

## remove | `sceVideoOutDriverIncrementBufferLabel` |

## remove | `sceVideoOutDriverResetBufferLabel` |

## remove | `sceVideoOutSysAddSetModeEvent` |

## remove | `sceVideoOutSysAddVblankEvent2` |

## remove | `sceVideoOutSysAddVblankEvent` |

## remove | `sceVideoOutSysClose` |

## remove | `sceVideoOutSysConfigureOutput` |

## remove | `sceVideoOutSysDeleteVblankEvent2` |

## remove | `sceVideoOutSysDeleteVblankEvent` |

## remove | `sceVideoOutSysGetFlipStatus` |

## remove | `sceVideoOutSysGetOutputStatus` |

## remove | `sceVideoOutSysGetPipelineStatus` |

## remove | `sceVideoOutSysGetResolutionStatus2` |

## remove | `sceVideoOutSysGetResolutionStatus` |

## remove | `sceVideoOutSysGetVblankStatus2` |

## remove | `sceVideoOutSysGetVblankStatus` |

## remove | `sceVideoOutSysIsOutputSupported` |

## remove | `sceVideoOutSysAddFlipEvent` |

## remove | `sceVideoOutSysDeleteFlipEvent` |

## change [Older callable NIDs]

- [Older callable NIDs](../../../core/libs/prx/libSceVideoOut/InventoryExports.cpp): 3 remaining exports have unverified signatures and behavior (`sceVideoOutSysCursorObtain`, `sceVideoOutSysCursorRelease`, and unnamed NID `spvjek0G4es`). These are throwing import-resolution placeholders; no functionality is implemented. No matching NIDs were found in the later module inventory.

## add Unknown function info

- [sceVideoOutSys* event/status/output/close, sceVideoOutDriver*BufferLabel*, sceVideoOutConfigureOptionsInitialize_](../../../core/libs/prx/libSceVideoOut/src/Output.cpp) - `Sys` output, status, close, and event wrappers delegate to the existing port/event implementations (`*2` variants map index 0-1 to handle `index + 1` and return `0x80290001` otherwise); `sceVideoOutSysGetPipelineStatus` delegates to `sceVideoOutGetPipelineStatus`; `sceVideoOutDriver*BufferLabel*` atomically read, increment, saturating-decrement, and reset per-buffer labels; `sceVideoOutConfigureOptionsInitialize_` zeroes a 16-byte guest buffer via `GuestCopyOut_nid_no_patch` preserving `errno`. Exact retail console error precedence and privilege checks for these `Sys`/`Driver` variants are unmeasured. Closes when: verified against retail console firmware.
