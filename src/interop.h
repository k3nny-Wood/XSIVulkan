// Vulkan renders meshes into images shared with the host's OpenGL context; a fullscreen quad writes colour and depth
// into the host's frame. Every call needs the target OpenGL context current.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ViewFrame {
    float view[16];        // column major, OpenGL convention
    float projection[16];
    int width, height;     // size of the GL viewport that is drawn into
};

struct DrawItem {
    uint32_t mesh;      // id given to InteropSetMesh
    float model[16];    // column major
    float color[4];
};

// vertices: 6 floats each (position, normal). indices == nullptr keeps the mesh's current triangles.
bool InteropSetMesh(uint32_t id, const float* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount, std::string& err);
void InteropRemoveMesh(uint32_t id);
void InteropClearMeshes();

// Renders the items and composites them into the bound GL framebuffer at the current viewport, with depth,
// leaving the GL state as it found it. Pixels no mesh covers keep what the host drew.
bool InteropRender(const ViewFrame& frame, const std::vector<DrawItem>& items, std::string& err);
void InteropShutdown();
std::string InteropDeviceName();
