# libSceGLSlimVSH

## change The [host implementation]

- The [host implementation](../../../core/libs/prx/libSceGLSlimVSH/src/Egl.cpp) is not a conformant GLES2 renderer. The single pbuffer configuration advertises `EGL_NON_CONFORMANT_CONFIG` and no `EGL_CONFORMANT` bits. Native window/pixmap integration, OpenVG client-buffer import and rasterization are absent. GLSL ES 1.00 compilation, program linking/reflection and uniform storage use bundled `glslang` in [Shaders.cpp](../../../core/libs/prx/libSceGLSlimVSH/src/Shaders.cpp). The 4 standard exports below still call `NotImplemented_nid_no_patch`:

  - `eglCreatePbufferFromClientBuffer`
  - `eglCreateWindowSurface`
  - `glDrawArrays`
  - `glDrawElements`

## change [State queries]

- [State queries](../../../core/libs/prx/libSceGLSlimVSH/src/GlState.cpp): `glGetBooleanv`, `glGetFloatv` and `glGetIntegerv` report `GL_SHADER_COMPILER` as `GL_TRUE` and use host limits, not measured console limits. Calls requiring a GL context throw when none is current; GLES2 does not specify that case.

## change [Mipmap filtering]

- [Mipmap filtering](../../../core/libs/prx/libSceGLSlimVSH/src/Images.cpp) uses a CPU box filter; implementation-dependent rounding and dithering have not been compared with console output. `glGetString` and `glGetShaderPrecisionFormat` in [Shaders.cpp](../../../core/libs/prx/libSceGLSlimVSH/src/Shaders.cpp) report host strings and IEEE-754 float / 32-bit int ranges, not measured console values.

## add Functional

- [Shader and uniform exports](../../../core/libs/prx/libSceGLSlimVSH/src/Shaders.cpp) copy guest strings, uniform arrays and query outputs through `GuestCopyIn_nid_no_patch`, `GuestCopyOut_nid_no_patch` and `CopyGuestString_nid_no_patch`, preserving `errno`, and set `GL_INVALID_VALUE` (0x0501) on unreadable or unwritable pointers. `glShaderBinary` rejects counts above 65536 with `GL_OUT_OF_MEMORY` (0x0505) and rejects all binary formats with `GL_INVALID_ENUM` (0x0500) since no binary formats are supported. These pointer-fault codes are host-safety fallbacks; console behavior for unmapped pointers is unmeasured.
