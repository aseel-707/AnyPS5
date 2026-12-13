#include "prx/libSceGLSlimVSH/libSceGLSlimVSH.hpp"
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "GLSlim shader test failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

static void Error(GLenum expected) {
    Require(glGetError_nid_postfix() == expected);
    Require(glGetError_nid_postfix() == 0);
}

static GLuint CompileShader(GLenum type, const char* source, bool expectOk) {
    const GLuint shader = glCreateShader_nid_postfix(type);
    Require(shader != 0);
    glShaderSource_nid_postfix(shader, 1, &source, nullptr);
    glCompileShader_nid_postfix(shader);
    Error(0);
    GLint status = -1;
    glGetShaderiv_nid_postfix(shader, 0x8b81, &status);
    if (status != (expectOk ? 1 : 0)) {
        char buf[1024]{};
        glGetShaderInfoLog_nid_postfix(shader, sizeof(buf), nullptr, buf);
        std::fprintf(stderr, "CompileShader mismatch (got %d, want %d): %s\n", status, expectOk ? 1 : 0, buf);
    }
    Require(status == (expectOk ? 1 : 0));
    Error(0);
    return shader;
}

static GLuint BuildProgram(const char* vsSource, const char* fsSource, bool expectOk, bool bindPosTo3 = false) {
    const GLuint vs = CompileShader(0x8b31, vsSource, true);
    const GLuint fs = CompileShader(0x8b30, fsSource, true);
    const GLuint program = glCreateProgram_nid_postfix();
    Require(program != 0);
    glAttachShader_nid_postfix(program, vs);
    glAttachShader_nid_postfix(program, fs);
    if (bindPosTo3) glBindAttribLocation_nid_postfix(program, 3, "aPos");
    glLinkProgram_nid_postfix(program);
    Error(0);
    GLint linked = -1;
    glGetProgramiv_nid_postfix(program, 0x8b82, &linked);
    Require(linked == (expectOk ? 1 : 0));
    glDeleteShader_nid_postfix(vs);
    glDeleteShader_nid_postfix(fs);
    Error(0);
    return program;
}

static void QueriesAndBinary() {
    GLboolean compilerFlag = 0;
    glGetBooleanv_nid_postfix(0x8dfa, &compilerFlag);
    Require(compilerFlag == 1);
    GLint compilerInt = 0;
    glGetIntegerv_nid_postfix(0x8dfa, &compilerInt);
    Require(compilerInt == 1);
    GLfloat compilerFloat = 0;
    glGetFloatv_nid_postfix(0x8dfa, &compilerFloat);
    Require(compilerFloat == 1.0f);
    Error(0);

    const char* vendor = reinterpret_cast<const char*>(glGetString_nid_postfix(0x1f00));
    const char* renderer = reinterpret_cast<const char*>(glGetString_nid_postfix(0x1f01));
    const char* version = reinterpret_cast<const char*>(glGetString_nid_postfix(0x1f02));
    const char* glsl = reinterpret_cast<const char*>(glGetString_nid_postfix(0x8b8c));
    const char* exts = reinterpret_cast<const char*>(glGetString_nid_postfix(0x1f03));
    Require(vendor && std::strlen(vendor) > 0);
    Require(renderer && std::strlen(renderer) > 0);
    Require(version && std::strncmp(version, "OpenGL ES 2.0", 13) == 0);
    Require(glsl && std::strncmp(glsl, "OpenGL ES GLSL ES 1.00", 22) == 0);
    Require(exts && std::strcmp(exts, "") == 0);
    Error(0);
    Require(glGetString_nid_postfix(0xdead) == nullptr);
    Error(0x0500);

    const GLenum stages[2]{0x8b31, 0x8b30};
    const GLenum floatPrecisions[3]{0x8df0, 0x8df1, 0x8df2};
    const GLenum intPrecisions[3]{0x8df3, 0x8df4, 0x8df5};
    for (GLenum stage : stages) {
        for (GLenum prec : floatPrecisions) {
            GLint range[2]{-1, -1};
            GLint precision = -1;
            glGetShaderPrecisionFormat_nid_postfix(stage, prec, range, &precision);
            Error(0);
            Require(range[0] == 127 && range[1] == 127 && precision == 23);
        }
        for (GLenum prec : intPrecisions) {
            GLint range[2]{-1, -1};
            GLint precision = -1;
            glGetShaderPrecisionFormat_nid_postfix(stage, prec, range, &precision);
            Error(0);
            Require(range[0] == 31 && range[1] == 30 && precision == 0);
        }
    }
    GLint range[2]{-1, -1};
    GLint precision = -1;
    glGetShaderPrecisionFormat_nid_postfix(0x1234, 0x8df2, range, &precision);
    Error(0x0500);
    glGetShaderPrecisionFormat_nid_postfix(0x8b31, 0x1234, range, &precision);
    Error(0x0500);
    glGetShaderPrecisionFormat_nid_postfix(0x8b31, 0x8df2, nullptr, &precision);
    Error(0x0501);
    glGetShaderPrecisionFormat_nid_postfix(0x8b31, 0x8df2, range, nullptr);
    Error(0x0501);

    const GLuint shader = glCreateShader_nid_postfix(0x8b31);
    const unsigned char dummyBinary[4]{1, 2, 3, 4};
    glShaderBinary_nid_postfix(-1, &shader, 0x1234, dummyBinary, 4);
    Error(0x0501);
    glShaderBinary_nid_postfix(1, &shader, 0x1234, dummyBinary, -1);
    Error(0x0501);
    glShaderBinary_nid_postfix(1, nullptr, 0x1234, dummyBinary, 4);
    Error(0x0501);
    glShaderBinary_nid_postfix(1, &shader, 0x1234, nullptr, 4);
    Error(0x0501);
    const GLuint missing = 99999;
    glShaderBinary_nid_postfix(1, &missing, 0x1234, dummyBinary, 4);
    Error(0x0501);
    const GLuint program = glCreateProgram_nid_postfix();
    glShaderBinary_nid_postfix(1, &program, 0x1234, dummyBinary, 4);
    Error(0x0502);
    glShaderBinary_nid_postfix(1, &shader, 0x1234, dummyBinary, 4);
    Error(0x0500);
    glDeleteProgram_nid_postfix(program);
    glDeleteShader_nid_postfix(shader);
    Error(0);
}

