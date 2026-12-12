#include "State.hpp"
#include <glslang/Public/ShaderLang.h>
#include <limits>

using namespace Slim;

namespace {

struct GlslangProcess {
    GlslangProcess() { glslang::InitializeProcess(); }
    ~GlslangProcess() { glslang::FinalizeProcess(); }
};

void EnsureGlslang() {
    static GlslangProcess process;
    (void)process;
}

TBuiltInResource Es2Resources() {
    TBuiltInResource r{};
    r.maxLights = 32;
    r.maxClipPlanes = 6;
    r.maxTextureUnits = 8;
    r.maxTextureCoords = 8;
    r.maxVertexAttribs = 8;
    r.maxVertexUniformComponents = 512;
    r.maxVaryingFloats = 32;
    r.maxVertexTextureImageUnits = 0;
    r.maxCombinedTextureImageUnits = 8;
    r.maxTextureImageUnits = 8;
    r.maxFragmentUniformComponents = 64;
    r.maxDrawBuffers = 1;
    r.maxVertexUniformVectors = 128;
    r.maxVaryingVectors = 8;
    r.maxFragmentUniformVectors = 16;
    r.maxVertexOutputVectors = 8;
    r.maxFragmentInputVectors = 8;
    r.minProgramTexelOffset = -8;
    r.maxProgramTexelOffset = 7;
    r.maxClipDistances = 8;
    r.maxComputeWorkGroupCountX = 65535;
    r.maxComputeWorkGroupCountY = 65535;
    r.maxComputeWorkGroupCountZ = 65535;
    r.maxComputeWorkGroupSizeX = 1024;
    r.maxComputeWorkGroupSizeY = 1024;
    r.maxComputeWorkGroupSizeZ = 64;
    r.maxComputeUniformComponents = 1024;
    r.maxComputeTextureImageUnits = 16;
    r.maxComputeImageUniforms = 8;
    r.maxComputeAtomicCounters = 8;
    r.maxComputeAtomicCounterBuffers = 1;
    r.maxVaryingComponents = 32;
    r.maxVertexOutputComponents = 32;
    r.maxGeometryInputComponents = 64;
    r.maxGeometryOutputComponents = 128;
    r.maxFragmentInputComponents = 32;
    r.maxImageUnits = 8;
    r.maxCombinedImageUnitsAndFragmentOutputs = 8;
    r.maxCombinedShaderOutputResources = 8;
    r.maxFragmentImageUniforms = 8;
    r.maxCombinedImageUniforms = 8;
    r.maxGeometryTextureImageUnits = 16;
    r.maxGeometryOutputVertices = 256;
    r.maxGeometryTotalOutputComponents = 1024;
    r.maxGeometryUniformComponents = 1024;
    r.maxGeometryVaryingComponents = 64;
    r.maxTessControlInputComponents = 128;
    r.maxTessControlOutputComponents = 128;
    r.maxTessControlTextureImageUnits = 16;
    r.maxTessControlUniformComponents = 1024;
    r.maxTessControlTotalOutputComponents = 4096;
    r.maxTessEvaluationInputComponents = 128;
    r.maxTessEvaluationOutputComponents = 128;
    r.maxTessEvaluationTextureImageUnits = 16;
    r.maxTessEvaluationUniformComponents = 1024;
    r.maxTessPatchComponents = 120;
    r.maxPatchVertices = 32;
    r.maxTessGenLevel = 64;
    r.maxViewports = 16;
    r.maxFragmentAtomicCounters = 8;
    r.maxCombinedAtomicCounters = 8;
    r.maxAtomicCounterBindings = 1;
    r.maxFragmentAtomicCounterBuffers = 1;
    r.maxCombinedAtomicCounterBuffers = 1;
    r.maxAtomicCounterBufferSize = 16384;
    r.maxTransformFeedbackBuffers = 4;
    r.maxTransformFeedbackInterleavedComponents = 64;
    r.maxCullDistances = 8;
    r.maxCombinedClipAndCullDistances = 8;
    r.maxSamples = 4;
    r.maxMeshOutputVerticesNV = 256;
    r.maxMeshOutputPrimitivesNV = 512;
    r.maxMeshWorkGroupSizeX_NV = 32;
    r.maxMeshWorkGroupSizeY_NV = 1;
    r.maxMeshWorkGroupSizeZ_NV = 1;
    r.maxTaskWorkGroupSizeX_NV = 32;
    r.maxTaskWorkGroupSizeY_NV = 1;
    r.maxTaskWorkGroupSizeZ_NV = 1;
    r.maxMeshViewCountNV = 4;
    r.maxMeshOutputVerticesEXT = 256;
    r.maxMeshOutputPrimitivesEXT = 256;
    r.maxMeshWorkGroupSizeX_EXT = 128;
    r.maxMeshWorkGroupSizeY_EXT = 128;
    r.maxMeshWorkGroupSizeZ_EXT = 128;
    r.maxTaskWorkGroupSizeX_EXT = 128;
    r.maxTaskWorkGroupSizeY_EXT = 128;
    r.maxTaskWorkGroupSizeZ_EXT = 128;
    r.maxMeshViewCountEXT = 4;
    r.maxDualSourceDrawBuffersEXT = 1;
    r.limits.nonInductiveForLoops = true;
    r.limits.whileLoops = true;
    r.limits.doWhileLoops = true;
    r.limits.generalUniformIndexing = true;
    r.limits.generalAttributeMatrixVectorIndexing = true;
    r.limits.generalVaryingIndexing = true;
    r.limits.generalSamplerIndexing = true;
    r.limits.generalVariableIndexing = true;
    r.limits.generalConstantMatrixVectorIndexing = true;
    return r;
}

bool SafeCopyIn(void* destination, const void* source, std::size_t size) {
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, size);
    errno = savedErrno;
    return copied;
}

