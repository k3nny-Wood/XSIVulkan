#pragma once
#include <cstdint>
#include <memory>
#include <vector>

// True displacement on the processor: a mesh's triangles are split into smaller ones and the points are moved along
// their normals by a height picture. Nothing here knows of Softimage or Vulkan. A vertex is 8 floats
// (position, normal, u, v), as the renderer takes it.

// A height picture with its smaller copies, each half the one before.
struct HeightMap {
    struct Level { int width = 0, height = 0; std::vector<float> value; };   // bottom row first (three numbers a texel when `channels` is 3)
    std::vector<Level> levels;   // 0 is the picture itself
    int channels = 1;

    void Make(const uint8_t* rgba, int width, int height);   // the grey of an RGBA picture, 0 to 1
    void MakeColour(const uint8_t* rgba, int width, int height);   // its red, green and blue, 0 to 1 (a vector displacement)
    float Sample(float u, float v, int level) const;         // blends the four nearest; the picture repeats
    void SampleColour(float u, float v, int level, float out[3]) const;
};

// How the triangles of one material move: by (height - midlevel) * scale along the normal. The height comes from a
// picture, or from two layers of them blended by a mask; each lies on the mesh's UVs by its own tiling
// (u * tile[0] + tile[2], v * tile[1] + tile[3]).
struct Displacement {
    bool on = false;
    std::shared_ptr<const HeightMap> map;   // none: the height is `height` everywhere
    float height = 0.0f, midlevel = 0.5f, scale = 0.0f;
    float tile[4] = {1, 1, 0, 0};
    std::shared_ptr<const HeightMap> mapB, mask;   // both, or neither: map where the mask is black, mapB where it is white
    float tileB[4] = {1, 1, 0, 0}, tileMask[4] = {1, 1, 0, 0};
    // a Vector Displacement node: `map` holds colours, the point moves by (colour - midlevel) * scale in this space (0 object,
    // 1 tangent, 2 world); `world` takes a direction in the world to the mesh's own space (as rows)
    bool vector = false;
    int space = 0;
    float world[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    void SampleVector(float u, float v, float lod, float out[3]) const;

    bool Blended() const { return map && mapB && mask && !mapB->levels.empty() && !mask->levels.empty(); }
    // texels that one unit of the mesh's UVs spans, by the finer of the layers
    void Texels(float size[2]) const;
    // the height at the mesh's UVs; `lod`: how many times halved from those texels
    float Sample(float u, float v, float lod) const;
    // how much a picture's own levels are off from `lod`
    float Bias(const HeightMap& picture, const float tiling[4]) const;
    bool Same(const Displacement& other) const;
};

struct DisplaceRange { uint32_t first = 0, count = 0; Displacement how; };   // indices of the mesh before it is split

// How the mesh is seen, so that it can be split finely where it takes up much of the picture and little elsewhere.
struct DisplaceView {
    bool on = false;
    float clip[16] = {};     // from the mesh's own space to clip space, column major
    float height = 0.0f;     // of the picture, in pixels
    float pixels = 3.0f;     // split edges longer than this
};

// The split mesh, made once for a mesh's triangles and used again while only its points move.
struct Subdivision {
    int level = 0;           // how often the finest triangles were split
    uint32_t baseNodes = 0, welds = 0, groups = 0;
    std::vector<uint32_t> parents;   // two per added node: it lies halfway between them
    std::vector<uint32_t> levels;    // how many nodes there were after each pass
    std::vector<uint32_t> weld;      // per node: the point it belongs to (nodes of one point stay together)
    std::vector<uint32_t> group;     // per node: nodes of one group share the new normal (a hard edge keeps two)
    std::vector<uint32_t> indices;
    struct Range { uint32_t first = 0, count = 0; };
    std::vector<Range> ranges;       // where each of the given ranges' triangles now are
    float nearest = 0.0f;            // how far from the eye the nearest split edge in sight was
};

// Splits edges until they are no more than three texels of the height picture long, or, given a view, about `view.pixels` on
// screen (whichever comes first), at most `most` times and without passing `budget` triangles. Where only some edges
// of a triangle are split it is cut to match, so that there are no gaps. Ranges without a height picture are split
// only along the edges they share. `weld` gives each node its point, numbered below `welds`.
void Subdivide(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& weld, uint32_t welds,
               const std::vector<DisplaceRange>& ranges, const DisplaceView& view, size_t budget, int most, Subdivision& out);

// About how many pixels long the edges can be for the split mesh to fit the budget (view.pixels, or more).
float DisplacePixels(const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, const std::vector<DisplaceRange>& ranges,
                     const DisplaceView& view, size_t budget);

// The split mesh's vertices. A point gets the average of what its corners ask for, along the average of their normals,
// so that nothing tears at a UV seam, a hard edge or between two materials.
void Displace(const Subdivision& split, const std::vector<float>& base, const std::vector<DisplaceRange>& ranges, std::vector<float>& out);