static void CompileAndLinkErrors() {
    const GLuint badShader = CompileShader(0x8b31, "void main() { gl_Position = undefined_var; }", false);
    GLint logLen = 0;
    glGetShaderiv_nid_postfix(badShader, 0x8b84, &logLen);
    Require(logLen > 1);
    std::string log(static_cast<std::size_t>(logLen), '\0');
    GLsizei written = 0;
    glGetShaderInfoLog_nid_postfix(badShader, logLen, &written, log.data());
    Error(0);
    Require(written == logLen - 1 && written > 0);
    glDeleteShader_nid_postfix(badShader);

    const char embeddedNul[6]{'v', 'o', 'i', '\0', 'd', ' '};
    const char* nulPtr = embeddedNul;
    const GLint nulLen = 6;
    const GLuint nulShader = glCreateShader_nid_postfix(0x8b31);
    glShaderSource_nid_postfix(nulShader, 1, &nulPtr, &nulLen);
    glCompileShader_nid_postfix(nulShader);
    GLint nulStatus = 1;
    glGetShaderiv_nid_postfix(nulShader, 0x8b81, &nulStatus);
    Require(nulStatus == 0);
    glDeleteShader_nid_postfix(nulShader);

    const GLuint incomplete = glCreateProgram_nid_postfix();
    glLinkProgram_nid_postfix(incomplete);
    GLint linked = 1;
    glGetProgramiv_nid_postfix(incomplete, 0x8b82, &linked);
    Require(linked == 0);
    GLint progLogLen = 0;
    glGetProgramiv_nid_postfix(incomplete, 0x8b84, &progLogLen);
    Require(progLogLen > 1);
    Require(glGetAttribLocation_nid_postfix(incomplete, "aPos") == -1);
    Error(0x0502);
    Require(glGetUniformLocation_nid_postfix(incomplete, "uVal") == -1);
    Error(0x0502);
    glValidateProgram_nid_postfix(incomplete);
    GLint validated = 1;
    glGetProgramiv_nid_postfix(incomplete, 0x8b83, &validated);
    Require(validated == 0);
    glDeleteProgram_nid_postfix(incomplete);

    const char* vsConflict =
        "attribute vec4 aA;\n"
        "attribute vec4 aB;\n"
        "void main() { gl_Position = aA + aB; }\n";
    const char* fsSimple =
        "precision mediump float;\n"
        "void main() { gl_FragColor = vec4(1.0); }\n";
    const GLuint vs = CompileShader(0x8b31, vsConflict, true);
    const GLuint fs = CompileShader(0x8b30, fsSimple, true);
    const GLuint conflictProg = glCreateProgram_nid_postfix();
    glAttachShader_nid_postfix(conflictProg, vs);
    glAttachShader_nid_postfix(conflictProg, fs);
    glBindAttribLocation_nid_postfix(conflictProg, 2, "aA");
    glBindAttribLocation_nid_postfix(conflictProg, 2, "aB");
    glLinkProgram_nid_postfix(conflictProg);
    glGetProgramiv_nid_postfix(conflictProg, 0x8b82, &linked);
    Require(linked == 0);
    glBindAttribLocation_nid_postfix(conflictProg, 1, "aB");
    glLinkProgram_nid_postfix(conflictProg);
    glGetProgramiv_nid_postfix(conflictProg, 0x8b82, &linked);
    Require(linked == 1);
    Require(glGetAttribLocation_nid_postfix(conflictProg, "aA") == 2);
    Require(glGetAttribLocation_nid_postfix(conflictProg, "aB") == 1);
    Require(glGetAttribLocation_nid_postfix(conflictProg, "gl_Position") == -1);
    Require(glGetAttribLocation_nid_postfix(conflictProg, "notFound") == -1);
    Error(0);
    glDeleteProgram_nid_postfix(conflictProg);
    glDeleteShader_nid_postfix(vs);
    glDeleteShader_nid_postfix(fs);

    const char* vsMat =
        "attribute mat4 aMat;\n"
        "void main() { gl_Position = aMat[0]; }\n";
    const GLuint vsM = CompileShader(0x8b31, vsMat, true);
    const GLuint fsM = CompileShader(0x8b30, fsSimple, true);
    const GLuint matProg = glCreateProgram_nid_postfix();
    glAttachShader_nid_postfix(matProg, vsM);
    glAttachShader_nid_postfix(matProg, fsM);
    glBindAttribLocation_nid_postfix(matProg, 6, "aMat");
    glLinkProgram_nid_postfix(matProg);
    glGetProgramiv_nid_postfix(matProg, 0x8b82, &linked);
    Require(linked == 0);
    glBindAttribLocation_nid_postfix(matProg, 4, "aMat");
    glLinkProgram_nid_postfix(matProg);
    glGetProgramiv_nid_postfix(matProg, 0x8b82, &linked);
    Require(linked == 1);
    Require(glGetAttribLocation_nid_postfix(matProg, "aMat") == 4);
    glDeleteProgram_nid_postfix(matProg);
    glDeleteShader_nid_postfix(vsM);
    glDeleteShader_nid_postfix(fsM);
    const GLuint version300 = CompileShader(
        0x8b31,
        "#version 300 es\n"
        "in vec4 aPos;\n"
        "void main() { gl_Position = aPos; }\n",
        false);
    GLint versionLogLen = 0;
    glGetShaderiv_nid_postfix(version300, 0x8b84, &versionLogLen);
    Require(versionLogLen > 1);
    glDeleteShader_nid_postfix(version300);

    const GLuint versionComment300 = CompileShader(
        0x8b31,
        "/* header */\n"
        "  #  version  300  es\n"
        "in vec4 aPos;\n"
        "void main() { gl_Position = aPos; }\n",
        false);
    glDeleteShader_nid_postfix(versionComment300);

    const GLuint version100 = CompileShader(
        0x8b31,
        "#version 100\n"
        "attribute vec4 aPos;\n"
        "void main() { gl_Position = aPos; }\n",
        true);
    glDeleteShader_nid_postfix(version100);

    const GLuint vsSampler = CompileShader(
        0x8b31,
        "attribute vec4 aPos;\n"
        "uniform sampler2D uVsTex;\n"
        "void main() { gl_Position = aPos + texture2D(uVsTex, aPos.xy); }\n",
        true);
    const GLuint fsForVsSampler = CompileShader(0x8b30, fsSimple, true);
    const GLuint vsSamplerProg = glCreateProgram_nid_postfix();
    glAttachShader_nid_postfix(vsSamplerProg, vsSampler);
    glAttachShader_nid_postfix(vsSamplerProg, fsForVsSampler);
    glLinkProgram_nid_postfix(vsSamplerProg);
    glGetProgramiv_nid_postfix(vsSamplerProg, 0x8b82, &linked);
    Require(linked == 0);
    GLint vsSamplerLogLen = 0;
    glGetProgramiv_nid_postfix(vsSamplerProg, 0x8b84, &vsSamplerLogLen);
    Require(vsSamplerLogLen > 1);
    glDeleteProgram_nid_postfix(vsSamplerProg);
    glDeleteShader_nid_postfix(vsSampler);
    glDeleteShader_nid_postfix(fsForVsSampler);

    const char* vsPack =
        "attribute vec4 aPin;\n"
        "attribute mat3 aM3;\n"
        "attribute mat2 aM2A;\n"
        "attribute mat2 aM2B;\n"
        "void main() {\n"
        "  vec3 p = aM3 * aPin.xyz;\n"
        "  vec2 q = aM2A * aPin.xy + aM2B * aPin.zw;\n"
        "  gl_Position = vec4(p.xy + q, p.z, aPin.w);\n"
        "}\n";
    const GLuint vsP = CompileShader(0x8b31, vsPack, true);
    const GLuint fsP = CompileShader(0x8b30, fsSimple, true);
    const GLuint packProg = glCreateProgram_nid_postfix();
    glAttachShader_nid_postfix(packProg, vsP);
    glAttachShader_nid_postfix(packProg, fsP);
    glBindAttribLocation_nid_postfix(packProg, 4, "aPin");
    glLinkProgram_nid_postfix(packProg);
    glGetProgramiv_nid_postfix(packProg, 0x8b82, &linked);
    Require(linked == 1);
    const GLint locPin = glGetAttribLocation_nid_postfix(packProg, "aPin");
    const GLint locM3 = glGetAttribLocation_nid_postfix(packProg, "aM3");
    const GLint locM2A = glGetAttribLocation_nid_postfix(packProg, "aM2A");
    const GLint locM2B = glGetAttribLocation_nid_postfix(packProg, "aM2B");
    Require(locPin == 4);
    Require(locM3 == 5);
    Require((locM2A == 0 && locM2B == 2) || (locM2A == 2 && locM2B == 0));
    glDeleteProgram_nid_postfix(packProg);
    glDeleteShader_nid_postfix(vsP);
    glDeleteShader_nid_postfix(fsP);

    const char* vsTooMany =
        "attribute mat4 aA;\n"
        "attribute mat4 aB;\n"
        "attribute vec4 aC;\n"
        "void main() { gl_Position = aA[0] + aB[0] + aC; }\n";
    const GLuint tooManyProg = BuildProgram(vsTooMany, fsSimple, false);
    glDeleteProgram_nid_postfix(tooManyProg);
    Error(0);
}

