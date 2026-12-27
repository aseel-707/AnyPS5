# libSceAudioOut

## add Functional

- [sceAudioOut2PortSetAttributes object position](../../../core/libs/prx/libSceAudioOut/src/AudioOut2Port.cpp) (libSceAudioOut) - attribute 3 as a 12-byte x, y, z position (x to the right) on a mono object port (type 0x100) follows [KytyPS5](https://github.com/KytyPS5/KytyPS5/blob/d3e325159e5ce6cdb580c6f6b360430489fd0cda/src/libs/libAudio2.cpp#L231-L235) and is not measured on a console. It pans by `x / sqrt(x * x + z * z)` with the balance law of the libSceAudio3d [mixer](../../../core/libs/prx/libSceAudio3d/Mixer.hpp); the console's 3D rendering, distance, height and spread (attribute 4) are not modelled. A non-finite position keeps the last one, an unpositioned port plays in the centre, attribute 3 on other port types is ignored (KytyPS5 refuses it), and `sceAudioOut2UserGetSupportedAttributes` still reports only data and volume.