bool SafeCopyOut(void* destination, const void* source, std::size_t size) {
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(destination, source, size);
    errno = savedErrno;
    return copied;
}

int SafeCopyString(const char* source, std::size_t limit, std::string& output) {
    if (!source) return 14;
    const int savedErrno = errno;
    const int status = CopyGuestString_nid_no_patch(source, limit, output);
    errno = savedErrno;
    return status;
}

std::string TrimLog(const char* raw) {
    if (!raw) return {};
    std::string log(raw);
    while (!log.empty() && (log.back() == '\n' || log.back() == '\r')) log.pop_back();
    return log;
}

EShLanguage StageFor(GLenum type) {
    return type == 0x8b31 ? EShLangVertex : EShLangFragment;
}

bool IsHorizontalSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\f' || ch == '\v';
}

bool HasUnsupportedVersionDirective(const std::string& source) {
    const std::size_t n = source.size();
    std::size_t i = 0;
    while (i < n) {
        if (IsHorizontalSpace(source[i]) || source[i] == '\n' || source[i] == '\r') {
            ++i;
            continue;
        }
        if (source[i] == '\\' && i + 1 < n && source[i + 1] == '\n') {
            i += 2;
            continue;
        }
        if (source[i] == '\\' && i + 2 < n && source[i + 1] == '\r' && source[i + 2] == '\n') {
            i += 3;
            continue;
        }
        if (source[i] == '/' && i + 1 < n && source[i + 1] == '/') {
            i += 2;
            while (i < n && source[i] != '\n') ++i;
            continue;
        }
        if (source[i] == '/' && i + 1 < n && source[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(source[i] == '*' && source[i + 1] == '/')) ++i;
            if (i + 1 >= n) return false;
            i += 2;
            continue;
        }
        break;
    }
    if (i >= n || source[i] != '#') return false;
    ++i;
    auto skipHorizontal = [&]() {
        while (i < n) {
            if (IsHorizontalSpace(source[i])) {
                ++i;
            } else if (source[i] == '\\' && i + 1 < n && source[i + 1] == '\n') {
                i += 2;
            } else if (source[i] == '\\' && i + 2 < n && source[i + 1] == '\r' && source[i + 2] == '\n') {
                i += 3;
            } else if (source[i] == '/' && i + 1 < n && source[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(source[i] == '*' && source[i + 1] == '/')) ++i;
                if (i + 1 >= n) { i = n; return; }
                i += 2;
            } else {
                break;
            }
        }
    };
    skipHorizontal();
    const std::size_t kwStart = i;
    while (i < n && ((source[i] >= 'a' && source[i] <= 'z') || (source[i] >= 'A' && source[i] <= 'Z') ||
                     (source[i] >= '0' && source[i] <= '9') || source[i] == '_')) {
        ++i;
    }
    if (source.compare(kwStart, i - kwStart, "version") != 0) return false;
    skipHorizontal();
    const std::size_t verStart = i;
    while (i < n && source[i] >= '0' && source[i] <= '9') ++i;
    if (i == verStart) return false;
    return source.compare(verStart, i - verStart, "100") != 0;
}

bool ParseEs2Shader(glslang::TShader& shader, const std::string& source, std::string& infoLog) {
    if (source.find('\0') != std::string::npos) {
        infoLog = "ERROR: shader source contains NUL character";
        return false;
    }
    if (HasUnsupportedVersionDirective(source)) {
        infoLog = "ERROR: unsupported shader version; only GLSL ES 1.00 is supported";
        return false;
    }
    const char* ptr = source.c_str();
    const int len = static_cast<int>(source.size());
    shader.setStringsWithLengths(&ptr, &len, 1);
    const TBuiltInResource resources = Es2Resources();
    const bool ok = shader.parse(&resources, 100, EEsProfile, false, false, EShMsgDefault);
    infoLog = TrimLog(shader.getInfoLog());
    return ok;
}

unsigned AttributeSlots(GLenum type) {
    switch (type) {
    case 0x8b5a: return 2;
    case 0x8b5b: return 3;
    case 0x8b5c: return 4;
    default: return 1;
    }
}