static void RelinkAndSharedContextCollection(EGLDisplay display, EGLConfig config, EGLSurface surface, EGLContext mainContext) {
    const char* vsSource =
        "attribute vec4 aPos;\n"
        "uniform float uScale;\n"
        "void main() { gl_Position = aPos * uScale; }\n";
    const char* fsSource =
        "precision mediump float;\n"
        "void main() { gl_FragColor = vec4(1.0); }\n";
    const GLuint vs = CompileShader(0x8b31, vsSource, true);
    const GLuint fs = CompileShader(0x8b30, fsSource, true);
    const GLuint prog = glCreateProgram_nid_postfix();
    glAttachShader_nid_postfix(prog, vs);
    glAttachShader_nid_postfix(prog, fs);
    glLinkProgram_nid_postfix(prog);
    GLint linked = 0;
    glGetProgramiv_nid_postfix(prog, 0x8b82, &linked);
    Require(linked == 1);
    const GLint locScale = glGetUniformLocation_nid_postfix(prog, "uScale");
    Require(locScale >= 0);
    glUseProgram_nid_postfix(prog);
    glUniform1f_nid_postfix(locScale, 3.5f);
    Error(0);

    glDetachShader_nid_postfix(prog, fs);
    glLinkProgram_nid_postfix(prog);
    glGetProgramiv_nid_postfix(prog, 0x8b82, &linked);
    Require(linked == 0);
    GLint currentProgram = -1;
    glGetIntegerv_nid_postfix(0x8b8d, &currentProgram);
    Require(currentProgram == static_cast<GLint>(prog));
    GLfloat scaleOut = 0.0f;
    glGetUniformfv_nid_postfix(prog, locScale, &scaleOut);
    Require(scaleOut == 3.5f);
    glUniform1f_nid_postfix(locScale, 7.25f);
    Error(0);
    glGetUniformfv_nid_postfix(prog, locScale, &scaleOut);
    Require(scaleOut == 7.25f);

    glAttachShader_nid_postfix(prog, fs);
    glLinkProgram_nid_postfix(prog);
    glGetProgramiv_nid_postfix(prog, 0x8b82, &linked);
    Require(linked == 1);
    glGetUniformfv_nid_postfix(prog, locScale, &scaleOut);
    Require(scaleOut == 0.0f);
    Error(0);

    glDetachShader_nid_postfix(prog, fs);
    glLinkProgram_nid_postfix(prog);
    glGetProgramiv_nid_postfix(prog, 0x8b82, &linked);
    Require(linked == 0);
    glUseProgram_nid_postfix(0);
    glUseProgram_nid_postfix(prog);
    Error(0x0502);
    glAttachShader_nid_postfix(prog, fs);
    glLinkProgram_nid_postfix(prog);
    glGetProgramiv_nid_postfix(prog, 0x8b82, &linked);
    Require(linked == 1);
    Error(0);

    const EGLint ctxAttrs[]{0x3098, 2, 0x3038};
    EGLContext sharedContext = eglCreateContext_nid_postfix(display, config, mainContext, ctxAttrs);
    Require(sharedContext != nullptr);
    Require(eglMakeCurrent_nid_postfix(display, surface, surface, sharedContext));
    glUseProgram_nid_postfix(prog);
    glDeleteProgram_nid_postfix(prog);
    Require(glIsProgram_nid_postfix(prog));
    Require(eglDestroyContext_nid_postfix(display, sharedContext));
    Require(eglMakeCurrent_nid_postfix(display, surface, surface, mainContext));
    Require(!glIsProgram_nid_postfix(prog));
    glDeleteShader_nid_postfix(vs);
    glDeleteShader_nid_postfix(fs);
    Error(0);
}

