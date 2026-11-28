#include "gl_api.h"
#include <cstdio>
#include <cstring>
#include <sstream>

#define GL_API_DEF(name, ret, args) name##_fn name = nullptr;
GL_API_LIST(GL_API_DEF)
GL_API_OPTIONAL(GL_API_DEF)
#undef GL_API_DEF

static void* Proc(const char* n) {
    void* p = reinterpret_cast<void*>(wglGetProcAddress(n));
    const intptr_t v = reinterpret_cast<intptr_t>(p);
    return (v >= -1 && v <= 3) ? nullptr : p;
}

bool GlApiLoad(std::string& missing) {
    missing.clear();
    if (!wglGetCurrentContext()) { missing = "no current OpenGL context"; return false; }
#define GL_API_GET(name, ret, args) name = reinterpret_cast<name##_fn>(Proc(#name)); if (!name) missing += std::string(missing.empty() ? "" : ", ") + #name;
    GL_API_LIST(GL_API_GET)
#undef GL_API_GET
#define GL_API_GET(name, ret, args) name = reinterpret_cast<name##_fn>(Proc(#name));
    GL_API_OPTIONAL(GL_API_GET)
#undef GL_API_GET
    return missing.empty();
}

std::string GlAudit() {
    std::ostringstream o;
    if (!wglGetCurrentContext()) return "GL audit: no current OpenGL context\n";
    auto str = [](GLenum e) { const GLubyte* s = glGetString(e); return s ? std::string(reinterpret_cast<const char*>(s)) : std::string("(null)"); };
    std::string missing;
    const bool all = GlApiLoad(missing);
    o << "GL_VENDOR    " << str(GL_VENDOR) << "\n";
    o << "GL_RENDERER  " << str(GL_RENDERER) << "\n";
    o << "GL_VERSION   " << str(GL_VERSION) << "\n";
    o << "GLSL         " << str(GL_SHADING_LANGUAGE_VERSION) << "\n";
    while (glGetError() != GL_NO_ERROR) {}
    GLint profile = 0;
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    if (glGetError() == GL_NO_ERROR) o << "profile      " << ((profile & 1) ? "core" : (profile & 2) ? "compatibility" : "not reported") << "\n";
    else o << "profile      legacy (query not supported)\n";
    GLint v[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_RED_BITS, &v[0]); glGetIntegerv(GL_DEPTH_BITS, &v[1]); glGetIntegerv(GL_STENCIL_BITS, &v[2]); glGetIntegerv(GL_SAMPLES, &v[3]);
    o << "framebuffer  red bits " << v[0] << ", depth bits " << v[1] << ", stencil bits " << v[2] << ", samples " << v[3] << "\n";
    GLint fbo = 0; glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    GLint vp[4]; glGetIntegerv(GL_VIEWPORT, vp);
    o << "bound FBO    " << fbo << "\nviewport     " << vp[0] << " " << vp[1] << " " << vp[2] << " " << vp[3] << "\n";
    while (glGetError() != GL_NO_ERROR) {}

    GLint n = 0;
    std::string exts;
    if (glGetStringi) {
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; ++i) { const GLubyte* s = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)); if (s) { exts += reinterpret_cast<const char*>(s); exts += ' '; } }
    }
    if (exts.empty()) exts = str(GL_EXTENSIONS) + " ";
    bool interop = true;
    o << "interop extensions:\n";
    for (const char* e : {"GL_EXT_memory_object", "GL_EXT_memory_object_win32", "GL_EXT_semaphore", "GL_EXT_semaphore_win32"}) {
        const bool has = exts.find(std::string(e) + " ") != std::string::npos;
        interop = interop && has;
        o << "  " << (has ? "yes  " : "NO   ") << e << "\n";
    }
    o << "entry points " << (all ? "all present" : "MISSING: " + missing) << "\n";
    if (glGetUnsignedBytei_vEXT) {
        GLubyte uuid[16] = {};
        glGetUnsignedBytei_vEXT(GL_DEVICE_UUID_EXT, 0, uuid);
        o << "device UUID  ";
        char b[3];
        for (GLubyte c : uuid) { snprintf(b, sizeof b, "%02x", c); o << b; }
        o << "\n";
    }
    while (glGetError() != GL_NO_ERROR) {}
    o << "verdict      " << (interop && all ? "Vulkan/GL interop is available" : "Vulkan/GL interop is NOT available") << "\n";
    o << "extensions (" << (n ? std::to_string(n) : std::string("legacy list")) << "):\n" << exts << "\n";
    return o.str();
}