bool PlaceUnboundAttributes(std::vector<ActiveAttribute>& attrs, std::vector<std::size_t> unbound, std::uint8_t usedMask) {
    unsigned freeSlots = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        if ((usedMask & (1u << bit)) == 0) ++freeSlots;
    }
    unsigned neededSlots = 0;
    for (const std::size_t idx : unbound) neededSlots += AttributeSlots(attrs[idx].type);
    if (neededSlots > freeSlots) return false;
    std::stable_sort(unbound.begin(), unbound.end(), [&](std::size_t a, std::size_t b) {
        return AttributeSlots(attrs[a].type) > AttributeSlots(attrs[b].type);
    });
    auto search = [&](auto& self, std::size_t pos, std::uint8_t mask) -> bool {
        if (pos == unbound.size()) return true;
        const std::size_t idx = unbound[pos];
        const unsigned slots = AttributeSlots(attrs[idx].type);
        if (slots == 1) {
            std::uint8_t cur = mask;
            for (std::size_t k = pos; k < unbound.size(); ++k) {
                bool placed = false;
                for (unsigned loc = 0; loc < 8; ++loc) {
                    if ((cur & (1u << loc)) == 0) {
                        cur = static_cast<std::uint8_t>(cur | (1u << loc));
                        attrs[unbound[k]].location = loc;
                        placed = true;
                        break;
                    }
                }
                if (!placed) return false;
            }
            return true;
        }
        const std::uint8_t span = static_cast<std::uint8_t>((1u << slots) - 1u);
        for (unsigned loc = 0; loc + slots <= 8; ++loc) {
            const std::uint8_t shifted = static_cast<std::uint8_t>(span << loc);
            if ((mask & shifted) != 0) continue;
            attrs[idx].location = loc;
            if (self(self, pos + 1, static_cast<std::uint8_t>(mask | shifted))) return true;
        }
        return false;
    };
    return search(search, 0, usedMask);
}

std::size_t UniformComponents(GLenum type) {
    switch (type) {
    case 0x1406: case 0x1404: case 0x8b56: case 0x8b5e: case 0x8b60: return 1;
    case 0x8b50: case 0x8b53: case 0x8b57: return 2;
    case 0x8b51: case 0x8b54: case 0x8b58: return 3;
    case 0x8b52: case 0x8b55: case 0x8b59: case 0x8b5a: return 4;
    case 0x8b5b: return 9;
    case 0x8b5c: return 16;
    default: return 0;
    }
}

bool IsFloatUniformType(GLenum type) {
    return type == 0x1406 || type == 0x8b50 || type == 0x8b51 || type == 0x8b52 ||
           type == 0x8b5a || type == 0x8b5b || type == 0x8b5c;
}

bool IsBoolUniformType(GLenum type) {
    return type == 0x8b56 || type == 0x8b57 || type == 0x8b58 || type == 0x8b59;
}

bool IsSamplerUniformType(GLenum type) {
    return type == 0x8b5e || type == 0x8b60;
}

bool MatchesFloatSetter(GLenum type, unsigned components) {
    switch (components) {
    case 1: return type == 0x1406 || type == 0x8b56;
    case 2: return type == 0x8b50 || type == 0x8b57;
    case 3: return type == 0x8b51 || type == 0x8b58;
    case 4: return type == 0x8b52 || type == 0x8b59;
    default: return false;
    }
}

bool MatchesIntSetter(GLenum type, unsigned components) {
    switch (components) {
    case 1: return type == 0x1404 || type == 0x8b56 || type == 0x8b5e || type == 0x8b60;
    case 2: return type == 0x8b53 || type == 0x8b57;
    case 3: return type == 0x8b54 || type == 0x8b58;
    case 4: return type == 0x8b55 || type == 0x8b59;
    default: return false;
    }
}

bool MatchesMatrixSetter(GLenum type, unsigned dim) {
    switch (dim) {
    case 2: return type == 0x8b5a;
    case 3: return type == 0x8b5b;
    case 4: return type == 0x8b5c;
    default: return false;
    }
}

GLint FloatToInt(GLfloat value) {
    if (std::isnan(value)) return 0;
    return static_cast<GLint>(std::clamp(
        std::round(double(value)),
        double(std::numeric_limits<GLint>::min()),
        double(std::numeric_limits<GLint>::max())));
}

ActiveUniform* ResolveUniform(ProgramExecutable& exec, GLint location, GLint& elementOffset) {
    if (location < 0 || static_cast<std::size_t>(location) >= exec.uniformSlots.size()) return nullptr;
    const auto& slot = exec.uniformSlots[static_cast<std::size_t>(location)];
    elementOffset = slot.elementOffset;
    return &exec.activeUniforms[slot.uniformIndex];
}