static void ReflectionUniformsAndValidation() {
    const char* vsSource =
        "#define SCALE 1.0\n"
        "attribute vec4 aPos;\n"
        "attribute vec2 aUv;\n"
        "uniform float uF1;\n"
        "uniform vec2 uF2;\n"
        "uniform vec3 uF3;\n"
        "uniform vec4 uF4;\n"
        "uniform mat2 uM2;\n"
        "uniform mat3 uM3;\n"
        "uniform mat4 uM4;\n"
        "uniform float uArr[3];\n"
        "varying vec2 vUv;\n"
        "void main() {\n"
        "  vUv = uM2 * aUv + uF2;\n"
        "  vec3 p = uM3 * (aPos.xyz + uF3);\n"
        "  gl_Position = uM4 * vec4(p * (uF1 * SCALE + uArr[0] + uArr[1] + uArr[2]), 1.0) + uF4;\n"
        "}\n";
    const char* fsSource =
        "precision mediump float;\n"
        "uniform int uI1;\n"
        "uniform ivec2 uI2;\n"
        "uniform ivec3 uI3;\n"
        "uniform ivec4 uI4;\n"
        "uniform bool uB1;\n"
        "uniform bvec2 uB2;\n"
        "uniform bvec3 uB3;\n"
        "uniform bvec4 uB4;\n"
        "uniform int uIArr[2];\n"
        "uniform sampler2D uTex2D;\n"
        "uniform samplerCube uTexCube;\n"
        "varying vec2 vUv;\n"
        "void main() {\n"
        "  vec4 c = texture2D(uTex2D, vUv) + textureCube(uTexCube, vec3(vUv, 1.0));\n"
        "  float s = float(uI1 + uI2.x + uI2.y + uI3.z + uI4.w + uIArr[0] + uIArr[1]);\n"
        "  if (uB1 && uB2.x && uB3.y && uB4.z) c.r += s;\n"
        "  gl_FragColor = c;\n"
        "}\n";

    const GLuint program = BuildProgram(vsSource, fsSource, true, true);
    GLint activeAttrs = 0, activeAttrMax = 0, activeUniforms = 0, activeUniformMax = 0;
    glGetProgramiv_nid_postfix(program, 0x8b89, &activeAttrs);
    glGetProgramiv_nid_postfix(program, 0x8b8a, &activeAttrMax);
    glGetProgramiv_nid_postfix(program, 0x8b86, &activeUniforms);
    glGetProgramiv_nid_postfix(program, 0x8b87, &activeUniformMax);
    Require(activeAttrs == 2);
    Require(activeAttrMax == 5);
    Require(activeUniforms == 19);
    Require(activeUniformMax >= 9);
    Require(glGetAttribLocation_nid_postfix(program, "aPos") == 3);
    Require(glGetAttribLocation_nid_postfix(program, "aUv") == 0);
    Error(0);

    bool sawPos = false, sawUv = false;
    for (GLuint i = 0; i < static_cast<GLuint>(activeAttrs); ++i) {
        char name[32]{};
        GLsizei len = 0;
        GLint size = 0;
        GLenum type = 0;
        glGetActiveAttrib_nid_postfix(program, i, sizeof(name), &len, &size, &type, name);
        Error(0);
        if (std::strcmp(name, "aPos") == 0) { Require(len == 4 && size == 1 && type == 0x8b52); sawPos = true; }
        if (std::strcmp(name, "aUv") == 0) { Require(len == 3 && size == 1 && type == 0x8b50); sawUv = true; }
    }
    Require(sawPos && sawUv);
    char truncName[3]{'z', 'z', 'z'};
    GLsizei truncLen = -1;
    glGetActiveAttrib_nid_postfix(program, 0, 3, &truncLen, nullptr, nullptr, truncName);
    Require(truncLen == 2 && truncName[2] == '\0');
    glGetActiveAttrib_nid_postfix(program, 99, 3, &truncLen, nullptr, nullptr, truncName);
    Error(0x0501);
    glGetActiveAttrib_nid_postfix(program, 0, -1, &truncLen, nullptr, nullptr, truncName);
    Error(0x0501);

    bool sawArr = false;
    for (GLuint i = 0; i < static_cast<GLuint>(activeUniforms); ++i) {
        char name[64]{};
        GLsizei len = 0;
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform_nid_postfix(program, i, sizeof(name), &len, &size, &type, name);
        Error(0);
        if (std::strcmp(name, "uArr[0]") == 0) { Require(len == 7 && size == 3 && type == 0x1406); sawArr = true; }
    }
    Require(sawArr);
    glGetActiveUniform_nid_postfix(program, 99, 3, &truncLen, nullptr, nullptr, truncName);
    Error(0x0501);
    glGetActiveUniform_nid_postfix(program, 0, -1, &truncLen, nullptr, nullptr, truncName);
    Error(0x0501);

    const GLint locF1 = glGetUniformLocation_nid_postfix(program, "uF1");
    const GLint locF2 = glGetUniformLocation_nid_postfix(program, "uF2");
    const GLint locF3 = glGetUniformLocation_nid_postfix(program, "uF3");
    const GLint locF4 = glGetUniformLocation_nid_postfix(program, "uF4");
    const GLint locM2 = glGetUniformLocation_nid_postfix(program, "uM2");
    const GLint locM3 = glGetUniformLocation_nid_postfix(program, "uM3");
    const GLint locM4 = glGetUniformLocation_nid_postfix(program, "uM4");
    const GLint locArr = glGetUniformLocation_nid_postfix(program, "uArr");
    const GLint locArr0 = glGetUniformLocation_nid_postfix(program, "uArr[0]");
    const GLint locArr1 = glGetUniformLocation_nid_postfix(program, "uArr[1]");
    const GLint locArr2 = glGetUniformLocation_nid_postfix(program, "uArr[2]");
    const GLint locI1 = glGetUniformLocation_nid_postfix(program, "uI1");
    const GLint locI2 = glGetUniformLocation_nid_postfix(program, "uI2");
    const GLint locI3 = glGetUniformLocation_nid_postfix(program, "uI3");
    const GLint locI4 = glGetUniformLocation_nid_postfix(program, "uI4");
    const GLint locB1 = glGetUniformLocation_nid_postfix(program, "uB1");
    const GLint locB2 = glGetUniformLocation_nid_postfix(program, "uB2");
    const GLint locB3 = glGetUniformLocation_nid_postfix(program, "uB3");
    const GLint locB4 = glGetUniformLocation_nid_postfix(program, "uB4");
    const GLint locIArr = glGetUniformLocation_nid_postfix(program, "uIArr");
    const GLint locIArr1 = glGetUniformLocation_nid_postfix(program, "uIArr[1]");
    const GLint locTex2D = glGetUniformLocation_nid_postfix(program, "uTex2D");
    const GLint locTexCube = glGetUniformLocation_nid_postfix(program, "uTexCube");
    Require(locF1 >= 0 && locF2 >= 0 && locF3 >= 0 && locF4 >= 0);
    Require(locM2 >= 0 && locM3 >= 0 && locM4 >= 0);
    Require(locArr >= 0 && locArr == locArr0 && locArr1 == locArr + 1 && locArr2 == locArr + 2);
    Require(glGetUniformLocation_nid_postfix(program, "uArr[3]") == -1);
    Require(glGetUniformLocation_nid_postfix(program, "uF1[0]") == -1);
    Require(glGetUniformLocation_nid_postfix(program, "gl_DepthRange.near") == -1);
    Require(locI1 >= 0 && locI2 >= 0 && locI3 >= 0 && locI4 >= 0);
    Require(locB1 >= 0 && locB2 >= 0 && locB3 >= 0 && locB4 >= 0);
    Require(locIArr >= 0 && locIArr1 == locIArr + 1);
    Require(locTex2D >= 0 && locTexCube >= 0);
    Error(0);

    glUniform1f_nid_postfix(locF1, 1.5f);
    Error(0x0502);

    glUseProgram_nid_postfix(program);
    Error(0);
    GLint currentProgram = -1;
    glGetIntegerv_nid_postfix(0x8b8d, &currentProgram);
    Require(currentProgram == static_cast<GLint>(program));

    glValidateProgram_nid_postfix(program);
    GLint validated = 1;
    glGetProgramiv_nid_postfix(program, 0x8b83, &validated);
    Require(validated == 0);
    glUniform1i_nid_postfix(locTex2D, 0);
    glUniform1i_nid_postfix(locTexCube, 1);
    glValidateProgram_nid_postfix(program);
    glGetProgramiv_nid_postfix(program, 0x8b83, &validated);
    Require(validated == 1);
    glUniform1i_nid_postfix(locTexCube, 9);
    glValidateProgram_nid_postfix(program);
    glGetProgramiv_nid_postfix(program, 0x8b83, &validated);
    Require(validated == 0);
    glUniform1i_nid_postfix(locTexCube, 1);
    Error(0);

    glUniform1f_nid_postfix(-1, 3.0f);
    glUniform2f_nid_postfix(-1, 1.0f, 2.0f);
    glUniform3f_nid_postfix(-1, 1.0f, 2.0f, 3.0f);
    glUniform4f_nid_postfix(-1, 1.0f, 2.0f, 3.0f, 4.0f);
    glUniform1i_nid_postfix(-1, 5);
    glUniform2i_nid_postfix(-1, 1, 2);
    glUniform3i_nid_postfix(-1, 1, 2, 3);
    glUniform4i_nid_postfix(-1, 1, 2, 3, 4);
    Error(0);

    glUniform1f_nid_postfix(locF1, 2.25f);
    glUniform2f_nid_postfix(locF2, 1.0f, 2.0f);
    glUniform3f_nid_postfix(locF3, 3.0f, 4.0f, 5.0f);
    glUniform4f_nid_postfix(locF4, 6.0f, 7.0f, 8.0f, 9.0f);
    glUniform1i_nid_postfix(locI1, 11);
    glUniform2i_nid_postfix(locI2, 12, 13);
    glUniform3i_nid_postfix(locI3, 14, 15, 16);
    glUniform4i_nid_postfix(locI4, 17, 18, 19, 20);
    Error(0);

    GLfloat fOut[16]{};
    GLint iOut[16]{};
    glGetUniformfv_nid_postfix(program, locF1, fOut);
    Require(fOut[0] == 2.25f);
    glGetUniformiv_nid_postfix(program, locF1, iOut);
    Require(iOut[0] == 2);
    glGetUniformfv_nid_postfix(program, locF2, fOut);
    Require(fOut[0] == 1.0f && fOut[1] == 2.0f);
    glGetUniformfv_nid_postfix(program, locF3, fOut);
    Require(fOut[0] == 3.0f && fOut[1] == 4.0f && fOut[2] == 5.0f);
    glGetUniformfv_nid_postfix(program, locF4, fOut);
    Require(fOut[0] == 6.0f && fOut[1] == 7.0f && fOut[2] == 8.0f && fOut[3] == 9.0f);
    glGetUniformiv_nid_postfix(program, locI1, iOut);
    Require(iOut[0] == 11);
    glGetUniformfv_nid_postfix(program, locI1, fOut);
    Require(fOut[0] == 11.0f);
    glGetUniformiv_nid_postfix(program, locI2, iOut);
    Require(iOut[0] == 12 && iOut[1] == 13);
    glGetUniformiv_nid_postfix(program, locI3, iOut);
    Require(iOut[0] == 14 && iOut[1] == 15 && iOut[2] == 16);
    glGetUniformiv_nid_postfix(program, locI4, iOut);
    Require(iOut[0] == 17 && iOut[1] == 18 && iOut[2] == 19 && iOut[3] == 20);
    Error(0);

    const GLfloat fv1[4]{10.0f, 20.0f, 30.0f, 40.0f};
    const GLfloat fv2[2]{-1.0f, -2.0f};
    const GLfloat fv3[3]{-3.0f, -4.0f, -5.0f};
    const GLfloat fv4[4]{-6.0f, -7.0f, -8.0f, -9.0f};
    glUniform1fv_nid_postfix(locArr, 4, fv1);
    glUniform2fv_nid_postfix(locF2, 1, fv2);
    glUniform3fv_nid_postfix(locF3, 1, fv3);
    glUniform4fv_nid_postfix(locF4, 1, fv4);
    Error(0);
    glGetUniformfv_nid_postfix(program, locArr0, fOut);
    Require(fOut[0] == 10.0f);
    glGetUniformfv_nid_postfix(program, locArr1, fOut);
    Require(fOut[0] == 20.0f);
    glGetUniformfv_nid_postfix(program, locArr2, fOut);
    Require(fOut[0] == 30.0f);
    glGetUniformfv_nid_postfix(program, locF2, fOut);
    Require(fOut[0] == -1.0f && fOut[1] == -2.0f);
    glGetUniformfv_nid_postfix(program, locF3, fOut);
    Require(fOut[0] == -3.0f && fOut[1] == -4.0f && fOut[2] == -5.0f);
    glGetUniformfv_nid_postfix(program, locF4, fOut);
    Require(fOut[0] == -6.0f && fOut[1] == -7.0f && fOut[2] == -8.0f && fOut[3] == -9.0f);

    const GLint iv1[3]{101, 202, 303};
    const GLint iv2[2]{21, 22};
    const GLint iv3[3]{23, 24, 25};
    const GLint iv4[4]{26, 27, 28, 29};
    glUniform1iv_nid_postfix(locIArr, 3, iv1);
    glUniform2iv_nid_postfix(locI2, 1, iv2);
    glUniform3iv_nid_postfix(locI3, 1, iv3);
    glUniform4iv_nid_postfix(locI4, 1, iv4);
    Error(0);
    glGetUniformiv_nid_postfix(program, locIArr, iOut);
    Require(iOut[0] == 101);
    glGetUniformiv_nid_postfix(program, locIArr1, iOut);
    Require(iOut[0] == 202);
    glGetUniformiv_nid_postfix(program, locI2, iOut);
    Require(iOut[0] == 21 && iOut[1] == 22);
    glGetUniformiv_nid_postfix(program, locI3, iOut);
    Require(iOut[0] == 23 && iOut[1] == 24 && iOut[2] == 25);
    glGetUniformiv_nid_postfix(program, locI4, iOut);
    Require(iOut[0] == 26 && iOut[1] == 27 && iOut[2] == 28 && iOut[3] == 29);

    glUniform1f_nid_postfix(locB1, 3.5f);
    glUniform2f_nid_postfix(locB2, 0.0f, -2.0f);
    glUniform3i_nid_postfix(locB3, 5, 0, -1);
    glUniform4i_nid_postfix(locB4, 0, 1, 2, 0);
    Error(0);
    glGetUniformiv_nid_postfix(program, locB1, iOut);
    Require(iOut[0] == 1);
    glGetUniformiv_nid_postfix(program, locB2, iOut);
    Require(iOut[0] == 0 && iOut[1] == 1);
    glGetUniformiv_nid_postfix(program, locB3, iOut);
    Require(iOut[0] == 1 && iOut[1] == 0 && iOut[2] == 1);
    glGetUniformiv_nid_postfix(program, locB4, iOut);
    Require(iOut[0] == 0 && iOut[1] == 1 && iOut[2] == 1 && iOut[3] == 0);

    const GLfloat m2[4]{1, 2, 3, 4};
    const GLfloat m3[9]{1, 2, 3, 4, 5, 6, 7, 8, 9};
    const GLfloat m4[16]{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    glUniformMatrix2fv_nid_postfix(locM2, 1, 0, m2);
    glUniformMatrix3fv_nid_postfix(locM3, 1, 0, m3);
    glUniformMatrix4fv_nid_postfix(locM4, 1, 0, m4);
    Error(0);
    glGetUniformfv_nid_postfix(program, locM2, fOut);
    for (int i = 0; i < 4; ++i) Require(fOut[i] == m2[i]);
    glGetUniformfv_nid_postfix(program, locM3, fOut);
    for (int i = 0; i < 9; ++i) Require(fOut[i] == m3[i]);
    glGetUniformfv_nid_postfix(program, locM4, fOut);
    for (int i = 0; i < 16; ++i) Require(fOut[i] == m4[i]);

    glUniformMatrix2fv_nid_postfix(locM2, 1, 1, m2);
    Error(0x0501);
    glUniformMatrix3fv_nid_postfix(locM3, -1, 0, m3);
    Error(0x0501);
    glUniformMatrix4fv_nid_postfix(locM4, 2, 0, m4);
    Error(0x0502);
    glUniform1f_nid_postfix(locI1, 1.0f);
    Error(0x0502);
    glUniform1i_nid_postfix(locF1, 1);
    Error(0x0502);
    glUniform1fv_nid_postfix(locF1, 2, fv1);
    Error(0x0502);
    glUniform1fv_nid_postfix(locF1, -1, fv1);
    Error(0x0501);
    glUniform1f_nid_postfix(9999, 1.0f);
    Error(0x0502);
    glGetUniformfv_nid_postfix(program, 9999, fOut);
    Error(0x0502);
    glGetUniformiv_nid_postfix(program, -1, iOut);
    Error(0x0502);

    glDeleteProgram_nid_postfix(program);
    Require(glIsProgram_nid_postfix(program));
    glUseProgram_nid_postfix(0);
    Require(!glIsProgram_nid_postfix(program));
    glGetIntegerv_nid_postfix(0x8b8d, &currentProgram);
    Require(currentProgram == 0);
    Error(0);
}

static void GuestPointerFaults() {
    void* unmapped = reinterpret_cast<void*>(0x10);
    const char* vsSource =
        "attribute vec4 aPos;\n"
        "uniform float uF;\n"
        "uniform int uI;\n"
        "uniform mat4 uM;\n"
        "void main() { gl_Position = uM * (aPos * uF) + float(uI); }\n";
    const char* fsSource =
        "precision mediump float;\n"
        "void main() { gl_FragColor = vec4(1.0); }\n";
    const GLuint program = BuildProgram(vsSource, fsSource, true);
    glUseProgram_nid_postfix(program);
    const GLint locF = glGetUniformLocation_nid_postfix(program, "uF");
    const GLint locI = glGetUniformLocation_nid_postfix(program, "uI");
    const GLint locM = glGetUniformLocation_nid_postfix(program, "uM");
    Require(locF >= 0 && locI >= 0 && locM >= 0);

    errno = 71;
    Require(glGetAttribLocation_nid_postfix(program, static_cast<const GLchar*>(unmapped)) == -1);
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    Require(glGetUniformLocation_nid_postfix(program, static_cast<const GLchar*>(unmapped)) == -1);
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glGetActiveAttrib_nid_postfix(program, 0, 8, nullptr, nullptr, nullptr, static_cast<GLchar*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    char activeName[8]{};
    glGetActiveUniform_nid_postfix(program, 0, sizeof(activeName), nullptr, static_cast<GLint*>(unmapped), nullptr, activeName);
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glGetUniformfv_nid_postfix(program, locF, static_cast<GLfloat*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glGetUniformiv_nid_postfix(program, locI, static_cast<GLint*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glUniform1fv_nid_postfix(locF, 1, static_cast<const GLfloat*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glUniform1iv_nid_postfix(locI, 1, static_cast<const GLint*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glUniformMatrix4fv_nid_postfix(locM, 1, 0, static_cast<const GLfloat*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glGetShaderPrecisionFormat_nid_postfix(0x8b31, 0x8df2, static_cast<GLint*>(unmapped), static_cast<GLint*>(unmapped));
    Error(0x0501);
    Require(errno == 71);

    errno = 71;
    glShaderBinary_nid_postfix(1, static_cast<const GLuint*>(unmapped), 0, unmapped, 4);
    Error(0x0501);
    Require(errno == 71);

    glUseProgram_nid_postfix(0);
    glDeleteProgram_nid_postfix(program);
    Error(0);
}

int main() {
    EGLDisplay display = eglGetDisplay_nid_postfix(nullptr);
    EGLint major = 0, minor = 0;
    Require(eglInitialize_nid_postfix(display, &major, &minor));
    EGLConfig config{};
    EGLint count = 0;
    const EGLint criteria[]{0x3033, 1, 0x3040, 4, 0x3038};
    Require(eglChooseConfig_nid_postfix(display, criteria, &config, 1, &count) && count == 1);
    const EGLint ctxAttrs[]{0x3098, 2, 0x3038};
    const EGLint surfAttrs[]{0x3057, 4, 0x3056, 4, 0x3038};
    EGLContext context = eglCreateContext_nid_postfix(display, config, nullptr, ctxAttrs);
    EGLSurface surface = eglCreatePbufferSurface_nid_postfix(display, config, surfAttrs);
    Require(context && surface);
    Require(eglMakeCurrent_nid_postfix(display, surface, surface, context));

    QueriesAndBinary();
    CompileAndLinkErrors();
    RelinkAndSharedContextCollection(display, config, surface, context);
    ReflectionUniformsAndValidation();
    GuestPointerFaults();

    Require(eglReleaseThread_nid_postfix());
    Require(eglDestroyContext_nid_postfix(display, context));
    Require(eglDestroySurface_nid_postfix(display, surface));
    Require(eglTerminate_nid_postfix(display));
    std::puts("GLSlim shader tests passed");
    return 0;
}
