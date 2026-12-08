#pragma once
#include <cstdint>
#include <memory>
#include <vector>

// True displacement on the processor: a mesh's triangles are split into four, `level` times over, and the points are
// moved along their normals by a height picture. Nothing here knows of Softimage or Vulkan. A vertex is 8 floats
// (position, normal, u, v), as the renderer takes it.

// A height picture with its smaller copies, each half the one before.
struct HeightMap {
    struct Level { int width = 0, height = 0; std::vector<float> value; };   // bottom row first
    std::vector<Level> levels;   // 0 is the picture itself

    void Make(const uint8_t* rgba, int width, int height);   // the grey of an RGBA picture, 0 to 1
    float Sample(float u, float v, int level) const;         // blends the four nearest; the picture repeats
};

// How the triangles of one material move: by (height - midlevel) * scale along the normal.
struct Displacement {
    bool on = false;
    std::shared_ptr<const HeightMap> map;   // none: the height is `height` everywhere
    float height = 0.0f, midlevel = 0.5f, scale = 0.0f;
};

struct DisplaceRange { uint32_t first = 0, count = 0; Displacement how; };   // indices of the mesh before it is split

// The split mesh, made once for a mesh's triangles and used again while only its points move.
struct Subdivision {
    int level = 0;
    uint32_t baseNodes = 0, welds = 0, groups = 0;
    std::vector<uint32_t> parents;   // two per added node: it lies halfway between them
    std::vector<uint32_t> weld;      // per node: the point it belongs to (nodes of one point stay together)
    std::vector<uint32_t> group;     // per node: nodes of one group share the new normal (a hard edge keeps two)
    std::vector<uint32_t> indices;   // four to the level times as many as before, in the same order
};

// How often to split: until a triangle's edge is about two texels of its height picture, without passing `budget`
// triangles or `most` splits. 0 where no picture displaces.
int DisplaceLevel(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<DisplaceRange>& ranges, size_t budget, int most);

// `weld` gives each node of the base mesh its point, numbered below `welds`.
void Subdivide(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& weld, uint32_t welds, int level, Subdivision& out);

// The split mesh's vertices. A point gets the average of what its corners ask for, along the average of their normals,
// so that nothing tears at a UV seam, a hard edge or between two materials.
void Displace(const Subdivision& split, const std::vector<float>& base, const std::vector<DisplaceRange>& ranges, std::vector<float>& out);