void SetFloatUniform(GLint location, GLsizei count, unsigned components, const GLfloat* guestValues) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    if (!c.currentProgram || !c.installedExecutable) { Error_nid_no_patch(0x0502); return; }
    if (count < 0) { Error_nid_no_patch(0x0501); return; }
    if (location == -1) return;
    GLint offset = 0;
    auto* uniform = ResolveUniform(*c.installedExecutable, location, offset);
    if (!uniform || !MatchesFloatSetter(uniform->type, components)) { Error_nid_no_patch(0x0502); return; }
    if (!uniform->isArray && count > 1) { Error_nid_no_patch(0x0502); return; }
    if (count == 0) return;
    const GLsizei remaining = uniform->size - offset;
    const GLsizei writeCount = std::min(count, remaining);
    if (writeCount <= 0) return;
    const std::size_t totalComponents = static_cast<std::size_t>(writeCount) * components;
    try {
        std::vector<GLfloat> local(totalComponents);
        if (!guestValues || !SafeCopyIn(local.data(), guestValues, totalComponents * sizeof(GLfloat))) {
            Error_nid_no_patch(0x0501);
            return;
        }
        const std::size_t base = static_cast<std::size_t>(offset) * components;
        if (IsBoolUniformType(uniform->type)) {
            for (std::size_t i = 0; i < totalComponents; ++i) uniform->intValues[base + i] = local[i] != 0.0f ? 1 : 0;
        } else {
            std::copy(local.begin(), local.end(), uniform->floatValues.begin() + static_cast<std::ptrdiff_t>(base));
        }
    } catch (const std::bad_alloc&) { Error_nid_no_patch(0x0505); }
}

void SetFloatUniformImmediate(GLint location, unsigned components, const GLfloat* localValues) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    if (!c.currentProgram || !c.installedExecutable) { Error_nid_no_patch(0x0502); return; }
    if (location == -1) return;
    GLint offset = 0;
    auto* uniform = ResolveUniform(*c.installedExecutable, location, offset);
    if (!uniform || !MatchesFloatSetter(uniform->type, components)) { Error_nid_no_patch(0x0502); return; }
    const std::size_t base = static_cast<std::size_t>(offset) * components;
    if (IsBoolUniformType(uniform->type)) {
        for (unsigned i = 0; i < components; ++i) uniform->intValues[base + i] = localValues[i] != 0.0f ? 1 : 0;
    } else {
        for (unsigned i = 0; i < components; ++i) uniform->floatValues[base + i] = localValues[i];
    }
}

void SetIntUniform(GLint location, GLsizei count, unsigned components, const GLint* guestValues) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    if (!c.currentProgram || !c.installedExecutable) { Error_nid_no_patch(0x0502); return; }
    if (count < 0) { Error_nid_no_patch(0x0501); return; }
    if (location == -1) return;
    GLint offset = 0;
    auto* uniform = ResolveUniform(*c.installedExecutable, location, offset);
    if (!uniform || !MatchesIntSetter(uniform->type, components)) { Error_nid_no_patch(0x0502); return; }
    if (!uniform->isArray && count > 1) { Error_nid_no_patch(0x0502); return; }
    if (count == 0) return;
    const GLsizei remaining = uniform->size - offset;
    const GLsizei writeCount = std::min(count, remaining);
    if (writeCount <= 0) return;
    const std::size_t totalComponents = static_cast<std::size_t>(writeCount) * components;
    try {
        std::vector<GLint> local(totalComponents);
        if (!guestValues || !SafeCopyIn(local.data(), guestValues, totalComponents * sizeof(GLint))) {
            Error_nid_no_patch(0x0501);
            return;
        }
        const std::size_t base = static_cast<std::size_t>(offset) * components;
        if (IsBoolUniformType(uniform->type)) {
            for (std::size_t i = 0; i < totalComponents; ++i) uniform->intValues[base + i] = local[i] != 0 ? 1 : 0;
        } else {
            std::copy(local.begin(), local.end(), uniform->intValues.begin() + static_cast<std::ptrdiff_t>(base));
        }
    } catch (const std::bad_alloc&) { Error_nid_no_patch(0x0505); }
}

void SetIntUniformImmediate(GLint location, unsigned components, const GLint* localValues) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    if (!c.currentProgram || !c.installedExecutable) { Error_nid_no_patch(0x0502); return; }
    if (location == -1) return;
    GLint offset = 0;
    auto* uniform = ResolveUniform(*c.installedExecutable, location, offset);
    if (!uniform || !MatchesIntSetter(uniform->type, components)) { Error_nid_no_patch(0x0502); return; }
    const std::size_t base = static_cast<std::size_t>(offset) * components;
    if (IsBoolUniformType(uniform->type)) {
        for (unsigned i = 0; i < components; ++i) uniform->intValues[base + i] = localValues[i] != 0 ? 1 : 0;
    } else {
        for (unsigned i = 0; i < components; ++i) uniform->intValues[base + i] = localValues[i];
    }
}

void SetMatrixUniform(GLint location, GLsizei count, GLboolean transpose, unsigned dim, const GLfloat* guestValues) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    if (!c.currentProgram || !c.installedExecutable) { Error_nid_no_patch(0x0502); return; }
    if (count < 0 || transpose != 0) { Error_nid_no_patch(0x0501); return; }
    if (location == -1) return;
    GLint offset = 0;
    auto* uniform = ResolveUniform(*c.installedExecutable, location, offset);
    if (!uniform || !MatchesMatrixSetter(uniform->type, dim)) { Error_nid_no_patch(0x0502); return; }
    if (!uniform->isArray && count > 1) { Error_nid_no_patch(0x0502); return; }
    if (count == 0) return;
    const GLsizei remaining = uniform->size - offset;
    const GLsizei writeCount = std::min(count, remaining);
    if (writeCount <= 0) return;
    const std::size_t stride = static_cast<std::size_t>(dim) * dim;
    const std::size_t totalComponents = static_cast<std::size_t>(writeCount) * stride;
    try {
        std::vector<GLfloat> local(totalComponents);
        if (!guestValues || !SafeCopyIn(local.data(), guestValues, totalComponents * sizeof(GLfloat))) {
            Error_nid_no_patch(0x0501);
            return;
        }
        const std::size_t base = static_cast<std::size_t>(offset) * stride;
        std::copy(local.begin(), local.end(), uniform->floatValues.begin() + static_cast<std::ptrdiff_t>(base));
    } catch (const std::bad_alloc&) { Error_nid_no_patch(0x0505); }
}

}

