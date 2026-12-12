# libSceCustomMusicSysCallWrapper

## add Additional callable exports

- [sceCustomMusic Slice 1 forwarder exports](../../../core/libs/prx/libSceCustomMusicSysCallWrapper/Export.cpp) (libSceCustomMusicSysCallWrapper) - not measured on a console: 34 NID-verified exports (5 `sceCustomMusicKernel*` clock/time, 8 `sceCustomMusicNet*`/`sceCustomMusicNetCtlGetInfo`, and 21 `sceCustomMusicPthread*` attr/cond/mutex/sem) forward 1:1 to their `libkernel`, `libSceNet` and `libSceNetCtl` callees, copying callee signatures as `libSceSpSysCallWrapper` does; any wrapper-level validation or interposition on PS5 is missing here. The remaining 19 `Unknown_*` NID entries stay parameterless throw-stubs. Closes when: measured on a console.

## remove | `Unknown` | `+LdekyVYugM` |

## remove | `Unknown` | `-f8PcMdF8L0` |

## remove | `Unknown` | `0WBrHbI33Ec` |

## remove | `Unknown` | `0d4Aw8u3xzE` |

## remove | `Unknown` | `24ZHuc5b0RA` |

## remove | `Unknown` | `3DyCYcJudI4` |

## remove | `Unknown` | `5p7ZpbyUKuo` |

## remove | `Unknown` | `6PNhaGAw6Ho` |

## remove | `Unknown` | `70NNIr-nfFo` |

## remove | `Unknown` | `7uOVo0lL97g` |

## remove | `Unknown` | `8t8UK2XkJ1Y` |

## remove | `Unknown` | `DABJz+GrAWg` |

## remove | `Unknown` | `J4+14VzlTHM` |

## remove | `Unknown` | `JSZXadyt-nk` |

## remove | `Unknown` | `L0MmfM0N-y8` |

## remove | `Unknown` | `Mk6mbbOvaBM` |

## remove | `Unknown` | `NbAJfB19zUk` |

## remove | `Unknown` | `QEVVJH35Fis` |

## remove | `Unknown` | `ROnMWfJ56t8` |

## remove | `Unknown` | `SneVIJUdrLw` |

## remove | `Unknown` | `Tr-kghWgcoI` |

## remove | `Unknown` | `VDAd516qud8` |

## remove | `Unknown` | `bzddXxOnr30` |

## remove | `Unknown` | `gxew9cxe+xk` |

## remove | `Unknown` | `jVD2jFJAQ28` |

## remove | `Unknown` | `kso0cI0kq1U` |

## remove | `Unknown` | `mgSEL99WSwA` |

## remove | `Unknown` | `n0aVoomYuOM` |

## remove | `Unknown` | `n4jZ2HjzXUo` |

## remove | `Unknown` | `oaaW7CuQLV0` |

## remove | `Unknown` | `qqNVevi1LlY` |

## remove | `Unknown` | `sWVPeXELNss` |

## remove | `Unknown` | `y2Fu+vFwEXo` |

## remove | `Unknown` | `zRDEHOFDvzQ` |
