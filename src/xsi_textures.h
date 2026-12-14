// Softimage's own texture shaders, made into pictures: the tiling every one of them has (repeats, alternate, min and max),
// and its procedural textures. No Softimage or Vulkan here, so that xsi_textures_test can check it.
#pragma once
#include "xsi_shaders.h"
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Where a texture shader reads for a UV (measured against Softimage's renderer): t = min + frac(uv * repeats) * (max - min),
// with every even tile counted from zero turned over along an axis that has "alternate" on.
struct XsiTiling {
    float repeats[3] = {1, 1, 1};
    bool alternate[3] = {false, false, false};
    float min[3] = {0, 0, 0}, max[3] = {1, 1, 1};
    bool Plain() const;      // nothing but the picture as it lies on the UVs
    bool Cropped() const;    // min or max moved
};

// A shader's settings by script name: a number (also a switch), x y z, or red green blue alpha.
using XsiValues = std::map<std::string, std::vector<float>>;

enum XsiProcedural { kXsiNone = 0, kXsiChecker, kXsiGrid, kXsiGradient, kXsiRock, kXsiFractal, kXsiCloud, kXsiMarble, kXsiWood, kXsiCell, kXsiVein, kXsiFlagstone,
                     kXsiRipple, kXsiFabric, kXsiTerrain, kXsiSnow };

// Which of them a shader's program id names.
XsiProcedural XsiProceduralOf(const std::string& program);
// Checker, grid and gradient are worked out here; the others by Softimage's own shader (xsi_shaders), which runs only
// inside Softimage: false elsewhere.
bool XsiCanShow(XsiProcedural kind);
// The colour (0..1, screen values) at texture coordinate t.
void XsiColourAt(XsiProcedural kind, const XsiValues& values, const float t[3], float rgb[3]);
// Snow lies where the surface faces up, roughened by noise: that noise (times the shader's randomness) at t.
float XsiSnowNoise(const XsiValues& values, const float t[3]);

// ---- graphs: textures, pictures and nodes put together (xsi_shaders.h) ----

// Where a tiling reads for a UV.
void XsiTileAt(const XsiTiling& tiling, float u, float v, float t[3]);
XsiGraph XsiValueGraph(float r, float g, float b, float a);
// A picture (first row at v = 0) by its shader's tiling.
XsiGraph XsiPictureGraph(std::shared_ptr<const std::vector<uint8_t>> rgba, int width, int height, const XsiTiling& tiling);
// A procedural texture; `wired` are the settings that have something connected to them.
XsiGraph XsiProceduralGraph(XsiProcedural kind, const XsiValues& values, const XsiTiling& tiling, const std::map<std::string, XsiGraph>& wired);
// The graph over one 0..1 square of the UVs as a picture, first row at v = 0.
void XsiBakeGraph(const XsiGraph& graph, int width, int height, std::vector<uint8_t>& rgba);

// One period of a texture as a picture, first row at v = 0: the whole repeat, or the two that alternate makes along an axis.
// `tile` gets what the UVs are to be multiplied by to sample it with a repeating sampler.
void XsiBakeProcedural(XsiProcedural kind, const XsiValues& values, const XsiTiling& tiling, int size, std::vector<uint8_t>& rgba, int& width, int& height, float tile[2]);
// The same for a picture that is cropped or alternates: at its own texel density. Outside the picture it is black and clear.
void XsiBakePicture(const std::vector<uint8_t>& source, int sourceWidth, int sourceHeight, const XsiTiling& tiling, std::vector<uint8_t>& rgba, int& width, int& height, float tile[2]);
// The picture with its whole tiling drawn out over one 0..1 square, for the maps that are read straight from the UVs
// (bump, normals, transparency). No larger than `most` along a side.
void XsiSpread(const std::vector<uint8_t>& source, int sourceWidth, int sourceHeight, const XsiTiling& tiling, int most, std::vector<uint8_t>& rgba, int& width, int& height);