extern "C" {

void APS5_VABI glCompileShader_nid_postfix(GLuint shader) {
    std::lock_guard lock(mutex);
    auto* object = FindShader_nid_no_patch(shader);
    if (!object) return;
    EnsureGlslang();
    try {
        glslang::TShader glShader(StageFor(object->type));
        std::string infoLog;
        const bool ok = ParseEs2Shader(glShader, object->source, infoLog);
        object->compiled = ok;
        object->compiledSource = ok ? object->source : std::string{};
        object->infoLog = std::move(infoLog);
    } catch (const std::bad_alloc&) {
        object->compiled = false;
        object->compiledSource.clear();
        object->infoLog.clear();
        Error_nid_no_patch(0x0505);
    }
}

void APS5_VABI glLinkProgram_nid_postfix(GLuint program) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    EnsureGlslang();
    auto fail = [&](std::string log) {
        p->linked = false;
        p->validated = false;
        p->executable.reset();
        p->infoLog = std::move(log);
    };
    try {
        const Slim::Shader* vertex = nullptr;
        const Slim::Shader* fragment = nullptr;
        for (const auto& entry : p->shaders) {
            if (entry.second->type == 0x8b31) vertex = entry.second.get();
            else if (entry.second->type == 0x8b30) fragment = entry.second.get();
        }
        if (!vertex || !fragment) { fail("ERROR: program requires both vertex and fragment shaders"); return; }
        if (!vertex->compiled || !fragment->compiled) { fail("ERROR: attached shader is not compiled"); return; }
        glslang::TShader vs(EShLangVertex);
        glslang::TShader fs(EShLangFragment);
        std::string stageLog;
        if (!ParseEs2Shader(vs, vertex->compiledSource, stageLog)) { fail(std::move(stageLog)); return; }
        if (!ParseEs2Shader(fs, fragment->compiledSource, stageLog)) { fail(std::move(stageLog)); return; }
        glslang::TProgram glProgram;
        glProgram.addShader(&vs);
        glProgram.addShader(&fs);
        if (!glProgram.link(EShMsgDefault)) { fail(TrimLog(glProgram.getInfoLog())); return; }
        if (!glProgram.buildReflection(EShReflectionStrictArraySuffix | EShReflectionBasicArraySuffix)) {
            fail("ERROR: failed to build shader reflection");
            return;
        }
        auto nextExec = std::make_shared<ProgramExecutable>();
        std::uint8_t usedMask = 0;
        std::vector<std::size_t> unboundAttrs;
        const int numInputs = glProgram.getNumPipeInputs();
        for (int i = 0; i < numInputs; ++i) {
            const auto& input = glProgram.getPipeInput(i);
            if (input.name.empty() || input.name.starts_with("gl_")) continue;
            ActiveAttribute attr;
            attr.name = input.name;
            attr.type = static_cast<GLenum>(input.glDefineType);
            attr.size = std::max(input.size, 1);
            const unsigned slots = AttributeSlots(attr.type);
            if (auto it = p->attributes.find(attr.name); it != p->attributes.end()) {
                const GLuint loc = it->second;
                if (loc + slots > 8) {
                    fail("ERROR: attribute location exceeds GL_MAX_VERTEX_ATTRIBS");
                    return;
                }
                const std::uint8_t span = static_cast<std::uint8_t>(((1u << slots) - 1u) << loc);
                if ((usedMask & span) != 0) {
                    fail("ERROR: active attribute location conflict");
                    return;
                }
                usedMask = static_cast<std::uint8_t>(usedMask | span);
                attr.location = loc;
                nextExec->activeAttributes.push_back(std::move(attr));
            } else {
                unboundAttrs.push_back(nextExec->activeAttributes.size());
                nextExec->activeAttributes.push_back(std::move(attr));
            }
        }
        if (!PlaceUnboundAttributes(nextExec->activeAttributes, std::move(unboundAttrs), usedMask)) {
            fail("ERROR: active attributes exceed GL_MAX_VERTEX_ATTRIBS");
            return;
        }
        const int numUniforms = glProgram.getNumUniformVariables();
        for (int i = 0; i < numUniforms; ++i) {
            const auto& u = glProgram.getUniform(i);
            if (u.name.empty() || u.name.starts_with("gl_")) continue;
            const GLenum glType = static_cast<GLenum>(u.glDefineType);
            const std::size_t comps = UniformComponents(glType);
            if (comps == 0) continue;
            if (IsSamplerUniformType(glType) && (u.stages & EShLangVertexMask) != 0) {
                fail("ERROR: vertex shader sampler exceeds GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS");
                return;
            }
            ActiveUniform uniform;
            uniform.type = glType;
            uniform.size = std::max(u.size, 1);
            uniform.isArray = uniform.size > 1 || u.name.ends_with("[0]");
            uniform.name = u.name;
            if (uniform.isArray && !uniform.name.ends_with("[0]")) uniform.name += "[0]";
            uniform.baseLocation = static_cast<GLint>(nextExec->uniformSlots.size());
            const std::size_t totalComps = static_cast<std::size_t>(uniform.size) * comps;
            if (IsFloatUniformType(glType)) uniform.floatValues.assign(totalComps, 0.0f);
            else uniform.intValues.assign(totalComps, 0);
            const std::size_t uniformIndex = nextExec->activeUniforms.size();
            if (uniform.isArray) {
                const std::string baseName = uniform.name.substr(0, uniform.name.size() - 3);
                nextExec->uniformLocations[baseName] = uniform.baseLocation;
                for (GLint elem = 0; elem < uniform.size; ++elem) {
                    const GLint loc = uniform.baseLocation + elem;
                    nextExec->uniformLocations[baseName + "[" + std::to_string(elem) + "]"] = loc;
                    nextExec->uniformSlots.push_back({uniformIndex, elem});
                }
            } else {
                nextExec->uniformLocations[uniform.name] = uniform.baseLocation;
                nextExec->uniformSlots.push_back({uniformIndex, 0});
            }
            nextExec->activeUniforms.push_back(std::move(uniform));
        }
        std::string linkLog = TrimLog(glProgram.getInfoLog());
        p->executable = nextExec;
        p->linked = true;
        p->validated = false;
        p->infoLog = std::move(linkLog);
        for (auto& entry : contexts) {
            if (entry.second && entry.second->currentProgram.get() == p) {
                entry.second->installedExecutable = nextExec;
            }
        }
    } catch (const std::bad_alloc&) {
        p->linked = false;
        p->validated = false;
        p->executable.reset();
        p->infoLog.clear();
        Error_nid_no_patch(0x0505);
    }
}

