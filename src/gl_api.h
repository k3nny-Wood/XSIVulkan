// OpenGL entry points and constants beyond Windows' GL 1.1 header, resolved from the current context.
#pragma once
#include <windows.h>
#include <GL/gl.h>
#include <cstddef>
#include <cstdint>
#include <string>

typedef char GLchar;
typedef unsigned long long GLuint64;
typedef struct __GLsync* GLsync;

#define GL_NUM_EXTENSIONS                0x821D
#define GL_MAJOR_VERSION                 0x821B
#define GL_MINOR_VERSION                 0x821C
#define GL_CONTEXT_PROFILE_MASK          0x9126
#define GL_SHADING_LANGUAGE_VERSION      0x8B8C
#define GL_SAMPLES                       0x80A9
#define GL_FRAMEBUFFER_BINDING           0x8CA6
#define GL_CURRENT_PROGRAM               0x8B8D
#define GL_ACTIVE_TEXTURE                0x84E0
#define GL_SAMPLER_BINDING               0x8919
#define GL_TEXTURE0                      0x84C0
#define GL_CLAMP_TO_EDGE                 0x812F
#define GL_VERTEX_SHADER                 0x8B31
#define GL_FRAGMENT_SHADER               0x8B30
#define GL_COMPILE_STATUS                0x8B81
#define GL_LINK_STATUS                   0x8B82
#define GL_RGBA8                         0x8058
#define GL_R32F                          0x822E
#define GL_RGBA16F                       0x881A
#define GL_HALF_FLOAT                    0x140B
#define GL_UNSIGNED_INT_2_10_10_10_REV   0x8368
#define GL_INTERNALFORMAT_SUPPORTED      0x826F
#define GL_DEPTH_COMPONENT24             0x81A6
#define GL_FRAMEBUFFER                   0x8D40
#define GL_RENDERBUFFER                  0x8D41
#define GL_COLOR_ATTACHMENT0             0x8CE0
#define GL_DEPTH_ATTACHMENT              0x8D00
#define GL_FRAMEBUFFER_COMPLETE          0x8CD5
#define GL_TEXTURE_TILING_EXT            0x9580
#define GL_DEDICATED_MEMORY_OBJECT_EXT   0x9581
#define GL_OPTIMAL_TILING_EXT            0x9584
#define GL_HANDLE_TYPE_OPAQUE_WIN32_EXT  0x9587
#define GL_LAYOUT_GENERAL_EXT            0x958D
#define GL_NUM_DEVICE_UUIDS_EXT          0x9596
#define GL_DEVICE_UUID_EXT               0x9597
#define GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD 0x9160   // GL_AMD_pinned_memory
#define GL_PIXEL_UNPACK_BUFFER           0x88EC
#define GL_STREAM_DRAW                   0x88E0
#define GL_SYNC_GPU_COMMANDS_COMPLETE    0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT       0x00000001
#define GL_ALREADY_SIGNALED              0x911A
#define GL_TIMEOUT_EXPIRED               0x911B
#define GL_CONDITION_SATISFIED           0x911C
#define GL_WAIT_FAILED                   0x911D

// name, return type, parameters
#define GL_API_LIST(X) \
    X(glGetStringi, const GLubyte*, (GLenum, GLuint)) \
    X(glActiveTexture, void, (GLenum)) \
    X(glCreateShader, GLuint, (GLenum)) \
    X(glShaderSource, void, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(glCompileShader, void, (GLuint)) \
    X(glGetShaderiv, void, (GLuint, GLenum, GLint*)) \
    X(glGetShaderInfoLog, void, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(glDeleteShader, void, (GLuint)) \
    X(glCreateProgram, GLuint, (void)) \
    X(glAttachShader, void, (GLuint, GLuint)) \
    X(glLinkProgram, void, (GLuint)) \
    X(glGetProgramiv, void, (GLuint, GLenum, GLint*)) \
    X(glDeleteProgram, void, (GLuint)) \
    X(glUseProgram, void, (GLuint)) \
    X(glGetUniformLocation, GLint, (GLuint, const GLchar*)) \
    X(glUniform1i, void, (GLint, GLint)) \
    X(glGetUnsignedBytei_vEXT, void, (GLenum, GLuint, GLubyte*)) \
    X(glCreateMemoryObjectsEXT, void, (GLsizei, GLuint*)) \
    X(glDeleteMemoryObjectsEXT, void, (GLsizei, const GLuint*)) \
    X(glMemoryObjectParameterivEXT, void, (GLuint, GLenum, const GLint*)) \
    X(glImportMemoryWin32HandleEXT, void, (GLuint, GLuint64, GLenum, void*)) \
    X(glTexStorageMem2DEXT, void, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64)) \
    X(glGenSemaphoresEXT, void, (GLsizei, GLuint*)) \
    X(glDeleteSemaphoresEXT, void, (GLsizei, const GLuint*)) \
    X(glImportSemaphoreWin32HandleEXT, void, (GLuint, GLenum, void*)) \
    X(glWaitSemaphoreEXT, void, (GLuint, GLuint, const GLuint*, GLuint, const GLuint*, const GLenum*)) \
    X(glSignalSemaphoreEXT, void, (GLuint, GLuint, const GLuint*, GLuint, const GLuint*, const GLenum*))

// optional ones, used when present
#define GL_API_OPTIONAL(X) \
    X(glBindSampler, void, (GLuint, GLuint)) \
    X(glGenBuffers, void, (GLsizei, GLuint*)) \
    X(glBindBuffer, void, (GLenum, GLuint)) \
    X(glBufferData, void, (GLenum, ptrdiff_t, const void*, GLenum)) \
    X(glDeleteBuffers, void, (GLsizei, const GLuint*)) \
    X(glFenceSync, GLsync, (GLenum, GLuint)) \
    X(glClientWaitSync, GLenum, (GLsync, GLuint, GLuint64)) \
    X(glDeleteSync, void, (GLsync)) \
    X(glGenFramebuffers, void, (GLsizei, GLuint*)) \
    X(glDeleteFramebuffers, void, (GLsizei, const GLuint*)) \
    X(glBindFramebuffer, void, (GLenum, GLuint)) \
    X(glCheckFramebufferStatus, GLenum, (GLenum)) \
    X(glGenRenderbuffers, void, (GLsizei, GLuint*)) \
    X(glDeleteRenderbuffers, void, (GLsizei, const GLuint*)) \
    X(glBindRenderbuffer, void, (GLenum, GLuint)) \
    X(glRenderbufferStorage, void, (GLenum, GLenum, GLsizei, GLsizei)) \
    X(glFramebufferRenderbuffer, void, (GLenum, GLenum, GLenum, GLuint))

#define GL_API_DECL(name, ret, args) typedef ret(APIENTRY* name##_fn) args; extern name##_fn name;
GL_API_LIST(GL_API_DECL)
GL_API_OPTIONAL(GL_API_DECL)
#undef GL_API_DECL

// Resolves the entry points in the current context. On failure `missing` names what the driver does not offer.
bool GlApiLoad(std::string& missing);
// Text report about the current context: version, profile, extensions, framebuffer format, interop support.
std::string GlAudit();
