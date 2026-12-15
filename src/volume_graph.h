// The density of a volume: a small graph of Cycles nodes (noise, gradients, maths, masks) worked out at the points of a grid.
// No Softimage types in here: scene_mirror.cpp reads the render tree into a Graph, this file evaluates it. The noise is
// Cycles' own (Perlin with Jenkins hashes, fractal sums), so the pattern matches the render.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

struct MixNode;   // color_mix.h

namespace volgraph {

struct Vec { float x = 0, y = 0, z = 0; };

struct Input {
    int node = -1;          // linked: the node that gives the value (-1: the constant below)
    std::string output;     // which of its outputs, lower case ("fac", "color", "result", "generated", "x", ...)
    Vec value;              // the constant
};

enum Kind { Constant, Noise, Gradient, Math, MapRange, Clamp, MixFloat, Coordinates, Mapping, SeparateXYZ, RgbToBw, Invert, Ramp, Image, Voronoi,
            Checker, Brick, Wave, Magic, CombineXYZ, MixColor, VectorMath, HueSat, Gamma, BrightContrast, Curves,
            Attribute,   // a mesh's colour set by name (p[0]: its place in Graph::attributes)
            SeparateColor, CombineColor, VectorMapRange, MixVector, VectorRotate, Blackbody,
            LightPath,      // the view's own camera ray: Is Camera Ray 1, every other output 0
            SceneTime,      // p[0]: seconds, p[1]: frame (outputs "seconds", "frame")
            PassFirst,      // its first input, whatever the output (Light Falloff outside a light)
            Raycast,        // in: position, direction (world), length; outputs ishit, selfhit, hitdistance, hitposition, hitnormal (needs a RayCaster)
            NoData,         // Hair, Particle, Point and Volume Info on a plain mesh: every output 0, but "random" is p[0]
            WhiteNoise,     // mode: "1d" .. "4d"; in: vector, w
            Gabor,          // mode: "2d" or "3d"; in: vector, scale, frequency, anisotropy, 2D angle, 3D direction; outputs value, phase, intensity
    ViewAngle,      // mode: "fresnel" (in: IOR), "layer" (in: Blend; output "fresnel" or "facing")
    // The next three read the object's matrix: in[2..5] are the rows of object to world, in[6..9] of its inverse (rows 0-2 the turning
    // and scaling, row 3 the place), each an Attribute node the mesh fills in.
    VectorTransform,   // p[0]: 0 vector, 1 point, 2 normal; p[1]: from, p[2]: to (0 world, 1 object; camera counts as world); in[0]: the vector
    NormalNode,        // in[0]: direction, in[1]: normal; outputs "normal" and "dot"
    TangentNode,       // p[0]: 1 the UV map's own tangent, else radial; p[1]: axis 0 x, 1 y, 2 z; in[0]: the surface normal, in[1]: the UV tangent
    Wavelength,        // in[0]: nanometres
    AoNode };          // in[0]: colour, in[1]: the occlusion at the surface (an Attribute the mesh fills in); outputs "ao" and "color"

struct Node {
    Kind kind = Constant;
    std::string mode;       // the node's type setting: math operation, gradient kind, mapping type, noise type, ...
    int op = 0;             // `mode` as a number, set by Prepare
    float p[16] = {};       // settings that are not inputs (Noise: normalize; Math: clamp; MapRange: clamp; ...)
    Input in[10];           // the inputs, in the order each kind documents in volume_graph.cpp
    std::vector<float> ramp;   // Ramp: positions and rgba of the colour stops, 5 numbers each (mode "constant": no blending between them)
    // Image: rgba bytes, bottom row first; mode is the extension (repeat, extend, clip, mirror); p[0]: 1 closest, p[1]: 1 colours are sRGB
    std::shared_ptr<const std::vector<uint8_t>> image;
    int imageWidth = 0, imageHeight = 0;
    std::shared_ptr<const MixNode> curves;   // Curves: the sampled curves
};

// One volume shader of a Volume port that holds more than a Principled Volume alone: Volume Scatter, Volume Absorption, or
// several of them joined by Add and Mix Closure. Cycles adds up what each takes from the light, so Bake does the same.
struct Closure {
    enum What { Scatter, Absorption, Principled } what = Scatter;
    Input density, colour;
    Input emission, strength;          // Principled: the light it gives out
    float darkens[3] = {0, 0, 0};      // Principled: 1 - sqrt(Absorption Color)
    float blackbody[3] = {0, 0, 0};    // Principled: the light of its temperature
    std::vector<std::pair<Input, bool>> mix;   // the Mix Closure factors above it (true: 1 - factor)
};

struct Graph {
    std::vector<Node> nodes;
    std::vector<Closure> closures;     // not empty: these are summed, and root, colour, emission and strength are not used
    Input root;             // the density
    Input colour, emission, strength;   // the scattering colour, the emission colour and its strength (when wired: useColour, useEmission)
    bool useColour = false, useEmission = false;
    std::vector<std::string> notes;   // what could not be followed
    std::vector<std::string> attributes;   // the colour sets the nodes read, by name
    void Prepare();         // call once after the nodes are set
};

// The value of the density at a point: g is the position in the box (0..1 on each side, "Generated"), o the position in
// the object's own units ("Object"). The first component of the result.
float Density(const Graph& graph, const float g[3], const float o[3]);

// The grid for a box: nx * ny * nz values (x runs fastest), sampled at the cell centres. `low` and `size` place the box in
// the object's own units.
// `colour` and `emission` (3 values a cell, when not null) take the colour inputs' values; the emission already times its strength.
void Bake(const Graph& graph, const float low[3], const float size[3], int nx, int ny, int nz, std::vector<float>& out,
          std::vector<float>* colour = nullptr, std::vector<float>* emission = nullptr, std::vector<float>* extra = nullptr);
// With closures, a cell's density is the largest of its three extinctions, `colour` the scattered share of it and `extra` the
// absorbed share (scattering and absorption are then density * colour and density * extra); `emission` is the light given out.

// For surfaces (their pictures are painted over the UVs): the value of `root` at a point of a surface. g is the position in
// the object's box (0..1, "Generated", what an unconnected procedural texture is evaluated at), o in the object's units,
// uv the surface's UVs (what an unconnected image texture takes). `number`: a colour counts by its luminance. `attributes`:
// linear rgb and alpha at the point for each of Graph::attributes (null: all black).
void Surface(const Graph& graph, const Input& root, const float g[3], const float o[3], const float uv[2], bool number, float out[3], const float* attributes = nullptr,
             float cosine = 1.0f);   // cosine: of the angle the surface is seen at (1: face on), for Fresnel and Layer Weight
// What a Raycast node asks of the surface around a point: the nearest hit along position + t * direction, 0 < t < length (t in
// steps of the direction as given), in the world. The thread that evaluates a graph hands it over (null: nothing is ever hit).
struct RayCaster {
    virtual ~RayCaster() {}
    virtual bool Cast(const float position[3], const float direction[3], float length, float& distance, float hit[3], float normal[3]) const = 0;
};
void SetRayCaster(const RayCaster* caster);   // for the calling thread
// Whether `root` depends on where a point is on the object, not only on its UVs.
bool Uses3D(const Graph& graph, const Input& root);
// Whether `root` changes with the angle of view, and whether that and plain numbers are all it depends on.
bool UsesView(const Graph& graph, const Input& root);
bool OnlyView(const Graph& graph, const Input& root);

// For the tests: the Cycles noise itself, -1..1 (about) and the fractal noise with the Noise node's settings.
float PerlinNoise(float x, float y, float z);

// Cycles' hashes of one and two numbers, as a number in 0..1 (the random numbers of objects and of a mesh's islands).
float HashToFloat(uint32_t kx);
float Hash2ToFloat(uint32_t kx, uint32_t ky);

}  // namespace volgraph