void APS5_VABI glValidateProgram_nid_postfix(GLuint program) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    if (!p->linked || !p->executable) {
        p->validated = false;
        p->infoLog = "ERROR: program is not linked";
        return;
    }
    std::array<GLenum, 8> unitTypes{};
    for (const auto& u : p->executable->activeUniforms) {
        if (!IsSamplerUniformType(u.type)) continue;
        for (GLint elem = 0; elem < u.size; ++elem) {
            const GLint unit = u.intValues[static_cast<std::size_t>(elem)];
            if (unit < 0 || unit >= static_cast<GLint>(unitTypes.size())) {
                p->validated = false;
                p->infoLog = "ERROR: sampler texture unit out of range";
                return;
            }
            const auto slot = static_cast<std::size_t>(unit);
            if (unitTypes[slot] != 0 && unitTypes[slot] != u.type) {
                p->validated = false;
                p->infoLog = "ERROR: two samplers of different types use the same texture unit";
                return;
            }
            unitTypes[slot] = u.type;
        }
    }
    p->validated = true;
    p->infoLog.clear();
}

void APS5_VABI glShaderBinary_nid_postfix(GLsizei count, const GLuint* shaders, GLenum format, const void* binary, GLsizei length) {
    std::lock_guard lock(mutex);
    Current_nid_no_patch();
    (void)format;
    if (count < 0 || length < 0) { Error_nid_no_patch(0x0501); return; }
    if (count > MaxBatchNames) { Error_nid_no_patch(0x0505); return; }
    if (count > 0 && !shaders) { Error_nid_no_patch(0x0501); return; }
    if (length > 0 && !binary) { Error_nid_no_patch(0x0501); return; }
    bool invalidShader = false;
    if (count > 0) {
        const int savedErrno = errno;
        const bool copied = ForEachGuestName(count, shaders, [&](GLuint name) {
            if (!invalidShader && !FindShader_nid_no_patch(name)) invalidShader = true;
        });
        errno = savedErrno;
        if (!copied) { Error_nid_no_patch(0x0501); return; }
        if (invalidShader) return;
    }
    Error_nid_no_patch(0x0500);
}

const unsigned char* APS5_VABI glGetString_nid_postfix(GLenum name) {
    std::lock_guard lock(mutex);
    Current_nid_no_patch();
    switch (name) {
    case 0x1f00: return reinterpret_cast<const unsigned char*>("AnyPS5");
    case 0x1f01: return reinterpret_cast<const unsigned char*>("AnyPS5 GLSlimVSH");
    case 0x1f02: return reinterpret_cast<const unsigned char*>("OpenGL ES 2.0 AnyPS5");
    case 0x8b8c: return reinterpret_cast<const unsigned char*>("OpenGL ES GLSL ES 1.00 AnyPS5");
    case 0x1f03: return reinterpret_cast<const unsigned char*>("");
    default: Error_nid_no_patch(0x0500); return nullptr;
    }
}

