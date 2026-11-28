// Vulkan renders meshes into images shared with the host's OpenGL context; a fullscreen quad writes colour and depth
// into the host's frame. Every call needs the target OpenGL context current.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

constexpr int kMaxLights = 16;

struct SceneLight {        // world space
    int type;              // 0 point, 1 infinite, 2 spot (XSI's numbering; anything else is treated as infinite)
    float color[3];
    float position[3];
    float direction[3];    // the way the light shines
    float cosHalfCone;     // spot only
};

struct ViewFrame {
    float view[16];        // column major, OpenGL convention
    float projection[16];
    int width, height;     // size of the GL viewport that is drawn into
    int invertNormalY;     // normal maps whose green channel points down (+v is up otherwise)
    int lightCount;        // 0: a headlight at the camera
    SceneLight lights[kMaxLights];
};

struct DrawItem {
    uint32_t mesh;      // id given to InteropSetMesh
    float model[16];    // column major
    float color[4];     // rgb multiplies the texture; a: 1 lit, 0 constant (unlit)
    uint32_t texture;   // id given to InteropSetTexture; 0 = none
    uint32_t normalMap; // a tangent-space normal map (a texture id); 0 = none
    float specular[3];  // highlight colour, multiplied by the specular map
    float shininess;    // Phong exponent (whole numbers, up to 1000)
    uint32_t specularMap;   // a texture id; 0 = none
    uint32_t firstIndex, indexCount;   // the part of the mesh's triangles to draw; indexCount 0 = all of them
};

// vertices: 8 floats each (position, normal, u, v). indices == nullptr keeps the mesh's current triangles.
bool InteropSetMesh(uint32_t id, const float* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount, std::string& err);
void InteropRemoveMesh(uint32_t id);
void InteropClearMeshes();

// An RGBA8 image; the first row is the bottom of the picture (v = 0). id must not be 0.
bool InteropSetTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err);
void InteropClearTextures();

// Renders the items and composites them into the bound GL framebuffer at the current viewport, with depth,
// leaving the GL state as it found it. Pixels no mesh covers keep what the host drew.
bool InteropRender(const ViewFrame& frame, const std::vector<DrawItem>& items, std::string& err);
void InteropShutdown();
std::string InteropDeviceName();