void APS5_VABI glGetShaderPrecisionFormat_nid_postfix(GLenum shadertype, GLenum precisiontype, GLint* range, GLint* precision) {
    std::lock_guard lock(mutex);
    Current_nid_no_patch();
    if (shadertype != 0x8b30 && shadertype != 0x8b31) { Error_nid_no_patch(0x0500); return; }
    std::array<GLint, 2> localRange{};
    GLint localPrecision = 0;
    switch (precisiontype) {
    case 0x8df0: case 0x8df1: case 0x8df2:
        localRange = {127, 127};
        localPrecision = 23;
        break;
    case 0x8df3: case 0x8df4: case 0x8df5:
        localRange = {31, 30};
        localPrecision = 0;
        break;
    default:
        Error_nid_no_patch(0x0500);
        return;
    }
    if (!range || !precision) { Error_nid_no_patch(0x0501); return; }
    if (!SafeCopyOut(range, localRange.data(), sizeof(localRange))) { Error_nid_no_patch(0x0501); return; }
    if (!SafeCopyOut(precision, &localPrecision, sizeof(localPrecision))) Error_nid_no_patch(0x0501);
}

GLint APS5_VABI glGetAttribLocation_nid_postfix(GLuint program, const GLchar* name) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return -1;
    if (!p->linked || !p->executable) { Error_nid_no_patch(0x0502); return -1; }
    std::string localName;
    const int copyStatus = SafeCopyString(name, 1024, localName);
    if (copyStatus != 0) { Error_nid_no_patch(copyStatus == 12 ? 0x0505 : 0x0501); return -1; }
    if (localName.starts_with("gl_")) return -1;
    for (const auto& attr : p->executable->activeAttributes) {
        if (attr.name == localName) return static_cast<GLint>(attr.location);
    }
    return -1;
}

GLint APS5_VABI glGetUniformLocation_nid_postfix(GLuint program, const GLchar* name) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return -1;
    if (!p->linked || !p->executable) { Error_nid_no_patch(0x0502); return -1; }
    std::string localName;
    const int copyStatus = SafeCopyString(name, 1024, localName);
    if (copyStatus != 0) { Error_nid_no_patch(copyStatus == 12 ? 0x0505 : 0x0501); return -1; }
    if (localName.starts_with("gl_")) return -1;
    auto it = p->executable->uniformLocations.find(localName);
    return it != p->executable->uniformLocations.end() ? it->second : -1;
}

void APS5_VABI glGetActiveAttrib_nid_postfix(GLuint program, GLuint index, GLsizei size, GLsizei* length, GLint* count, GLenum* type, GLchar* name) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    if (size < 0 || !p->executable || index >= p->executable->activeAttributes.size()) { Error_nid_no_patch(0x0501); return; }
    const auto& attr = p->executable->activeAttributes[index];
    if (size > 0 && !name) { Error_nid_no_patch(0x0501); return; }
    if (count && !SafeCopyOut(count, &attr.size, sizeof(attr.size))) { Error_nid_no_patch(0x0501); return; }
    if (type && !SafeCopyOut(type, &attr.type, sizeof(attr.type))) { Error_nid_no_patch(0x0501); return; }
    CopyString_nid_no_patch(attr.name, size, length, name);
}

void APS5_VABI glGetActiveUniform_nid_postfix(GLuint program, GLuint index, GLsizei size, GLsizei* length, GLint* count, GLenum* type, GLchar* name) {
    std::lock_guard lock(mutex);
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    if (size < 0 || !p->executable || index >= p->executable->activeUniforms.size()) { Error_nid_no_patch(0x0501); return; }
    const auto& uniform = p->executable->activeUniforms[index];
    if (size > 0 && !name) { Error_nid_no_patch(0x0501); return; }
    if (count && !SafeCopyOut(count, &uniform.size, sizeof(uniform.size))) { Error_nid_no_patch(0x0501); return; }
    if (type && !SafeCopyOut(type, &uniform.type, sizeof(uniform.type))) { Error_nid_no_patch(0x0501); return; }
    CopyString_nid_no_patch(uniform.name, size, length, name);
}

void APS5_VABI glGetUniformfv_nid_postfix(GLuint program, GLint location, GLfloat* params) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    auto* exec = p->linked ? p->executable.get() : (c.currentProgram.get() == p ? c.installedExecutable.get() : nullptr);
    if (!exec) { Error_nid_no_patch(0x0502); return; }
    GLint offset = 0;
    auto* uniform = ResolveUniform(*exec, location, offset);
    if (!uniform) { Error_nid_no_patch(0x0502); return; }
    if (!params) { Error_nid_no_patch(0x0501); return; }
    const std::size_t comps = UniformComponents(uniform->type);
    const std::size_t base = static_cast<std::size_t>(offset) * comps;
    std::array<GLfloat, 16> local{};
    if (IsFloatUniformType(uniform->type)) {
        for (std::size_t i = 0; i < comps; ++i) local[i] = uniform->floatValues[base + i];
    } else {
        for (std::size_t i = 0; i < comps; ++i) local[i] = static_cast<GLfloat>(uniform->intValues[base + i]);
    }
    if (!SafeCopyOut(params, local.data(), comps * sizeof(GLfloat))) Error_nid_no_patch(0x0501);
}

void APS5_VABI glGetUniformiv_nid_postfix(GLuint program, GLint location, GLint* params) {
    std::lock_guard lock(mutex);
    auto& c = Current_nid_no_patch();
    auto* p = FindProgram_nid_no_patch(program);
    if (!p) return;
    auto* exec = p->linked ? p->executable.get() : (c.currentProgram.get() == p ? c.installedExecutable.get() : nullptr);
    if (!exec) { Error_nid_no_patch(0x0502); return; }
    GLint offset = 0;
    auto* uniform = ResolveUniform(*exec, location, offset);
    if (!uniform) { Error_nid_no_patch(0x0502); return; }
    if (!params) { Error_nid_no_patch(0x0501); return; }
    const std::size_t comps = UniformComponents(uniform->type);
    const std::size_t base = static_cast<std::size_t>(offset) * comps;
    std::array<GLint, 16> local{};
    if (IsFloatUniformType(uniform->type)) {
        for (std::size_t i = 0; i < comps; ++i) local[i] = FloatToInt(uniform->floatValues[base + i]);
    } else {
        for (std::size_t i = 0; i < comps; ++i) local[i] = uniform->intValues[base + i];
    }
    if (!SafeCopyOut(params, local.data(), comps * sizeof(GLint))) Error_nid_no_patch(0x0501);
}

void APS5_VABI glUniform1f_nid_postfix(GLint location, GLfloat value) {
    const GLfloat values[1]{value};
    SetFloatUniformImmediate(location, 1, values);
}

void APS5_VABI glUniform2f_nid_postfix(GLint location, GLfloat v0, GLfloat v1) {
    const GLfloat values[2]{v0, v1};
    SetFloatUniformImmediate(location, 2, values);
}

void APS5_VABI glUniform3f_nid_postfix(GLint location, GLfloat v0, GLfloat v1, GLfloat v2) {
    const GLfloat values[3]{v0, v1, v2};
    SetFloatUniformImmediate(location, 3, values);
}

void APS5_VABI glUniform4f_nid_postfix(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    const GLfloat values[4]{v0, v1, v2, v3};
    SetFloatUniformImmediate(location, 4, values);
}

void APS5_VABI glUniform1i_nid_postfix(GLint location, GLint value) {
    const GLint values[1]{value};
    SetIntUniformImmediate(location, 1, values);
}

void APS5_VABI glUniform2i_nid_postfix(GLint location, GLint v0, GLint v1) {
    const GLint values[2]{v0, v1};
    SetIntUniformImmediate(location, 2, values);
}

void APS5_VABI glUniform3i_nid_postfix(GLint location, GLint v0, GLint v1, GLint v2) {
    const GLint values[3]{v0, v1, v2};
    SetIntUniformImmediate(location, 3, values);
}

void APS5_VABI glUniform4i_nid_postfix(GLint location, GLint v0, GLint v1, GLint v2, GLint v3) {
    const GLint values[4]{v0, v1, v2, v3};
    SetIntUniformImmediate(location, 4, values);
}

void APS5_VABI glUniform1fv_nid_postfix(GLint location, GLsizei count, const GLfloat* value) {
    SetFloatUniform(location, count, 1, value);
}

void APS5_VABI glUniform2fv_nid_postfix(GLint location, GLsizei count, const GLfloat* value) {
    SetFloatUniform(location, count, 2, value);
}

void APS5_VABI glUniform3fv_nid_postfix(GLint location, GLsizei count, const GLfloat* value) {
    SetFloatUniform(location, count, 3, value);
}

void APS5_VABI glUniform4fv_nid_postfix(GLint location, GLsizei count, const GLfloat* value) {
    SetFloatUniform(location, count, 4, value);
}

void APS5_VABI glUniform1iv_nid_postfix(GLint location, GLsizei count, const GLint* value) {
    SetIntUniform(location, count, 1, value);
}

void APS5_VABI glUniform2iv_nid_postfix(GLint location, GLsizei count, const GLint* value) {
    SetIntUniform(location, count, 2, value);
}

void APS5_VABI glUniform3iv_nid_postfix(GLint location, GLsizei count, const GLint* value) {
    SetIntUniform(location, count, 3, value);
}

void APS5_VABI glUniform4iv_nid_postfix(GLint location, GLsizei count, const GLint* value) {
    SetIntUniform(location, count, 4, value);
}

void APS5_VABI glUniformMatrix2fv_nid_postfix(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    SetMatrixUniform(location, count, transpose, 2, value);
}

void APS5_VABI glUniformMatrix3fv_nid_postfix(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
    SetMatrixUniform(location, count, transpose, 3, value);
}

void APS5_VABI glUniformMatrix4fv_nid_postfix(GLint location, GLsizei count, GLboolean transpose, const GLfloat* values) {
    SetMatrixUniform(location, count, transpose, 4, values);
}

}
