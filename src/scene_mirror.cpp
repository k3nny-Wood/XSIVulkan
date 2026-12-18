#include <windows.h>
#include <oleauto.h>
#pragma comment(lib, "oleaut32.lib")   // (VariantInit and the like: ShapeFollowsTime)
#include <fstream>
#include <sstream>
#include "ies.h"
#include <xsi_application.h>
#include <xsi_comapihandler.h>
#include <xsi_bitarray.h>
#include <xsi_clusterproperty.h>
#include <xsi_geometry.h>
#include <xsi_iceattribute.h>
#include <xsi_iceattributedataarray.h>
#include <xsi_iceattributedataarray2D.h>
#include <xsi_hairprimitive.h>
#include <xsi_renderhairaccessor.h>
#include <xsi_shape.h>
#include <xsi_vector3f.h>
#include <xsi_rotationf.h>
#include <xsi_quaternionf.h>
#include <xsi_color4f.h>
#include <xsi_color.h>
#include <xsi_image.h>
#include <xsi_imageclip.h>
#include <xsi_imageclip2.h>
#include <xsi_material.h>
#include <xsi_oglmaterial.h>
#include <xsi_decl.h>
#include <xsi_floatarray.h>
#include <xsi_doublearray.h>
#include <xsi_fcurve.h>
#include <xsi_fcurvekey.h>
#include <xsi_filter.h>
#include <xsi_longarray.h>
#include <xsi_geometryaccessor.h>
#include <xsi_kinematics.h>
#include <xsi_kinematicstate.h>
#include <xsi_light.h>
#include <xsi_ogllight.h>
#include <xsi_shader.h>
#include <xsi_matrix4.h>
#include <xsi_model.h>
#include <xsi_parameter.h>
#include <xsi_pass.h>
#include <xsi_passcontainer.h>
#include <xsi_plugin.h>
#include <xsi_project.h>
#include <xsi_scene.h>
#include <xsi_polygonmesh.h>
#include <xsi_edge.h>
#include <xsi_polygonnode.h>
#include <xsi_primitive.h>
#include <xsi_property.h>
#include <xsi_selection.h>
#include <xsi_siobject.h>
#include <xsi_source.h>
#include <xsi_transformation.h>
#include <xsi_triangle.h>
#include <xsi_uv.h>
#include <xsi_vector3.h>
#include <xsi_x3dobject.h>
#include "scene_mirror.h"
#include "particle_mesh.h"
#include "strand_mesh.h"
#include "fx_tree.h"
#include "instance_place.h"
#include "environment.h"
#include "image_file.h"
#include "color_mix.h"
#include "xsi_textures.h"
#include "color_lut.h"
#include "match_cycles.h"
#include "blackbody.h"
#include "scene_timing.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <algorithm>
#include "displace.h"
#include "volume_graph.h"
#include "sky_texture.h"
#include "mesh_rays.h"
#include "bevel.h"
#include <deque>
#include <future>
#include <array>
#include <map>
#include <memory>
#include <thread>
#include <set>

using namespace XSI;

namespace {

struct Part { uint32_t first = 0, count = 0, material = 0; CRef source; std::wstring uvName; std::string shift; };   // the triangles of one material

// what a displaced mesh is made from, kept so that a new camera needs nothing from Softimage but where the mesh is
struct DisplaceInput {
    std::vector<float> data;             // 8 floats a node, before splitting
    std::vector<DisplaceRange> ranges;   // how each material's triangles move
    int most = 0;                        // splits of a triangle's side at most
    uint32_t vertices = 0;               // points the nodes belong to
    uint64_t stamp = 0;                  // another for every mesh read
};

// ICE instances: a particle whose shape refers to an object shows that object's meshes (with the object's children when
// the reference is a branch one), placed by the particle (Sycles' way: see UploadCloud and MirrorSync's draw list)
struct ParticleMaster { X3DObject root; std::vector<uint32_t> members; };
// the particle's place in the cloud, and where it will be a little later (motion blur; `moves`: not where it is now)
struct ParticleCopy { uint32_t master = 0; MATH::CMatrix4 local, later; bool moves = false; };

struct PartPaint { std::string made; uint32_t texture[7] = {}, angleMap = 0; float strength = 0, steepest = 0; };   // PaintSlot's order

struct Entry {
    std::vector<PartPaint> painted;   // by part: the pictures of materials that are painted per object
    int placeUse = 0;   // ... which of the object's own values they read, and those values when last painted
    unsigned long long placeKey = 0;
    X3DObject object;
    std::map<uint32_t, ParticleMaster> masters;   // a point cloud's instanced objects, by object id
    std::vector<ParticleCopy> copies;             // ... and its particles showing them
    Parameter visibility;   // cached: looking the property up again is slow
    long vertexCount = -1, triangleCount = -1, nodeCount = -1;
    std::vector<uint32_t> nodeVertex;   // a renderer vertex is an XSI node (a polygon corner: one normal, one UV)
    std::vector<Part> parts;
    std::vector<int> nodeUvSet;         // which of the mesh's UV properties each node uses, by its polygon's material
    mutable std::map<std::string, std::pair<unsigned long long, std::vector<float>>> meshValues;   // what a material asks of the mesh around its points (Pointiness, occlusion): kept while the mesh stays as it was
    std::vector<int8_t> nodeChart;      // for a mesh without UVs: the side of the box (axis * 2 + sign) its polygon is laid out on
    bool visible = false, uploaded = false;
    unsigned long long positionsHash = 0;   // of the points last read
    unsigned long long uvHash = 0;
    unsigned long long normalsHash = 0;
    std::wstring name;                  // the object's full name and a dot: what its own parameters start with
    bool changed = false;               // one of its own parameters changed: read it all again
    long subdivision = 0;   // the viewport's subdivision level, as XSI draws the wireframe
    Parameter hideMaster;   // "instance master hidden"
    bool instanced = false;   // some instance in view shows it
    bool viewVisible = true;   // its view visibility, which instances inherit
    // true displacement: the triangles as XSI has them, and the split mesh the renderer is given in their place
    std::vector<uint32_t> baseIndices;
    std::shared_ptr<DisplaceInput> input;
    std::shared_ptr<Subdivision> split;   // (split on the graphics card: only where each material's triangles are)
    std::string splitKey;       // what the processor's split was made for
    uint32_t splitCamera = 0;   // ... and with which of the cameras
    float low[3] = {0, 0, 0}, high[3] = {0, 0, 0};   // the points' bounds (a volume's box)
    bool strands = false;       // drawn as tubes along strands (hair, ICE strands): a Hair shader's strand direction is their v
    std::string cloudNote;      // what the last read of a point cloud found (XsiVkStale tells)
    bool deforming = false;     // its points moved at the last frame change (skin, envelope, shapes...): motion blur reads them a little later too
    bool hasLater = false;      // the renderer has those later points
    // hair, ICE strands and particles cannot be read at another time: their motion blur comes from how they moved (MotionAhead)
    particles::Motion motion;
    particles::Motion copyMotion;   // ... and a point cloud's instances (without a velocity), by their positions
    double laterAhead = 0.0, laterSeconds = 0.0;   // the later time their later points were made for (0: motion blur off)
    bool coloursRead = false;   // the vertex colours were looked at (they are read again when the topology or the setting changes)
    // nothing makes its shape change with time (ShapeFollowsTime): a frame change reads it only now and then, in case
    bool timeFixed = false;
    bool classify = true;       // ... to be asked again at its next read
    KinematicState global;      // where it is in the scene (kept, and asked for the current frame: see MirrorSync)
};

// XsiVkStats: where the time of reading the scene goes (milliseconds summed over the syncs counted)
enum Phase { kSettings, kListCheck, kMaterials, kMeshes, kGeometry, kPositions, kMeshRest, kIsolation, kDrawList, kTransforms, kPhases };
const char* const kPhaseNames[kPhases] = {"settings", "list check", "materials", "meshes (all)", "  geometry", "  points", "  rest", "isolation", "draw list (all)", "  transforms"};
struct PhaseTimes { bool on = false; int syncs = 0; long meshesRead = 0; double ms[kPhases] = {}; } g_phases;
double PhaseNow() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct PhaseTimer {   // adds the time from here to the end of the scope (or to the next Lap) to a phase
    Phase phase; double start;
    explicit PhaseTimer(Phase p) : phase(p), start(g_phases.on ? PhaseNow() : 0.0) {}
    void Lap(Phase next) { if (g_phases.on) { const double now = PhaseNow(); g_phases.ms[phase] += now - start; start = now; } phase = next; }
    ~PhaseTimer() { if (g_phases.on) g_phases.ms[phase] += PhaseNow() - start; }
};

// what true displacement is allowed: the viewport's settings, and Cycles' own displacement method
struct DisplaceSettings { bool on = true, cycles = true; size_t budget = 1000000; };
DisplaceSettings g_displace;
bool g_vertexColours = true;
bool g_instancing = true;   // a point cloud's ICE instances of a mesh are one instanced draw item (else one item each)
// the renderer's instance sets (InteropSetInstances), by point cloud and instanced mesh; the ones not drawn go after each sync
std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_placeIds;
uint32_t g_nextPlaceId = 1;
bool g_volumesOn = true;
int g_volumeSteps = 40, g_volumeResolution = 64;
int g_paintSide = 1024;   // the setting ProceduralResolution
// A procedural material is painted small (512) while its nodes are new or being changed, and at the setting's size once they have
// stayed the same for kPaintSettle: what is painted is kept by its nodes (SurfacePaint::key), and when each was first seen.
struct PaintAge { double born = 0.0; bool coarse = false; };
std::map<std::string, PaintAge> g_paintAges;
double g_paintNow = 0.0;       // the time of the update in progress, in milliseconds
constexpr double kPaintSettle = 450.0;

// The camera meshes are split for: that of one perspective view, taken anew when it has come to rest somewhere else.
struct SplitCamera {
    bool valid = false;
    uintptr_t owner = 0;
    float view[16] = {}, projection[16] = {};
    int height = 0;
    uint32_t version = 1;
};
SplitCamera g_camera;
bool g_cardFailed = false;   // the graphics card could not displace a mesh: the processor does from then on

std::map<uint32_t, Entry> g_meshes;   // by object id
// A NURBS surface is drawn as the triangles XSI tessellates it into.
bool IsSurface(const X3DObject& o) { return o.GetType() == L"surfmsh"; }
// An ICE point cloud is drawn as a mesh of its particles' shapes (particle_mesh.h).
bool IsCloud(const X3DObject& o) { return o.GetType() == L"pointcloud"; }
// A hair object is drawn as tubes along its hairs, an ICE strand as one along its strand positions (strand_mesh.h).
bool IsHair(const X3DObject& o) { return o.GetType() == L"hair"; }
bool IsMeshObject(const X3DObject& o) { return o.GetType() == siPolyMeshType || IsSurface(o) || IsCloud(o) || IsHair(o); }

std::wstring g_environmentFile;       // the panorama that is loaded (or failed to load)
std::set<uint32_t> g_unknown;         // selected objects that already asked for a new list and were not in it
struct Other { X3DObject object; Parameter visibility; bool visible = false; bool background = false; Parameter renderVisibility; };
std::vector<Other> g_others;          // objects that are not polygon meshes
// Model instances. What an instance shows are the objects of its model, placed where the instance stands.
struct Scaling { Parameter parameter; bool softimage = true; };   // an object's "Softimage scaling"
struct Model_ { X3DObject object; std::vector<uint32_t> meshes; std::vector<std::pair<uint32_t, X3DObject>> instances; std::vector<std::pair<uint32_t, Other>> lights; std::map<uint32_t, Scaling> scaling; };
struct Instance { X3DObject object; Parameter visibility; uint32_t model = 0; bool visible = true; };
std::map<uint32_t, Model_> g_models;        // the models that have instances, by object id
std::map<uint32_t, Instance> g_instances;
std::set<uint32_t> g_inModels;              // every object belonging to one of those models
int g_pending = kListChanged;
std::set<std::string> g_changedNames;   // parameters that changed since the last redraw
bool g_materialsChanged = false;        // shader parameters changed
bool g_reset = false;
int g_summaries = 0;
bool g_trace = false;
int g_traceLines = 0, g_traceSame = 0;
std::string g_traceLast;
std::map<uint32_t, unsigned long long> g_traceHashes;

// ---- materials: what XSI's own textured view would use (its OpenGL translation of the render tree) ----
// a Cycles Principled Volume on a material's Volume port: the object is a volume, its box the object's bounds
struct VolumeSpec {
    float colour[3] = {0.5f, 0.5f, 0.5f}, density = 1.0f, anisotropy = 0.0f, emission[3] = {1, 1, 1}, emissionStrength = 0.0f;
    float absorption[3] = {0, 0, 0}, blackbody[3] = {0, 0, 0};   // Absorption Color; the light of Temperature (times its intensity and tint)
    float absorbed[3] = {0, 0, 0};   // Volume Scatter and Absorption: the absorbed share of the density
    std::shared_ptr<volgraph::Graph> graph;   // what is wired to Density (null: the number is the density)
    bool surfaceToo = false;                  // the material has a surface shader as well: the mesh is drawn
    std::string key;                          // changes with anything that changes the density grid
};

// Inputs of a Cycles material that come from nodes worked out here (procedural textures, math, a turned Mapping, mixed
// shaders): painted over the UVs, from the material alone when they depend on the UVs only, else for each object that
// wears it, from where on the object each place of the UVs is.
enum PaintSlot { PaintColour, PaintRoughness, PaintMetallic, PaintAlpha, PaintEmission, PaintBump, PaintNormal, kPaintSlots };   // PaintNormal: a world direction, from a Bevel or Set Normal node
static_assert(kPaintSlots == 7, "PartPaint::texture holds one picture a slot");
struct SurfacePaint {
    volgraph::Graph graph;
    volgraph::Input input[kPaintSlots];
    bool use[kPaintSlots] = {};
    bool deep = false;     // depends on where on the object
    int size = 0;          // the painted pictures' side where a picture in the graph needs more than the setting (PaintSide)
    std::string key;       // what they are made of
};

// the side of the pictures a procedural material is painted into
inline int PaintSide(const SurfacePaint& paint) {
    const int full = (std::min)((std::max)(g_paintSide, paint.size), 4096), least = (std::min)((std::max)(512, paint.size), full);
    if (full <= least) return full;
    PaintAge& age = g_paintAges.emplace(paint.key, PaintAge{g_paintNow, false}).first->second;
    if (g_paintNow - age.born >= kPaintSettle) return full;
    age.coarse = true;
    return least;
}
// what the pictures are made of: the nodes, and how large they are painted
inline std::string PaintKey(const SurfacePaint& paint) { return paint.key + "@" + std::to_string(PaintSide(paint)); }

struct MaterialInfo {
    std::shared_ptr<const SurfacePaint> paint;
    std::shared_ptr<VolumeSpec> volume;       // set when the material has a volume (read once: volumeRead)
    bool volumeRead = false;
    float color[4] = {0.72f, 0.72f, 0.72f, 1.0f};   // a: 1 lit, 0 constant
    uint32_t texture = 0, normalMap = 0, specularMap = 0;
    float specular[3] = {0, 0, 0};
    float shininess = 50.0f;
    // the Vulkan PBR node
    bool pbr = false, flipGreen = false;
    float roughness = 0.5f, metallic = 0.0f, heightScale = 0.0f;
    uint32_t roughnessMap = 0, metallicMap = 0, aoMap = 0, heightMap = 0, emissiveMap = 0;
    float paintStrength = 1.0f;   // what info.emission holds of the painted emission picture's own scale
    uint32_t angleMap = 0;        // painted values that change with the angle of view (PaintAngles)
    float angle[8] = {0};         // DrawItem::angle
    float aoStrength = 1.0f, normalScale = 1.0f;   // glTF: occlusion strength, normal scale
    int alphaMode = 0;                             // 0 opaque, 1 mask, 2 blend (glTF alphaMode)
    float alpha = 1.0f, alphaCutoff = 0.5f;
    bool bakedNormals = false;                     // normalMap was made from a bump picture (BumpOf)
    float bumpSlope = 0.0f;                        // above 0: normalMap holds height slopes, this much at full
    uint32_t alphaMap = 0;                         // a picture wired to a Cycles shader's Alpha
    bool alphaGrey = false;                        // ... through its Color output: the grey of it counts
    float coat = 0.0f, coatRoughness = 0.03f, coatIor = 1.5f, coatTint[3] = {1, 1, 1};   // layers on the base (linear colours)
    float sheen = 0.0f, sheenRoughness = 0.5f, sheenTint[3] = {1, 1, 1}, anisotropy = 0.0f, anisotropyRotation = 0.0f;
    // a metal's colour towards grazing angles (F82), the share of the diffuse light kept on this side, and what comes through
    // from the other side (translucent): a colour, or in [3] that share of the surface's own picture
    float edgeTint[3] = {1, 1, 1}, diffuseShare = 1.0f, translucent[4] = {0, 0, 0, 0};
    int sheenKind = 0;   // as in mesh.frag
    float toon[4] = {0, 0, 0, 0};   // a Toon shader: kind (1 diffuse, 2 glossy; 0 none), size and smoothness (radians), its share of the surface
    float hair[12] = {0};           // a Hair shader: [0] kind (1 reflection, 2 transmission, 3 principled), [1] share, then its numbers (mesh.frag)
    int packedMaps = 0;                            // glTF packed map: 2 roughness from green, 4 metallic from blue
    // the mesh's vertex colours: 0 its first set (multiplies the colour), 1 the set colourSet names (the Cycles node on
    // the base colour), 2 none (the nodes that read them paint them)
    int colourMode = 0;
    std::string colourSet;
    float subsurface = 0.0f, specularBias = 0.0f;
    float transmission = 0.0f, ior = 1.45f, specularShade[3] = {0, 0, 0};
    float mirror[4] = {0, 0, 0, 0};                // XSI's Reflectivity (DrawItem::mirror); its picture is metallicMap
    float snow[12] = {0};                          // XSI's Snow texture (DrawItem::snow)
    float subsurfaceColor[3] = {-1, 0, 0}, subsurfaceRadius[3] = {0, 0, 0}, emission[3] = {0, 0, 0};
    std::wstring uvName;
    // how the pictures lie on the UVs (a Mapping node: u * tile[0] + tile[2], v * tile[1] + tile[3]), and a second
    // layer of them blended in where the mask is white
    float tile[4] = {1, 1, 0, 0}, tileB[4] = {1, 1, 0, 0}, tileMask[4] = {1, 1, 0, 0};
    uint32_t mask = 0, textureB = 0, normalB = 0, roughnessB = 0;
    // true displacement: from a Cycles Displacement node, or the PBR node set to it
    Displacement displacement;
    bool displaceCycles = false, displaceWorld = false;
};
std::map<uint32_t, MaterialInfo> g_materials;       // by object id; emptied whenever a parameter may have changed
std::map<std::wstring, uint32_t> g_textures;        // by clip and file: loaded once (0 = could not be read)
uint32_t g_nextTexture = 1;
std::set<uint32_t> g_reportedMaterials;
std::vector<std::string> g_warnings;   // what the material being read has that the viewport does not follow
std::set<std::string> g_warned;        // ... and what has been said already

void Warn(std::string& text, const std::string& what) { text += "; " + what; g_warnings.push_back(what); }
bool g_usesSceneTime = false;   // a Scene Time node was read, at frame g_sceneTimeFrame: materials are read again when the frame changes
double g_sceneTimeFrame = 0.0;
void ReportOnce(const std::string& line) { if (g_warned.size() < 200 && g_warned.insert(line).second) Report(line + "\n", true); }
std::map<std::wstring, std::shared_ptr<const HeightMap>> g_heights;   // by clip and file: read once (empty = could not be)
std::set<uint32_t> g_leftOut;   // what the view of the latest redraw has not isolated

// The clip's picture as RGBA bytes, bottom row first.
bool ReadImage(ImageClip2& clip, std::vector<uint8_t>& rgba, int& width, int& height, std::string& note) {
    Image image = clip.GetImage();
    if (!image.IsValid()) { note = "no image data"; return false; }
    LONG w = image.GetResX(), h = image.GetResY();
    const LONG channels = image.GetNumChannels(), size = image.GetChannelSize();
    const uint8_t* data = static_cast<const uint8_t*>(image.GetPixelArray());
    if (w < 1 || h < 1 || !data || channels < 1 || channels > 4 || (size != 1 && size != 2 && size != 4) || double(image.GetPixelArraySize()) < double(w) * h * channels * size) {
        note = "unsupported pixel layout (" + std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(channels) + " channels of " + std::to_string(size) + " bytes)";
        return false;
    }
    // the order of the channels and rows in the raw array is found by comparing with single pixels read through the SDK
    bool swapped = false, topDown = false;
    if (size == 1 && channels >= 3) {
        int score[4] = {0, 0, 0, 0}, samples = 0;
        for (int i = 0; i < 64; ++i) {
            const LONG x = LONG((i * 7919L + 13) % w), y = LONG((i * 6151L + 5) % h);
            unsigned char r = 0, g = 0, b = 0, a = 0;
            if (image.GetPixelValue(float(x), float(y), r, g, b, a) != CStatus::OK) continue;
            ++samples;
            for (int k = 0; k < 4; ++k) {
                const uint8_t* px = data + (size_t((k & 2) ? h - 1 - y : y) * w + x) * channels;
                const uint8_t pr = px[(k & 1) ? 2 : 0], pb = px[(k & 1) ? 0 : 2];
                if (abs(int(pr) - r) <= 1 && abs(int(px[1]) - g) <= 1 && abs(int(pb) - b) <= 1) ++score[k];
            }
        }
        int best = 0;
        for (int k = 1; k < 4; ++k) if (score[k] > score[best]) best = k;
        swapped = (best & 1) != 0; topDown = (best & 2) != 0;
        note = std::string(swapped ? "BGR" : "RGB") + (topDown ? " top-down" : " bottom-up") + ", " + std::to_string(score[best]) + " of " + std::to_string(samples) + " samples match";
    } else note = std::to_string(size) + " bytes per channel, assumed RGB bottom-up";
    width = int(w); height = int(h);
    rgba.assign(size_t(w) * h * 4, 255);
    for (LONG y = 0; y < h; ++y) {
        const uint8_t* row = data + size_t(topDown ? h - 1 - y : y) * w * channels * size;
        uint8_t* out = &rgba[size_t(y) * w * 4];
        for (LONG x = 0; x < w; ++x) {
            uint8_t c[4] = {0, 0, 0, 255};
            for (LONG k = 0; k < channels; ++k) {
                const uint8_t* v = row + (size_t(x) * channels + k) * size;
                if (size == 1) c[k] = *v;
                else if (size == 2) c[k] = v[1];
                else { float f; std::memcpy(&f, v, 4); c[k] = uint8_t(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.0f + 0.5f); }
            }
            if (channels < 3) { c[3] = channels == 2 ? c[1] : 255; c[1] = c[2] = c[0]; }
            out[x * 4 + 0] = c[swapped ? 2 : 0]; out[x * 4 + 1] = c[1]; out[x * 4 + 2] = c[swapped ? 0 : 2]; out[x * 4 + 3] = c[3];
        }
    }
    return true;
}

// A normal map with its x kept in alpha (the compressed "DXT5nm" layout) is unpacked.
bool UnpackNormals(std::vector<uint8_t>& rgba) {
    uint8_t low[4] = {255, 255, 255, 255}, high[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < rgba.size(); ++i) { low[i & 3] = (std::min)(low[i & 3], rgba[i]); high[i & 3] = (std::max)(high[i & 3], rgba[i]); }
    if (!(high[0] - low[0] <= 8 && high[3] - low[3] > 32)) return false;
    for (size_t i = 0; i < rgba.size(); i += 4) {
        const float x = rgba[i + 3] / 127.5f - 1.0f, y = rgba[i + 1] / 127.5f - 1.0f, z = std::sqrt((std::max)(0.0f, 1.0f - x * x - y * y));
        rgba[i] = rgba[i + 3]; rgba[i + 2] = uint8_t((z + 1.0f) * 127.5f + 0.5f);
    }
    return true;
}

// Whether the clip shows its file as it is: nothing in the clip crops, flips or recolours it, and it is a single still.
bool ShowsItsFile(ImageClip2& clip) {
    const std::pair<const wchar_t*, double> plain[] = {{L"Radius", 0}, {L"Hue", 0}, {L"Saturation", 100}, {L"Gain", 100}, {L"Brightness", 0}, {L"Xmin", 0}, {L"Xmax", 1},
        {L"Ymin", 0}, {L"Ymax", 1}, {L"GrayScale", 0}, {L"SixteenBitsPerChannel", 0}, {L"FlipX", 0}, {L"FlipY", 0}, {L"Exposure", 0}, {L"FieldType", 0}};
    for (const auto& p : plain) {
        const Parameter value = clip.GetParameter(p.first);
        if (!value.IsValid() || std::fabs(double(value.GetValue()) - p.second) > 1e-6) return false;
    }
    const Source source(clip.GetSource());
    if (!source.IsValid()) return false;
    const Parameter frames = source.GetParameter(L"NumberOfFrames");
    return frames.IsValid() && double(frames.GetValue()) <= 1.0;
}

// Most of the time a scene takes to appear goes into its pictures, and Softimage decodes them one at a time. Plain
// picture files are therefore decoded here, several at once: a clip gets its id straight away and the pixels follow
// before the view is drawn.
struct Decoded { bool ok = false; int width = 0, height = 0; std::vector<uint8_t> rgba; };
struct Decoding { uint32_t id; CRef clip; std::wstring key; bool normals; std::string name; size_t pixels; std::future<Decoded> job; };
std::deque<Decoding> g_decoding;

// The picture as Softimage reads it.
bool LoadThroughSoftimage(ImageClip2& clip, uint32_t id, bool normals, int& w, int& h, std::string& note) {
    std::vector<uint8_t> rgba;
    if (!ReadImage(clip, rgba, w, h, note)) return false;
    if (normals && UnpackNormals(rgba)) note += ", x taken from alpha";
    std::string err;
    if (InteropSetTexture(id, rgba.data(), w, h, err)) return true;
    note = err;
    return false;
}

void FinishOldestPicture() {
    Decoding d = std::move(g_decoding.front());
    g_decoding.pop_front();
    const Decoded picture = d.job.get();
    std::string err;
    if (picture.ok && InteropSetTexture(d.id, picture.rgba.data(), picture.width, picture.height, err)) return;
    // a file that opened but could not be read to its end, or no room for it: Softimage's reading is tried
    ImageClip2 clip(d.clip);
    int w = 0, h = 0;
    std::string note;
    if (clip.IsValid() && LoadThroughSoftimage(clip, d.id, d.normals, w, h, note)) return;
    g_textures[d.key] = 0;
    Report("image " + d.name + " NOT loaded: " + (err.empty() ? note : err) + "\n", true);
}

void FinishPictures() { while (!g_decoding.empty()) FinishOldestPicture(); }

// Loads a clip's picture once.
uint32_t LoadClip(ImageClip2& clip, bool normals, std::string& text) {
    const std::wstring path = clip.GetFileName().GetWideString();
    // a clip that shows its file as it is shares one texture with every other that does (a scene of many materials with the same
    // pictures would otherwise hold a copy for each, and run the video memory out); an edited clip is its own
    const bool plainFile = ShowsItsFile(clip);
    std::wstring lowered = path;
    for (wchar_t& c : lowered) c = wchar_t(towlower(c));
    const std::wstring key = (plainFile ? L"file|" + lowered : std::wstring(clip.GetFullName().GetWideString()) + L"|" + path) + (normals ? L"|n" : L"");
    const std::string file = clip.GetFileName().GetAsciiString();
    const auto known = g_textures.find(key);
    if (known != g_textures.end()) { text = "image " + file; return known->second; }
    int w = 0, h = 0;
    if (plainFile && ImageFileSize(path, w, h)) {
        // no more at once than the processor can work on, and not too many large ones: each is held whole in memory
        static const size_t atOnce = (std::min)((std::max)(std::thread::hardware_concurrency(), 2u), 8u);
        const size_t pixels = size_t(w) * h, most = size_t(4) * 8192 * 8192;
        auto held = [] { size_t sum = 0; for (const Decoding& d : g_decoding) sum += d.pixels; return sum; };
        while (!g_decoding.empty() && (g_decoding.size() >= atOnce || held() + pixels > most)) FinishOldestPicture();
        const uint32_t id = g_nextTexture++;
        std::future<Decoded> job = std::async(std::launch::async, [path, normals] {
            Decoded d;
            d.ok = ImageFileRead(path, d.rgba, d.width, d.height);
            if (d.ok && normals) UnpackNormals(d.rgba);
            return d;
        });
        g_decoding.push_back({id, clip.GetRef(), key, normals, file, pixels, std::move(job)});
        g_textures[key] = id;
        text = "image " + file + " " + std::to_string(w) + "x" + std::to_string(h) + " (read from the file)";
        return id;
    }
    std::string note;
    const uint32_t id = LoadThroughSoftimage(clip, g_nextTexture, normals, w, h, note) ? g_nextTexture++ : 0;
    g_textures[key] = id;
    text = "image " + file + (id ? " " + std::to_string(w) + "x" + std::to_string(h) + " (" + note + ")" : " NOT loaded: " + note);
    return id;
}

// The clip's picture as heights, kept on the processor (no larger than 2048: the split mesh has no use for more).
std::shared_ptr<const HeightMap> LoadHeight(ImageClip2& clip, std::string& text) {
    const std::wstring path = clip.GetFileName().GetWideString();
    const bool plainFile = ShowsItsFile(clip);
    const std::wstring key = plainFile ? L"file|" + path : std::wstring(clip.GetFullName().GetWideString()) + L"|" + path;
    const auto known = g_heights.find(key);
    if (known != g_heights.end()) return known->second;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    std::string note;
    std::shared_ptr<HeightMap> map;
    if ((plainFile && ImageFileRead(path, rgba, w, h)) || ReadImage(clip, rgba, w, h, note)) {
        map = std::make_shared<HeightMap>();
        map->Make(rgba.data(), w, h);
        while (map->levels.size() > 1 && (std::max)(map->levels[0].width, map->levels[0].height) > 2048) map->levels.erase(map->levels.begin());
    } else text += "; height picture " + std::string(clip.GetFileName().GetAsciiString()) + " NOT loaded: " + note;
    g_heights[key] = map;
    return map;
}

// The clip's picture as colours (a vector displacement), kept on the processor
std::shared_ptr<const HeightMap> LoadColours(ImageClip2& clip, bool srgb, std::string& text) {
    const std::wstring path = clip.GetFileName().GetWideString();
    const bool plainFile = ShowsItsFile(clip);
    const std::wstring key = (plainFile ? (srgb ? L"coloursS|" : L"colours|") + path : std::wstring(clip.GetFullName().GetWideString()) + (srgb ? L"|coloursS|" : L"|colours|") + path);
    const auto known = g_heights.find(key);
    if (known != g_heights.end()) return known->second;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    std::string note;
    std::shared_ptr<HeightMap> map;
    if ((plainFile && ImageFileRead(path, rgba, w, h)) || ReadImage(clip, rgba, w, h, note)) {
        if (srgb) {   // an image node left on Color is read as sRGB, so Cycles moves by the linear values
            uint8_t linear[256];
            for (int v = 0; v < 256; ++v) {
                const double s = v / 255.0, l = s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
                linear[v] = uint8_t(l * 255.0 + 0.5);
            }
            for (size_t k = 0; k + 3 < rgba.size(); k += 4) for (int c = 0; c < 3; ++c) rgba[k + c] = linear[rgba[k + c]];
        }
        map = std::make_shared<HeightMap>();
        map->MakeColour(rgba.data(), w, h);
        while (map->levels.size() > 1 && (std::max)(map->levels[0].width, map->levels[0].height) > 2048) map->levels.erase(map->levels.begin());
    } else text += "; displacement picture " + std::string(clip.GetFileName().GetAsciiString()) + " NOT loaded: " + note;
    g_heights[key] = map;
    return map;
}

std::string ProgramOf(const Shader& shader) {
    std::string program = shader.GetProgID().GetAsciiString();
    std::transform(program.begin(), program.end(), program.begin(), [](char c) { return char(tolower(static_cast<unsigned char>(c))); });
    return program;
}

// The shader a connection comes from.
Shader ShaderBehind(const CRef& source) {
    Shader shader(source);
    if (!shader.IsValid() && source.IsValid()) shader = Shader(SIObject(source).GetParent());
    return shader;
}

bool FindNormalClip(const CRef& source, bool inside, int depth, CRef& found);

// The Strength of the normal map node found on the way from a Normal input (1 when it has none).
bool NormalStrength(const CRef& source, int depth, float& strength) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 8) return false;
    const bool here = ProgramOf(shader).find("normalmap") != std::string::npos;
    CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (here) {
            const std::string name = p.GetScriptName().GetAsciiString();
            if (name == "Strength" && !p.GetSource().IsValid()) { strength = (std::max)(float(double(p.GetValue())), 0.0f); return true; }
        } else if (p.GetSource().IsValid() && NormalStrength(p.GetSource(), depth + 1, strength)) return true;
    }
    return here;
}

// What tells that a material's displacement changed, and the meshes using it must be made again.
std::string ShiftOf(const MaterialInfo& info) {
    const Displacement& d = info.displacement;
    std::string paint = info.paint && info.paint->deep ? "paint " + PaintKey(*info.paint) : std::string();   // (painted per object: read again when it changes)
    if (info.colourMode) paint += "colours " + std::to_string(info.colourMode) + info.colourSet;
    if (!d.on) return paint;
    std::string layers;
    for (const float* tile : {d.tile, d.tileB, d.tileMask})
        for (int k = 0; k < 4; ++k) layers += " " + std::to_string(tile[k]);
    return std::to_string(d.height) + " " + std::to_string(d.midlevel) + " " + std::to_string(d.scale) + " " + std::to_string(reinterpret_cast<uintptr_t>(d.map.get()))
        + " " + std::to_string(reinterpret_cast<uintptr_t>(d.mapB.get())) + " " + std::to_string(reinterpret_cast<uintptr_t>(d.mask.get())) + layers
        + (info.displaceWorld ? " world" : "") + (info.displaceCycles ? " cycles" : "") + (d.vector ? " vector" + std::to_string(d.space) : "") + paint;
}

uint32_t TextureOf(const Material& material, std::string& text) {
    const ImageClip current = material.GetCurrentImageClip();
    if (!current.IsValid()) return 0;
    ImageClip2 clip(current.GetRef());
    if (!clip.IsValid()) { text = "image clip not readable"; return 0; }
    return LoadClip(clip, false, text);
}

// Follows a render tree connection back to the image of a normal map shader (XSINormalMap2 and its relatives),
// through compounds. `inside` tells that such a shader has been passed.
bool FindNormalClip(const CRef& source, bool inside, int depth, CRef& found) {
    if (!source.IsValid() || depth > 8) return false;
    if (ImageClip2(source).IsValid()) { found = source; return inside; }
    Shader shader(source);
    if (!shader.IsValid()) shader = Shader(SIObject(source).GetParent());   // a connection comes from a shader's output
    if (!shader.IsValid()) return false;
    std::string program = shader.GetProgID().GetAsciiString();
    std::transform(program.begin(), program.end(), program.begin(), [](char c) { return char(tolower(static_cast<unsigned char>(c))); });
    inside = inside || program.find("normalmap") != std::string::npos;
    CParameterRefArray& params = shader.GetParameters();
    for (int pass = 0; pass < 2; ++pass)   // the shader's own map first, then whatever else feeds it
        for (LONG i = 0; i < params.GetCount(); ++i) {
            const Parameter p(params[i]);
            if ((std::string(p.GetScriptName().GetAsciiString()) == "Map") != (pass == 0)) continue;
            if (FindNormalClip(p.GetSource(), inside, depth + 1, found)) return true;
        }
    return false;
}

// The picture painted on the surface: XSI's current one. That may be a picture used only for bump, transparency or
// normals (`notColour`); then it is the one behind the shader's colour input, if any.
Shader SurfaceShader(const Material& material);
uint32_t ColourTextureOf(const Material& material, const std::set<std::wstring>& notColour, std::string& text) {
    const ImageClip current = material.GetCurrentImageClip();
    if (!current.IsValid()) return 0;
    ImageClip2 shown(current.GetRef());
    if (!shown.IsValid() || !notColour.count(shown.GetFileName().GetWideString())) return TextureOf(material, text);
    const Shader surface = SurfaceShader(material);
    if (!surface.IsValid()) return 0;
    for (const wchar_t* name : {L"diffuse", L"color"}) {
        const Parameter colour(surface.GetParameters().GetItem(name));
        CRef found;
        if (colour.IsValid() && colour.GetSource().IsValid() && FindNormalClip(colour.GetSource(), true, 0, found)) {
            ImageClip2 behind(found);
            return LoadClip(behind, false, text);
        }
    }
    return 0;
}

// The material's Bump Map port and the surface shader's bump input (either may be missing).
void BumpPorts(const Material& material, Parameter out[2]) {
    CParameterRefArray& params = material.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (std::string(p.GetScriptName().GetAsciiString()) == "normal") out[0] = p;
    }
    const Shader surface = SurfaceShader(material);
    if (surface.IsValid()) out[1] = Parameter(surface.GetParameters().GetItem(L"bump"));
}

Shader ImageShaderOf(const CRef& source, int depth);
uint32_t TiledNormals(ImageClip2& clip, const Shader& image, std::string& text);
bool ImageInto(const CRef& source, int depth, CRef& found);

// `added`: it sits on the shader's bump input, where the renderer adds its normal to the surface's (measured).
uint32_t NormalMapOf(const Material& material, std::string& text, bool* added = nullptr) {
    Parameter ports[2];
    BumpPorts(material, ports);
    for (int k = 0; k < 2; ++k) {
        CRef found;
        if (!ports[k].IsValid() || !FindNormalClip(ports[k].GetSource(), false, 0, found)) continue;
        ImageClip2 clip(found);
        if (added) *added = k == 1;
        return TiledNormals(clip, ImageShaderOf(ports[k].GetSource(), 0), text);
    }
    return 0;
}

// Highlights: Phong-like shaders only. The colour and exponent are XSI's OpenGL translation; an image wired to the
// surface shader's `specular` input replaces the colour.
void SpecularOf(const Material& material, const OGLMaterial& ogl, MaterialInfo& info, std::string& text) {
    const siShadingModel model = ogl.GetShadingModel();
    if (model != siShadingModelPhong && model != siShadingModelBlinn) return;
    const CColor c = ogl.GetSpecular();
    info.specular[0] = float(c.r); info.specular[1] = float(c.g); info.specular[2] = float(c.b);
    const double decay = ogl.GetDecay();
    if (decay > 0) info.shininess = float(decay);
    CParameterRefArray& params = material.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter surface(params[i]);
        if (std::string(surface.GetScriptName().GetAsciiString()) != "surface" || !surface.GetSource().IsValid()) continue;
        Shader shader(surface.GetSource());
        if (!shader.IsValid()) shader = Shader(SIObject(surface.GetSource()).GetParent());
        if (!shader.IsValid()) break;
        CParameterRefArray& inputs = shader.GetParameters();
        bool inUse = true;
        CRef clipRef;
        bool mapped = false;
        for (LONG k = 0; k < inputs.GetCount(); ++k) {
            const Parameter p(inputs[k]);
            const std::string name = p.GetScriptName().GetAsciiString();
            if (name == "specular_inuse") inUse = bool(p.GetValue());
            else if (name == "specular") mapped = FindNormalClip(p.GetSource(), true, 0, clipRef);
        }
        if (!inUse) { info.specular[0] = info.specular[1] = info.specular[2] = 0.0f; return; }
        if (mapped) {
            ImageClip2 clip(clipRef);
            info.specularMap = LoadClip(clip, false, text);
            if (info.specularMap) info.specular[0] = info.specular[1] = info.specular[2] = 1.0f;
        }
        break;
    }
}

// The shader feeding a material's surface port.
Shader SurfaceShader(const Material& material) {
    CParameterRefArray& params = material.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter surface(params[i]);
        if (std::string(surface.GetScriptName().GetAsciiString()) != "surface" || !surface.GetSource().IsValid()) continue;
        Shader shader(surface.GetSource());
        return shader.IsValid() ? shader : Shader(SIObject(surface.GetSource()).GetParent());
    }
    return Shader();
}

// The shader (or image clip) feeding a parameter.
CRef SourceOf(const Parameter& p) { return p.IsValid() ? CRef(p.GetSource()) : CRef(); }

Shader SourceShader(const Parameter& p) {
    const CRef source = SourceOf(p);
    if (!source.IsValid()) return Shader();
    Shader shader(source);
    return shader.IsValid() ? shader : Shader(SIObject(source).GetParent());
}

// ---- bump and transparency of XSI's own shaders: each is made into a picture the renderer already draws ----

// A clip's pixels, first row at v = 0.
bool ClipPixels(ImageClip2& clip, std::vector<uint8_t>& rgba, int& w, int& h) {
    std::string note;
    if (ShowsItsFile(clip) && ImageFileRead(clip.GetFileName().GetWideString(), rgba, w, h)) return true;
    return ReadImage(clip, rgba, w, h, note);
}

// The texture of a picture made here, made again (under the same id) when `made` changes; 0: could not be.
std::map<std::wstring, float> g_slopes;   // of a Bumpmap shader's picture: the steepest slope in it
template <class Make> uint32_t MadeTexture(const std::wstring& key, const std::string& made, const Make& make) {
    Baked& baked = g_baked[key];
    if (baked.id && baked.made == made) return baked.id;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    std::string err;
    if (!make(rgba, w, h)) return 0;
    const uint32_t id = baked.id ? baked.id : g_nextTexture;
    if (!InteropSetTexture(id, rgba.data(), w, h, err)) { Report(err + "\n", true); return 0; }
    if (!baked.id) ++g_nextTexture;
    baked.id = id; baked.made = made;
    return id;
}

// ---- XSI's own texture shaders: their tiling (repeats, alternate, min, max) and procedural textures (xsi_textures) ----

XsiValues ValuesOf(const Shader& shader, std::string& made) {
    XsiValues values;
    const CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        const std::string name = p.GetScriptName().GetAsciiString();
        const bool vector = name == "repeats" || name == "min" || name == "max" || name == "frequencies" || name == "Origin";
        const bool colour = name.find("color") != std::string::npos || name.find("_col") != std::string::npos;
        std::vector<float> out;
        if (vector || (colour && p.GetParameter(L"red").IsValid())) {
            for (const wchar_t* part : {vector ? L"x" : L"red", vector ? L"y" : L"green", vector ? L"z" : L"blue"}) {
                const Parameter q = p.GetParameter(part);
                if (q.IsValid()) out.push_back(float(double(q.GetValue())));
            }
        } else {
            const CValue v = p.GetValue();
            if (v.m_t == CValue::siBool) out.push_back(bool(v) ? 1.0f : 0.0f);
            else if (v.m_t == CValue::siFloat || v.m_t == CValue::siDouble) out.push_back(float(double(v)));
            else if (v.m_t == CValue::siInt2 || v.m_t == CValue::siInt4 || v.m_t == CValue::siUInt1 || v.m_t == CValue::siUInt4) out.push_back(float(LONG(v)));
        }
        if (out.empty()) continue;
        made += name;
        for (float f : out) made += " " + std::to_string(f);
        values[name] = out;
    }
    return values;
}

XsiTiling TilingFrom(const Shader& shader) {
    XsiTiling tiling;
    if (!shader.IsValid()) return tiling;
    std::string unused;
    const XsiValues values = ValuesOf(shader, unused);
    auto three = [&](const char* name, float out[3]) {
        const auto found = values.find(name);
        if (found != values.end() && found->second.size() >= 3) std::copy(found->second.begin(), found->second.begin() + 3, out);
    };
    three("repeats", tiling.repeats); three("min", tiling.min); three("max", tiling.max);
    const char* alternate[3] = {"alt_x", "alt_y", "alt_z"};
    for (int k = 0; k < 3; ++k) { const auto found = values.find(alternate[k]); tiling.alternate[k] = found != values.end() && !found->second.empty() && found->second[0] > 0.5f; }
    return tiling;
}

// The Image shader on the way from a connection (the one whose tiling a picture has).
Shader ImageShaderOf(const CRef& source, int depth) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 8) return Shader();
    if (ProgramOf(shader).find("txt2d-image") != std::string::npos) return shader;
    const CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (!p.GetSource().IsValid()) continue;
        const Shader found = ImageShaderOf(p.GetSource(), depth + 1);
        if (found.IsValid()) return found;
    }
    return Shader();
}

std::string Words(const XsiTiling& t) {
    char words[200];
    snprintf(words, sizeof words, "%g %g %d %d %g %g %g %g ", t.repeats[0], t.repeats[1], t.alternate[0] ? 1 : 0, t.alternate[1] ? 1 : 0, t.min[0], t.min[1], t.max[0], t.max[1]);
    return words;
}

// A clip's pixels as they lie over one 0..1 square of the UVs, by the tiling of the shader they come from: for the maps the
// shaders read straight from the UVs (bump, normals, transparency). Colour pictures are tiled by the sampler instead.
bool TiledPixels(ImageClip2& clip, const XsiTiling& tiling, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (!ClipPixels(clip, rgba, w, h) || w < 1 || h < 1) return false;
    if (tiling.Plain()) return true;
    std::vector<uint8_t> spread;
    int sw = 0, sh = 0;
    XsiSpread(rgba, w, h, tiling, 4096, spread, sw, sh);
    rgba.swap(spread); w = sw; h = sh;
    return true;
}

// A normal map picture by its shader's tiling.
uint32_t TiledNormals(ImageClip2& clip, const Shader& image, std::string& text) {
    const XsiTiling tiling = TilingFrom(image);
    if (tiling.Plain()) return LoadClip(clip, true, text);
    const std::string file = clip.GetFileName().GetAsciiString();
    const uint32_t id = MadeTexture(std::wstring(L"tilednormals|") + image.GetFullName().GetWideString(), Words(tiling) + file, [&](std::vector<uint8_t>& out, int& w, int& h) {
        if (!TiledPixels(clip, tiling, out, w, h)) return false;
        UnpackNormals(out);
        return true;
    });
    if (id) text = "image " + file + ", tiled";
    return id;
}

// ---- textures behind mixers and other nodes: put together as a graph and drawn into one picture (xsi_shaders.h) ----

struct GraphBuild {
    std::string made;        // what the picture depends on
    std::string missing;     // the first node that cannot be run here
    std::wstring uvName;     // the texture space of the first texture that names one
    int largest = 0;         // the longest side of the pictures in it, as they lie over the UVs
};

// "sib_color_X_color" from "Softimage.sib_color_X_color.1.0" (names of functions: the letters' case counts)
std::string FunctionOf(const Shader& shader) {
    const std::string program = shader.GetProgID().GetAsciiString();
    const size_t from = program.find('.'), to = program.find('.', from == std::string::npos ? from : from + 1);
    return from == std::string::npos ? program : program.substr(from + 1, to == std::string::npos ? to : to - from - 1);
}

XsiGraph GraphOf(const CRef& source, int depth, GraphBuild& build);

XsiGraph PictureGraph(const CRef& clipRef, const XsiTiling& tiling, GraphBuild& build) {
    ImageClip2 clip(clipRef);
    auto pixels = std::make_shared<std::vector<uint8_t>>();
    int w = 0, h = 0;
    if (!ClipPixels(clip, *pixels, w, h) || w < 1 || h < 1) return {};
    build.made += std::string("picture ") + clip.GetFileName().GetAsciiString() + " " + Words(tiling);
    build.largest = (std::max)(build.largest, int((std::max)(w * std::fabs(tiling.repeats[0]), h * std::fabs(tiling.repeats[1]))));
    return XsiPictureGraph(pixels, w, h, tiling);
}

XsiGraph GraphOf(const CRef& source, int depth, GraphBuild& build) {
    if (!source.IsValid() || depth > 12) return {};
    if (ImageClip2(source).IsValid()) return PictureGraph(source, XsiTiling{}, build);
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid()) return {};
    const std::string program = ProgramOf(shader), function = FunctionOf(shader);
    auto missing = [&]() -> XsiGraph {
        if (build.missing.empty()) build.missing = shader.GetName().GetAsciiString();
        return {};
    };
    if (program.find("txt2d-image") != std::string::npos) {
        const Parameter tex(shader.GetParameters().GetItem(L"tex"));
        CRef found;
        if (!tex.IsValid() || !FindNormalClip(tex.GetSource(), true, 0, found)) return missing();
        const XsiGraph picture = PictureGraph(found, TilingFrom(shader), build);
        return picture ? picture : missing();
    }
    const CParameterRefArray& params = shader.GetParameters();
    // converters: a number is the average of a colour, the rest is passed as it is
    if (function.rfind("sib_color_to_scalar", 0) == 0 || function.rfind("sib_color_to_vector", 0) == 0 || function.rfind("sib_vector_to_color", 0) == 0) {
        const Parameter input(params.GetItem(L"input"));
        if (!input.IsValid() || !input.GetSource().IsValid()) return missing();
        const XsiGraph from = GraphOf(input.GetSource(), depth + 1, build);
        if (!from || function.rfind("sib_color_to_scalar", 0) != 0) return from;
        build.made += "number ";
        return [from](float u, float v, float rgba[4]) { from(u, v, rgba); rgba[0] = rgba[1] = rgba[2] = (rgba[0] + rgba[1] + rgba[2]) / 3.0f; };
    }
    const XsiProcedural kind = XsiProceduralOf(program);
    if (kind != kXsiNone) {
        build.made += program + " ";
        const XsiValues values = ValuesOf(shader, build.made);
        std::map<std::string, XsiGraph> wired;
        for (LONG i = 0; i < params.GetCount(); ++i) {
            const Parameter p(params[i]);
            const std::string name = p.GetScriptName().GetAsciiString();
            if (name == "coord" || !p.GetSource().IsValid()) continue;
            build.made += name + "<- ";
            const XsiGraph from = GraphOf(p.GetSource(), depth + 1, build);
            if (from) wired[name] = from;
        }
        const Parameter space(params.GetItem(L"tspace_id"));
        if (space.IsValid() && build.uvName.empty()) { const CString set = space.GetValue().GetAsText(); if (!set.IsEmpty()) build.uvName = set.GetWideString(); }
        const XsiGraph graph = XsiProceduralGraph(kind, values, TilingFrom(shader), wired);
        return graph ? graph : missing();
    }
    // a node Softimage's own code works out, on what its inputs give
    build.made += function + "(";
    std::vector<XsiParameter> parameters;
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        XsiParameter to;
        to.name = p.GetScriptName().GetAsciiString();
        if (to.name == "Name" || to.name == "out") continue;
        const Parameter red = p.GetParameter(L"red"), x = p.GetParameter(L"x");
        const bool colour = red.IsValid(), vector = !colour && x.IsValid();
        if (colour || vector) {
            const wchar_t* parts[4] = {colour ? L"red" : L"x", colour ? L"green" : L"y", colour ? L"blue" : L"z", L"alpha"};
            to.words = colour ? 4 : 3;
            for (int k = 0; k < to.words; ++k) {
                const Parameter part = p.GetParameter(parts[k]);
                if (part.IsValid()) to.value[k] = float(double(part.GetValue()));
            }
        } else {
            const CValue v = p.GetValue();
            if (v.m_t == CValue::siBool) { to.whole = true; to.value[0] = bool(v) ? 1.0f : 0.0f; }
            else if (v.m_t == CValue::siFloat || v.m_t == CValue::siDouble) to.value[0] = float(double(v));
            else { to.whole = true; if (v.m_t == CValue::siInt2 || v.m_t == CValue::siInt4 || v.m_t == CValue::siUInt1 || v.m_t == CValue::siUInt4) to.value[0] = float(LONG(v)); }
        }
        build.made += to.name;
        for (int k = 0; k < to.words; ++k) build.made += " " + std::to_string(to.value[k]);
        if (p.GetSource().IsValid()) {
            build.made += "<- ";
            to.source = GraphOf(p.GetSource(), depth + 1, build);
        }
        parameters.push_back(std::move(to));
    }
    build.made += ") ";
    const XsiGraph graph = XsiNodeGraph(function, std::move(parameters));
    return graph ? graph : missing();
}

// The picture a graph is drawn into: as fine as the pictures in it, at least 1024, at most 2048.
int GraphSide(const GraphBuild& build) { return (std::min)((std::max)(build.largest, 1024), 2048); }

// Whether a connection is an Image shader's picture (converters passed), which needs no graph.
bool PlainPicture(const CRef& source) {
    CRef at = source;
    for (int depth = 0; depth < 6 && at.IsValid(); ++depth) {
        if (ImageClip2(at).IsValid()) return true;
        const Shader shader = ShaderBehind(at);
        if (!shader.IsValid()) return false;
        const std::string program = ProgramOf(shader);
        if (program.find("txt2d-image") != std::string::npos) return true;
        if (program.find("color_to") == std::string::npos && program.find("to_color") == std::string::npos) return false;
        const Parameter input(shader.GetParameters().GetItem(L"input"));
        at = input.IsValid() ? CRef(input.GetSource()) : CRef();
    }
    return false;
}

// What is wired to a setting that is not simply a picture, drawn as one; false: it is a picture, or cannot be run.
bool DrawnSource(const CRef& source, std::vector<uint8_t>& rgba, int& w, int& h, std::string& made) {
    if (PlainPicture(source)) return false;
    GraphBuild build;
    const XsiGraph graph = GraphOf(source, 0, build);
    if (!graph) return false;
    w = h = GraphSide(build);
    XsiBakeGraph(graph, w, h, rgba);
    made = build.made;
    return true;
}

// The colour from XSI's own texture shaders: an Image shader's tiling, or a texture or mix of textures made into a picture.
void XsiColourOf(const Material& material, MaterialInfo& info, std::string& text) {
    const Shader surface = SurfaceShader(material);
    if (!surface.IsValid()) return;
    CRef source;
    for (const wchar_t* name : {L"diffuse", L"color"}) {
        const Parameter colour(surface.GetParameters().GetItem(name));
        if (colour.IsValid() && colour.GetSource().IsValid()) { source = colour.GetSource(); break; }
    }
    Shader texture = ShaderBehind(source);
    for (int depth = 0; texture.IsValid() && depth < 4 && ProgramOf(texture).find("color_to") != std::string::npos; ++depth) {   // converters are passed
        CRef behind;
        const CParameterRefArray& params = texture.GetParameters();
        for (LONG i = 0; i < params.GetCount() && !behind.IsValid(); ++i) behind = Parameter(params[i]).GetSource();
        texture = ShaderBehind(behind);
    }
    if (!texture.IsValid()) return;
    const std::string program = ProgramOf(texture);
    const bool image = program.find("txt2d-image") != std::string::npos;
    const XsiProcedural kind = XsiProceduralOf(program);
    bool wired = false;   // something is connected to a texture's settings
    if (kind != kXsiNone) {
        const CParameterRefArray& params = texture.GetParameters();
        for (LONG i = 0; i < params.GetCount() && !wired; ++i) wired = std::string(Parameter(params[i]).GetScriptName().GetAsciiString()) != "coord" && Parameter(params[i]).GetSource().IsValid();
    }
    if (!image && (kind == kXsiNone || wired)) {   // mixers and other nodes: the whole of it, drawn over one square of the UVs
        GraphBuild build;
        const XsiGraph graph = GraphOf(source, 0, build);
        if (!graph) {
            if (!build.missing.empty()) text += "; colour through " + build.missing + ": not shown";
            return;
        }
        const int side = GraphSide(build);
        info.texture = MadeTexture(std::wstring(L"xsitexture|") + std::to_wstring(material.GetObjectID()), build.made, [&](std::vector<uint8_t>& out, int& w, int& h) {
            w = h = side;
            XsiBakeGraph(graph, w, h, out);
            return true;
        });
        if (!info.texture) return;
        info.color[0] = info.color[1] = info.color[2] = 1.0f;
        info.tile[0] = info.tile[1] = 1.0f; info.tile[2] = info.tile[3] = 0.0f;
        if (!build.uvName.empty() && info.uvName.empty()) info.uvName = build.uvName;
        text += "; textures mixed";
        if (!build.missing.empty()) text += " (" + build.missing + " is left out)";
        return;
    }
    const XsiTiling tiling = TilingFrom(texture);
    const std::wstring key = std::wstring(L"xsitexture|") + std::to_wstring(material.GetObjectID());
    float tile[2] = {1.0f, 1.0f};
    if (image) {
        if (tiling.Plain()) return;
        const Parameter tex(texture.GetParameters().GetItem(L"tex"));
        CRef found;
        if (!tex.IsValid() || !FindNormalClip(tex.GetSource(), true, 0, found)) return;
        ImageClip2 clip(found);
        const std::string file = clip.GetFileName().GetAsciiString();
        if (!tiling.Cropped() && !tiling.alternate[0] && !tiling.alternate[1]) {   // repeats alone: the sampler does it, the picture whole
            std::string note;
            info.texture = LoadClip(clip, false, note);
            tile[0] = tiling.repeats[0]; tile[1] = tiling.repeats[1];
        } else {
            std::vector<uint8_t> rgba;
            int w = 0, h = 0;
            float cut[2] = {1.0f, 1.0f};
            // (the tiling values follow from the settings alone: they are the same whether or not the picture is made again)
            cut[0] = tiling.repeats[0] / (tiling.alternate[0] ? 2.0f : 1.0f); cut[1] = tiling.repeats[1] / (tiling.alternate[1] ? 2.0f : 1.0f);
            info.texture = MadeTexture(key, Words(tiling) + file, [&](std::vector<uint8_t>& out, int& ow, int& oh) {
                float unused[2];
                if (!ClipPixels(clip, rgba, w, h) || w < 1 || h < 1) return false;
                XsiBakePicture(rgba, w, h, tiling, out, ow, oh, unused);
                return true;
            });
            tile[0] = cut[0]; tile[1] = cut[1];
        }
        text += "; picture tiled " + std::to_string(tiling.repeats[0]) + " x " + std::to_string(tiling.repeats[1]);
    } else {
        if (!XsiCanShow(kind)) return;
        std::string made = program + " ";
        const XsiValues values = ValuesOf(texture, made);
        const bool snow = kind == kXsiSnow;
        info.texture = MadeTexture(key, made, [&](std::vector<uint8_t>& out, int& w, int& h) {
            float unused[2];
            if (!snow) { XsiBakeProcedural(kind, values, tiling, 1024, out, w, h, unused); return true; }
            // snow lies by the way the surface faces: the picture holds its noise (half grey: none), mesh.frag does the rest
            XsiTiling one = tiling;
            one.repeats[0] = tiling.alternate[0] ? 2.0f : 1.0f; one.repeats[1] = tiling.alternate[1] ? 2.0f : 1.0f;
            w = 512 * (tiling.alternate[0] ? 2 : 1); h = 512 * (tiling.alternate[1] ? 2 : 1);
            XsiBakeGraph([&values, &one](float u, float v, float rgba[4]) {
                float t[3];
                XsiTileAt(one, u, v, t);
                rgba[0] = rgba[1] = rgba[2] = XsiSnowNoise(values, t) + 0.5f; rgba[3] = 1.0f;
            }, w, h, out);
            return true;
        });
        if (snow) {
            auto value = [&](const char* name, int k, float without) {
                const auto found = values.find(name);
                return found != values.end() && int(found->second.size()) > k ? found->second[k] : without;
            };
            for (int k = 0; k < 3; ++k) { info.snow[k] = value("snow_col", k, 1.0f); info.snow[4 + k] = value("surface_col", k, 0.0f); }
            info.snow[3] = value("thickness", 0, 1.0f); info.snow[7] = value("threshold", 0, 0.8f);
            info.snow[8] = value("depth_decay", 0, 3.0f);
        }
        tile[0] = tiling.repeats[0] / (tiling.alternate[0] ? 2.0f : 1.0f); tile[1] = tiling.repeats[1] / (tiling.alternate[1] ? 2.0f : 1.0f);
        text += std::string("; ") + texture.GetName().GetAsciiString() + " texture";
        const Parameter space(texture.GetParameters().GetItem(L"tspace_id"));
        if (space.IsValid()) { const CString set = space.GetValue().GetAsText(); if (!set.IsEmpty() && info.uvName.empty()) info.uvName = set.GetWideString(); }
    }
    if (!info.texture) return;
    info.color[0] = info.color[1] = info.color[2] = 1.0f;
    info.tile[0] = tile[0]; info.tile[1] = tile[1];
}

// The first image with its Bump switched on, or Bumpmap shader (sib_zbump), on the way from a connection.
Shader BumpShader(const CRef& source, int depth) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 8) return Shader();
    const std::string program = ProgramOf(shader);
    const CParameterRefArray& params = shader.GetParameters();
    if (program.find("txt2d-image") != std::string::npos || XsiProceduralOf(program) != kXsiNone) {
        const Parameter on(params.GetItem(L"bump_inuse"));
        if (on.IsValid() && bool(on.GetValue())) return shader;
    }
    // Over a procedural texture with its own Bump on, the renderer bumps by that one; the generator adds nothing.
    if (program.find("sib_bumpmap_gen") != std::string::npos) {
        const Parameter input(params.GetItem(L"input"));
        const Shader under = input.IsValid() && input.GetSource().IsValid() ? BumpShader(input.GetSource(), depth + 1) : Shader();
        if (under.IsValid() && XsiProceduralOf(ProgramOf(under)) != kXsiNone) return under;
    }
    if (program.find("sib_zbump") != std::string::npos || program.find("sib_bumpmap_gen") != std::string::npos) {
        const Parameter on(params.GetItem(L"inuse"));
        if (on.IsValid() && bool(on.GetValue())) return shader;
    }
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (!p.GetSource().IsValid()) continue;
        const Shader found = BumpShader(p.GetSource(), depth + 1);
        if (found.IsValid()) return found;
    }
    return Shader();
}

// The shader a port is given, past the converters XSI puts in between.
Shader PastConverters(CRef source) {
    for (int depth = 0; depth < 6 && source.IsValid(); ++depth) {
        const Shader shader = ShaderBehind(source);
        if (!shader.IsValid()) return Shader();
        const std::string program = ProgramOf(shader);
        if (program.find("color_to") == std::string::npos && program.find("to_color") == std::string::npos) return shader;
        const Parameter input(shader.GetParameters().GetItem(L"input"));
        source = SourceOf(input);
    }
    return Shader();
}

// A picture, or a procedural texture, as a bump source. An image's or texture's own Bump and the
// Bumpmap Generator tilt the normal uphill by factor times the height step between two places `step` apart in UV.
// The Bumpmap shader instead raises the surface by `scale` world units for white, so the tilt depends on the object's
// size: its picture holds the slopes per UV, divided by the steepest, and mesh.frag makes them world slopes.
// Procedural textures (and nodes over them) are first drawn over one square of the UVs.
// Where it is wired matters too: a generator's normal in the surface's Bump input is added to the surface's normal
// (bumpSlope -3), and an image wired straight in there adds its colour as well (-4). Straight into the material's Bump
// Map port an image's colour replaces the normal, bump or not (ColourNormalOf).
void BumpOf(const Material& material, MaterialInfo& info, std::set<std::wstring>& notColour, std::string& text) {
    Shader bump;
    CParameterRefArray& ports = material.GetParameters();
    for (LONG i = 0; i < ports.GetCount() && !bump.IsValid(); ++i) {
        const Parameter port(ports[i]);
        const std::string name = port.GetScriptName().GetAsciiString();
        if ((name == "surface" || name == "normal") && port.GetSource().IsValid()) bump = BumpShader(port.GetSource(), 0);
    }
    if (!bump.IsValid()) return;
    const CParameterRefArray& params = bump.GetParameters();
    const bool world = ProgramOf(bump).find("sib_zbump") != std::string::npos;
    const bool generator = ProgramOf(bump).find("sib_bumpmap_gen") != std::string::npos, image = !world && !generator;
    const Parameter input(params.GetItem(world || generator ? L"input" : L"tex"));
    const bool procedural = image && XsiProceduralOf(ProgramOf(bump)) != kXsiNone;
    const CRef heights = procedural ? CRef(bump.GetRef()) : SourceOf(input);
    const bool drawn = procedural || (!image && heights.IsValid() && !PlainPicture(heights));
    // whether a texture with its own Bump is what a bump port is given (rather than, say, the diffuse colour)
    Parameter bumpPorts[2];
    BumpPorts(material, bumpPorts);
    bool straight[2] = {false, false};
    for (int k = 0; k < 2 && image; ++k) {
        const Shader given = PastConverters(SourceOf(bumpPorts[k]));
        straight[k] = given.IsValid() && given.GetFullName() == bump.GetFullName();
    }
    if (straight[0]) return;
    CRef found;
    GraphBuild build;
    XsiGraph graph;
    XsiTiling tiling;
    std::string file;
    if (drawn) {
        graph = GraphOf(heights, 0, build);
        if (!graph) return;
        if (procedural) tiling = TilingFrom(bump);   // the step is in the texture's own coordinates
        file = std::string(bump.GetName().GetAsciiString());
        if (!build.uvName.empty() && info.uvName.empty()) info.uvName = build.uvName;
    } else {
        if (!input.IsValid() || !FindNormalClip(input.GetSource(), true, 0, found)) return;
        ImageClip2 clip(found);
        bool portGiven = straight[1] || !image;
        for (int k = 0; k < 2 && !portGiven; ++k) {   // through other nodes into a bump port
            const CRef source = SourceOf(bumpPorts[k]);
            portGiven = source.IsValid() && BumpShader(source, 0).IsValid();
        }
        if (portGiven) notColour.insert(clip.GetFileName().GetWideString());
        tiling = TilingFrom(world ? ImageShaderOf(input.GetSource(), 0) : bump);
        file = clip.GetFileName().GetAsciiString();
    }
    const std::string source = drawn ? build.made : file;   // what the picture depends on
    auto pixels = [&](std::vector<uint8_t>& rgba, int& w, int& h) {
        if (!drawn) { ImageClip2 clip(found); return TiledPixels(clip, tiling, rgba, w, h); }
        w = h = GraphSide(build);
        XsiBakeGraph(graph, w, h, rgba);
        return true;
    };
    if (world) {
        const Parameter scaleOf(params.GetItem(L"scale"));
        const float scale = scaleOf.IsValid() ? float(double(scaleOf.GetValue())) : 0.0f;
        if (scale == 0.0f) return;
        float steepest = 0.0f;
        const std::wstring key = std::wstring(L"zbump|") + bump.GetFullName().GetWideString();
        const uint32_t id = MadeTexture(key, std::to_string(scale) + " " + Words(tiling) + source, [&](std::vector<uint8_t>& out, int& w, int& h) {
            std::vector<uint8_t> rgba;
            if (!pixels(rgba, w, h)) return false;
            auto height = [&](int x, int y) {
                const uint8_t* t = &rgba[(size_t((y + h) % h) * w + (x + w) % w) * 4];
                return (float(t[0]) + t[1] + t[2]) / (3.0f * 255.0f);
            };
            std::vector<float> slopes(size_t(w) * h * 2);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    float* to = &slopes[(size_t(y) * w + x) * 2];
                    to[0] = (height(x + 1, y) - height(x - 1, y)) * 0.5f * w * scale;
                    to[1] = (height(x, y + 1) - height(x, y - 1)) * 0.5f * h * scale;
                    steepest = (std::max)(steepest, (std::max)(std::fabs(to[0]), std::fabs(to[1])));
                }
            out.assign(size_t(w) * h * 4, 255);
            for (size_t i = 0; i < size_t(w) * h; ++i)
                for (int k = 0; k < 2; ++k) out[i * 4 + k] = uint8_t((slopes[i * 2 + k] / (std::max)(steepest, 1e-6f) + 1.0f) * 127.5f + 0.5f);
            g_slopes[key] = steepest;
            return true;
        });
        const float most = g_slopes[key];
        if (id && most > 0.0f) { info.normalMap = id; info.bumpSlope = most; info.bakedNormals = true; text += "bump from " + file + " scale " + std::to_string(scale); }
        return;
    }
    const Parameter factorOf(params.GetItem(L"factor")), stepOf(params.GetItem(L"step")), alphaOf(params.GetItem(L"alpha"));
    const float factor = (factorOf.IsValid() ? float(double(factorOf.GetValue())) : 0.0f);
    float step[2] = {0.001f, 0.001f};
    const wchar_t* axes[2] = {L"x", L"y"};
    for (int k = 0; k < 2 && stepOf.IsValid(); ++k) {
        const Parameter s = stepOf.GetParameter(axes[k]);
        if (s.IsValid()) step[k] = float(double(s.GetValue()));
    }
    const bool fromAlpha = alphaOf.IsValid() && bool(alphaOf.GetValue());
    if (factor == 0.0f || (step[0] == 0.0f && step[1] == 0.0f)) return;
    char made[200];
    snprintf(made, sizeof made, "%g %g %g %d ", factor, step[0], step[1], fromAlpha ? 1 : 0);
    // (the step is in the picture's own coordinates: over the whole square it is that much of one repeat. A procedural
    // texture's is in the UVs': more repeats bump harder)
    for (int k = 0; k < 2 && !procedural; ++k) step[k] /= (std::max)(std::fabs((tiling.max[k] - tiling.min[k]) * tiling.repeats[k]), 1e-6f);
    info.normalMap = MadeTexture(std::wstring(L"bump|") + bump.GetFullName().GetWideString(), made + Words(tiling) + source, [&](std::vector<uint8_t>& out, int& w, int& h) {
        std::vector<uint8_t> rgba;
        if (!pixels(rgba, w, h)) return false;
        std::vector<float> height(size_t(w) * h);
        for (size_t i = 0; i < height.size(); ++i)
            height[i] = (fromAlpha ? float(rgba[i * 4 + 3]) : (float(rgba[i * 4]) + rgba[i * 4 + 1] + rgba[i * 4 + 2]) / 3.0f) / 255.0f;
        auto at = [&](float x, float y) {   // between texels, the picture repeating
            const float fx = std::floor(x), fy = std::floor(y), ax = x - fx, ay = y - fy;
            const int x0 = ((int(fx) % w) + w) % w, y0 = ((int(fy) % h) + h) % h, x1 = (x0 + 1) % w, y1 = (y0 + 1) % h;
            return (height[size_t(y0) * w + x0] * (1 - ax) + height[size_t(y0) * w + x1] * ax) * (1 - ay)
                 + (height[size_t(y1) * w + x0] * (1 - ax) + height[size_t(y1) * w + x1] * ax) * ay;
        };
        // heights are compared at least a texel apart, the difference brought back to the step's length
        const float apart[2] = {(std::max)(std::fabs(step[0]) * w, 1.0f), (std::max)(std::fabs(step[1]) * h, 1.0f)};
        const float scale[2] = {factor * step[0] * w / apart[0], factor * step[1] * h / apart[1]};
        out.resize(rgba.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float dx = (at(x + apart[0] * 0.5f, float(y)) - at(x - apart[0] * 0.5f, float(y))) * scale[0];
                const float dy = (at(float(x), y + apart[1] * 0.5f) - at(float(x), y - apart[1] * 0.5f)) * scale[1];
                const float length = std::sqrt(dx * dx + dy * dy + 1.0f), m[3] = {dx / length, dy / length, 1.0f / length};
                uint8_t* to = &out[(size_t(y) * w + x) * 4];
                for (int k = 0; k < 3; ++k) to[k] = uint8_t((m[k] + 1.0f) * 127.5f + 0.5f);
                to[3] = 255;
            }
        return true;
    });
    if (!info.normalMap) return;
    info.bakedNormals = true; text += "bump from " + file + " factor " + std::to_string(factor);
    if (generator && SourceOf(bumpPorts[1]).IsValid() && ShaderBehind(SourceOf(bumpPorts[1])).GetFullName() == bump.GetFullName()) info.bumpSlope = -3.0f;
    if (straight[1]) {
        if (drawn) {
            info.normalB = MadeTexture(std::wstring(L"bumpcolour|") + bump.GetFullName().GetWideString(), source, [&](std::vector<uint8_t>& out, int& w, int& h) {
                if (!pixels(out, w, h)) return false;
                UnpackNormals(out);
                return true;
            });
        } else {
            ImageClip2 clip(found);
            std::string colour;
            info.normalB = TiledNormals(clip, bump, colour);
        }
        if (info.normalB) info.bumpSlope = -4.0f;
    }
}

// An image wired straight into a bump port (by itself or through the Color_to_Vector node XSI puts there). Nothing else.
bool ImageInto(const CRef& source, int depth, CRef& found) {
    if (!source.IsValid() || depth > 4) return false;
    if (ImageClip2(source).IsValid()) { found = source; return true; }
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid()) return false;
    const std::string program = ProgramOf(shader);
    const bool image = program.find("txt2d-image") != std::string::npos;
    if (!image && program.find("color_to_vector") == std::string::npos) return false;
    const CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (image && std::string(p.GetScriptName().GetAsciiString()) != "tex") continue;
        if (ImageInto(SourceOf(p), depth + 1, found)) return true;
    }
    return false;
}

// A colour setting of a shader; false: there is none, or something is wired into it.
bool PlainColour(const Shader& shader, const wchar_t* name, float out[3]) {
    const Parameter p(shader.GetParameters().GetItem(name));
    if (!p.IsValid() || p.GetSource().IsValid()) return false;
    const wchar_t* channels[3] = {L"red", L"green", L"blue"};
    for (int k = 0; k < 3; ++k) {
        const Parameter channel = p.GetParameter(channels[k]);
        if (!channel.IsValid()) return false;
        out[k] = float(double(channel.GetValue()));
    }
    return true;
}

// XSI's Reflectivity, as its renderer mixes it: per channel the surface gives (1 - r) of its own light and r of what it
// mirrors, r being `scalerefl` times the value (1 minus it when inverted). The highlight stays. The glossy spread
// (0: a mirror, 1 and above: all blurred away) becomes a roughness by eye: the renderer's own unit is not one.
void ReflectionOf(const Material& material, MaterialInfo& info, std::set<std::wstring>& notColour, std::string& text) {
    const Shader surface = SurfaceShader(material);
    if (!surface.IsValid()) return;
    const CParameterRefArray& inputs = surface.GetParameters();
    const Parameter colour(inputs.GetItem(L"reflectivity")), inUse(inputs.GetItem(L"reflect_inuse"));
    if (!colour.IsValid() || (inUse.IsValid() && !bool(inUse.GetValue()))) return;
    const Parameter scaleOf(inputs.GetItem(L"scalerefl")), invertOf(inputs.GetItem(L"invertrefl")), alphaOf(inputs.GetItem(L"usealpharefl")), glossyOf(inputs.GetItem(L"reflect_glossy"));
    const float scale = scaleOf.IsValid() ? float(double(scaleOf.GetValue())) : 1.0f;
    const bool invert = invertOf.IsValid() && bool(invertOf.GetValue()), fromAlpha = alphaOf.IsValid() && bool(alphaOf.GetValue());
    auto share = [&](float v) { return (std::min)((std::max)(scale * (invert ? 1.0f - v : v), 0.0f), 1.0f); };
    const float roughness = (std::min)((std::max)(glossyOf.IsValid() ? float(double(glossyOf.GetValue())) * 0.85f : 0.0f, 0.0f), 1.0f);
    auto shared = [&](std::vector<uint8_t>& out) {
        for (size_t i = 0; i < out.size(); i += 4) {
            const float alpha = out[i + 3] / 255.0f;
            for (int k = 0; k < 3; ++k) out[i + k] = uint8_t(share(fromAlpha ? alpha : out[i + k] / 255.0f) * 255.0f + 0.5f);
            out[i + 3] = 255;
        }
    };
    std::vector<uint8_t> drawn;
    int drawnWidth = 0, drawnHeight = 0;
    std::string drawnFrom;
    char made[100];
    snprintf(made, sizeof made, "%g %d %d ", scale, invert ? 1 : 0, fromAlpha ? 1 : 0);
    if (colour.GetSource().IsValid() && DrawnSource(colour.GetSource(), drawn, drawnWidth, drawnHeight, drawnFrom)) {
        info.metallicMap = MadeTexture(L"mirror|" + std::to_wstring(material.GetObjectID()), made + drawnFrom, [&](std::vector<uint8_t>& out, int& w, int& h) {
            out = drawn; w = drawnWidth; h = drawnHeight;
            shared(out);
            return true;
        });
        if (!info.metallicMap) return;
        for (int k = 0; k < 3; ++k) info.mirror[k] = 1.0f;
        text += "; reflectivity from textures";
    } else if (colour.GetSource().IsValid()) {
        CRef found;
        if (!FindNormalClip(colour.GetSource(), true, 0, found)) { text += "; reflectivity from a shader that is not a picture: not shown"; return; }
        ImageClip2 clip(found);
        notColour.insert(clip.GetFileName().GetWideString());
        const std::string file = clip.GetFileName().GetAsciiString();
        const XsiTiling tiling = TilingFrom(ImageShaderOf(colour.GetSource(), 0));
        info.metallicMap = MadeTexture(L"mirror|" + std::to_wstring(material.GetObjectID()), made + Words(tiling) + file, [&](std::vector<uint8_t>& out, int& w, int& h) {
            if (!TiledPixels(clip, tiling, out, w, h)) return false;
            shared(out);
            return true;
        });
        if (!info.metallicMap) return;
        for (int k = 0; k < 3; ++k) info.mirror[k] = 1.0f;
        text += "; reflectivity from " + file;
    } else {
        const wchar_t* parts[4] = {L"red", L"green", L"blue", L"alpha"};
        float c[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; ++k) { const Parameter part = colour.GetParameter(parts[k]); if (part.IsValid()) c[k] = float(double(part.GetValue())); }
        for (int k = 0; k < 3; ++k) info.mirror[k] = share(fromAlpha ? c[3] : c[k]);
        if (info.mirror[0] <= 0.0f && info.mirror[1] <= 0.0f && info.mirror[2] <= 0.0f) return;
        text += "; reflective";
    }
    info.mirror[3] = roughness;
}

// A picture in a bump port without a bump or normal map shader: the renderer reads its colour as a direction in the
// world (measured). In the material's Bump Map port it takes the normal's place (bumpSlope -1), in the surface
// shader's bump input it is added to the normal (-2). Whatever picture feeds either port is not painted.
void ColourNormalOf(const Material& material, MaterialInfo& info, std::set<std::wstring>& notColour, std::string& text) {
    Parameter ports[2];
    BumpPorts(material, ports);
    for (int k = 0; k < 2; ++k) {
        const CRef source = SourceOf(ports[k]);
        const Shader texture = PastConverters(source);
        if (texture.IsValid() && XsiProceduralOf(ProgramOf(texture)) != kXsiNone) {
            GraphBuild build;
            if (info.normalMap || info.color[3] <= 0.5f) continue;
            const XsiGraph graph = GraphOf(source, 0, build);
            if (!graph) continue;
            info.normalMap = MadeTexture(std::wstring(L"colournormal|") + texture.GetFullName().GetWideString(), build.made, [&](std::vector<uint8_t>& out, int& w, int& h) {
                w = h = GraphSide(build);
                XsiBakeGraph(graph, w, h, out);
                UnpackNormals(out);
                return true;
            });
            if (!info.normalMap) continue;
            if (!build.uvName.empty() && info.uvName.empty()) info.uvName = build.uvName;
            info.bumpSlope = k == 0 ? -1.0f : -2.0f; info.bakedNormals = true; text += std::string("colour as normal from ") + texture.GetName().GetAsciiString();
            continue;
        }
        CRef found;
        if (!source.IsValid() || !FindNormalClip(source, true, 0, found)) continue;
        ImageClip2 clip(found);
        notColour.insert(clip.GetFileName().GetWideString());
        CRef straight;
        if (info.normalMap || info.color[3] <= 0.5f || !ImageInto(source, 0, straight)) continue;
        std::string file;
        info.normalMap = TiledNormals(clip, ImageShaderOf(source, 0), file);
        if (!info.normalMap) continue;
        info.bumpSlope = k == 0 ? -1.0f : -2.0f; info.bakedNormals = true; text += "colour as normal from " + file;
    }
}

// With anything wired into a bump port, XSI's OpenGL translation of the material comes out black: the shader's own
// colours are used then.
void BumpedColoursOf(const Material& material, MaterialInfo& info) {
    if (info.color[0] > 0.0f || info.color[1] > 0.0f || info.color[2] > 0.0f) return;
    Parameter ports[2];
    BumpPorts(material, ports);
    if (!SourceOf(ports[0]).IsValid() && !SourceOf(ports[1]).IsValid()) return;
    const Shader surface = SurfaceShader(material);
    if (!surface.IsValid()) return;
    if (!PlainColour(surface, L"diffuse", info.color)) PlainColour(surface, L"color", info.color);
    const Parameter shiny(surface.GetParameters().GetItem(L"specular_inuse")), exponent(surface.GetParameters().GetItem(L"shiny"));
    if (shiny.IsValid() && bool(shiny.GetValue()) && PlainColour(surface, L"specular", info.specular) && exponent.IsValid())
        info.shininess = float(double(exponent.GetValue()));
}

// The Transparency of a Phong, Lambert, Blinn or Strauss shader, as its renderer mixes it: the see-through share is
// `scaletrans` times the value (1 minus it when inverted), of its grey or its alpha.
void TransparencyOf(const Material& material, MaterialInfo& info, std::set<std::wstring>& notColour, std::string& text) {
    const Shader surface = SurfaceShader(material);
    if (!surface.IsValid()) return;
    const CParameterRefArray& inputs = surface.GetParameters();
    const Parameter colour(inputs.GetItem(L"transparency")), inUse(inputs.GetItem(L"refract_inuse"));
    if (!colour.IsValid() || (inUse.IsValid() && !bool(inUse.GetValue()))) return;
    const Parameter scaleOf(inputs.GetItem(L"scaletrans")), invertOf(inputs.GetItem(L"inverttrans")), alphaOf(inputs.GetItem(L"usealphatrans"));
    const float scale = scaleOf.IsValid() ? float(double(scaleOf.GetValue())) : 1.0f;
    const bool invert = invertOf.IsValid() && bool(invertOf.GetValue()), fromAlpha = alphaOf.IsValid() && bool(alphaOf.GetValue());
    auto opacity = [&](float v) { return uint8_t((1.0f - (std::min)((std::max)(scale * (invert ? 1.0f - v : v), 0.0f), 1.0f)) * 255.0f + 0.5f); };
    const std::wstring key = L"alpha|" + std::to_wstring(material.GetObjectID());
    char made[100];
    snprintf(made, sizeof made, "%g %d %d ", scale, invert ? 1 : 0, fromAlpha ? 1 : 0);
    int lowest = 255, between = 0, texels = 1;
    if (colour.GetSource().IsValid()) {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        std::string from;
        XsiTiling tiling;
        if (!DrawnSource(colour.GetSource(), rgba, w, h, from)) {
            CRef found;
            if (!FindNormalClip(colour.GetSource(), true, 0, found)) { text += "; transparency from a shader that is not a picture: not shown"; return; }
            ImageClip2 clip(found);
            notColour.insert(clip.GetFileName().GetWideString());
            from = clip.GetFileName().GetAsciiString();
            tiling = TilingFrom(ImageShaderOf(colour.GetSource(), 0));
            if (!TiledPixels(clip, tiling, rgba, w, h)) return;
        }
        texels = w * h;
        for (size_t i = 0; i < rgba.size(); i += 4) {
            const uint8_t a = opacity((fromAlpha ? float(rgba[i + 3]) : (float(rgba[i]) + rgba[i + 1] + rgba[i + 2]) / 3.0f) / 255.0f);
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 255; rgba[i + 3] = a;
            lowest = (std::min)(lowest, int(a));
            if (a >= 16 && a <= 239) ++between;
        }
        if (lowest >= 254) return;
        info.alphaMap = MadeTexture(key, made + Words(tiling) + from, [&](std::vector<uint8_t>& out, int& ow, int& oh) { out = rgba; ow = w; oh = h; return true; });
        text += "; transparency from " + (from.size() > 120 ? std::string("textures") : from);
    } else {
        const wchar_t* parts[4] = {L"red", L"green", L"blue", L"alpha"};
        float c[4] = {0, 0, 0, 0};
        for (int k = 0; k < 4; ++k) { const Parameter part = colour.GetParameter(parts[k]); if (part.IsValid()) c[k] = float(double(part.GetValue())); }
        const uint8_t a = opacity(fromAlpha ? c[3] : (c[0] + c[1] + c[2]) / 3.0f);
        if (a >= 254) return;
        between = 1;
        info.alphaMap = MadeTexture(key, made + std::to_string(int(a)), [&](std::vector<uint8_t>& out, int& w, int& h) { out = {255, 255, 255, a}; w = h = 1; return true; });
        text += "; " + std::to_string(int(100 - a * 100 / 255)) + "% transparent";
    }
    if (!info.alphaMap) return;
    info.alphaMode = between * 50 <= texels ? 1 : 2;   // a picture of holes is cut out (and casts their shadows), anything else blends
    info.alpha = 1.0f; info.alphaGrey = false; info.alphaCutoff = 0.5f;
    const Parameter index(inputs.GetItem(L"index_of_refraction"));
    if (info.alphaMode == 2 && index.IsValid()) info.ior = (std::max)(float(double(index.GetValue())), 1.0f);
}

float Screen(float linear) { return linear <= 0.0031308f ? (std::max)(linear, 0.0f) * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f; }

bool IsProgram(const Shader& shader, const char* part) {
    return shader.IsValid() && std::string(shader.GetProgID().GetAsciiString()).find(part) != std::string::npos;
}

// ---- mix nodes: worked out into one picture (color_mix.h) ----
std::map<std::wstring, std::shared_ptr<const MixPicture>> g_pictures;   // what feeds mix nodes, kept for the next change
struct Baked { uint32_t id = 0; std::string made; };
std::map<std::wstring, Baked> g_baked;   // by the input that a mix feeds
std::map<std::wstring, float> g_paintStrength;   // of painted emission pictures, by what they are kept under
void Untile(float tile[4]) { tile[0] = tile[1] = 1.0f; tile[2] = tile[3] = 0.0f; }

// A node that is worked out here.
bool IsMix(const Shader& shader) {
    for (const char* name : {"CyclesMixRGB", "CyclesMixColor", "CyclesMixFloat", "CyclesBrightContrast", "CyclesInvert", "CyclesColorCurves", "CyclesRGBCurves"})
        if (IsProgram(shader, name)) return true;
    return false;
}

// The curves of a cycColorCurves node (one curve for all three channels) or of a cycRGBCurves node (one each), sampled
// as the Sycles add-on samples them: 256 steps from the earliest first key to the latest last one. Returns a number that
// changes with the curves.
unsigned long long ReadCurves(const Shader& shader, MixNode& node) {
    const bool vector = IsProgram(shader, "CyclesVectorCurves");
    const bool each = vector || IsProgram(shader, "CyclesRGBCurves");
    const wchar_t* names[3] = {vector ? L"xCurve" : each ? L"rCurve" : L"Curve", vector ? L"yCurve" : each ? L"gCurve" : L"Curve", vector ? L"zCurve" : each ? L"bCurve" : L"Curve"};
    FCurve curves[3];
    double first = 0, last = 0;
    for (int c = 0; c < 3; ++c) {
        const Parameter p = shader.GetParameter(names[c]);
        if (!p.IsValid()) return 0;
        const CRef value = p.GetValue();
        curves[c] = FCurve(value);
        if (!curves[c].IsValid() || curves[c].GetNumKeys() < 2) return 0;
        const double begins = CTime(curves[c].GetKeyAtIndex(0).GetTime()).GetTime(), ends = CTime(curves[c].GetKeyAtIndex(curves[c].GetNumKeys() - 1).GetTime()).GetTime();
        first = c ? (std::min)(first, begins) : begins;
        last = c ? (std::max)(last, ends) : ends;
    }
    node.first = float(first); node.last = float(last);
    unsigned long long hash = 1469598103934665603ull;
    for (double end : {first, last}) {
        uint64_t bits;
        std::memcpy(&bits, &end, 8);
        hash = (hash ^ bits) * 1099511628211ull;
    }
    for (int c = 0; c < 3; ++c) {
        if (c && !each) { node.curve[c] = node.curve[0]; continue; }
        node.curve[c].resize(256);
        for (int i = 0; i < 256; ++i) {
            node.curve[c][i] = float(double(curves[c].Eval(CTime(first + (last - first) * i / 255.0))));
            uint32_t bits;
            std::memcpy(&bits, &node.curve[c][i], 4);
            hash = (hash ^ bits) * 1099511628211ull;
        }
    }
    return hash;
}

// Softimage sends no event when a curve is edited: the curves in use are looked at again at every redraw.
std::map<std::wstring, std::pair<Shader, unsigned long long>> g_curves;

bool CurvesChanged() {
    bool changed = false;
    for (auto it = g_curves.begin(); it != g_curves.end();) {
        if (!it->second.first.IsValid()) { it = g_curves.erase(it); continue; }
        MixNode node;
        const unsigned long long now = ReadCurves(it->second.first, node);
        changed = changed || now != it->second.second;
        it->second.second = now;
        ++it;
    }
    return changed;
}

std::shared_ptr<const MixPicture> PictureOf(ImageClip2& clip, std::wstring& key) {
    const std::wstring path = clip.GetFileName().GetWideString();
    key = std::wstring(clip.GetFullName().GetWideString()) + L"|" + path;
    const auto known = g_pictures.find(key);
    if (known != g_pictures.end()) return known->second;
    auto picture = std::make_shared<MixPicture>();
    int w = 0, h = 0;
    std::string note;
    const bool read = ShowsItsFile(clip) && ImageFileSize(path, w, h) && ImageFileRead(path, picture->rgba, picture->width, picture->height);
    if (!read && !ReadImage(clip, picture->rgba, picture->width, picture->height, note)) picture.reset();
    g_pictures[key] = picture;
    return picture;
}

// Softimage's converters (Color to Scalar and the like) are passed through, as the Sycles add-on passes through them:
// the parameter that is really fed, `p` itself or the input of the last converter before it.
Parameter Through(Parameter p, bool* converted = nullptr) {
    for (int i = 0; i < 8 && p.IsValid(); ++i) {
        const Shader shader = SourceShader(p);
        if (!IsProgram(shader, "sib_color_to_scalar.") && !IsProgram(shader, "sib_scalar_to_color.") && !IsProgram(shader, "sib_color_to_vector.") && !IsProgram(shader, "sib_vector_to_color.")) break;
        const Parameter input = shader.GetParameter(L"input");
        if (!input.IsValid()) break;
        p = input;
        if (converted) *converted = true;
    }
    return p;
}

// Whether what feeds a parameter has to be worked out here: a node of the list above, or a converter's own value.
bool NeedsNodes(const Parameter& p) {
    bool converted = false;
    const Parameter fed = Through(p, &converted);
    return IsMix(SourceShader(fed)) || (converted && !SourceOf(fed).IsValid());
}

// What feeds a parameter, as a tree of values, pictures and mixes. `made` collects what the result depends on.
MixInput MixInputOf(const Parameter& wired, int depth, std::string& made, std::string& text) {
    MixInput in;
    if (!wired.IsValid()) return in;
    const Parameter p = Through(wired);
    const CRef source = SourceOf(p);
    if (source.IsValid() && depth < 8) {
        const Shader shader = SourceShader(p);
        if (IsMix(shader)) {
            auto node = std::make_shared<MixNode>();
            const bool numbers = IsProgram(shader, "CyclesMixFloat"), old = IsProgram(shader, "CyclesMixRGB");
            auto input = [&](const wchar_t* name) { return shader.GetParameter(name); };
            auto on = [&](const wchar_t* name, bool without) { const Parameter q = input(name); return q.IsValid() ? bool(q.GetValue()) : without; };
            if (IsProgram(shader, "CyclesBrightContrast") || IsProgram(shader, "CyclesInvert") || IsProgram(shader, "CyclesColorCurves") || IsProgram(shader, "CyclesRGBCurves")) {
                const bool bright = IsProgram(shader, "CyclesBrightContrast"), curves = IsProgram(shader, "CyclesColorCurves") || IsProgram(shader, "CyclesRGBCurves");
                node->kind = bright ? MixKind::BrightContrast : curves ? MixKind::Curves : MixKind::Invert;
                made += "node " + std::to_string(int(node->kind)) + " (";
                if (curves) {
                    node->extrapolate = on(L"extrapolate", false);
                    if (node->extrapolate) made += "on ";
                    const unsigned long long hash = ReadCurves(shader, *node);
                    g_curves[shader.GetFullName().GetWideString()] = {shader, hash};
                    made += "curve " + std::to_string(hash) + " ";
                }
                node->factor = MixInputOf(input(bright ? L"Bright" : L"Fac"), depth + 1, made, text);
                node->a = MixInputOf(input(L"Color"), depth + 1, made, text);
                if (bright) node->b = MixInputOf(input(L"Contrast"), depth + 1, made, text);
                made += ")";
                in.node = node;
                return in;
            }
            if (!numbers) {
                const char* names[] = {"Mix", "Add", "Multiply", "Screen", "Overlay", "Subtract", "Divide", "Difference", "Darken", "Lighten", "Dodge", "Burn", "Hue", "Saturation", "Value", "Color", "Soft Light", "Linear Light", "Exclusion"};
                const Parameter type = input(L"Type");
                const std::string chosen = type.IsValid() ? CString(type.GetValue()).GetAsciiString() : "Mix";
                for (int i = 0; i < 19; ++i) if (chosen == names[i]) node->type = MixType(i);
            }
            // the older cycMixRGB always keeps its factor in range; its clamp switch is for the result
            node->clampFactor = old || on(L"UseClamp", true);
            node->clampResult = old ? on(L"UseClamp", false) : on(L"UseClampResult", false);
            made += "mix " + std::to_string(int(node->type)) + (node->clampFactor ? " f" : "") + (node->clampResult ? " r" : "") + " (";
            node->factor = MixInputOf(input(old ? L"Fac" : L"Factor"), depth + 1, made, text);
            node->a = MixInputOf(input(old ? L"Color1" : L"A"), depth + 1, made, text);
            node->b = MixInputOf(input(old ? L"Color2" : L"B"), depth + 1, made, text);
            made += ")";
            in.node = node;
            return in;
        }
        CRef clipRef;
        if (FindNormalClip(source, true, 0, clipRef)) {
            ImageClip2 clip(clipRef);
            std::wstring key;
            in.picture = PictureOf(clip, key);
            if (in.picture) {
                const Parameter space = IsProgram(shader, "CyclesImageTexture") ? shader.GetParameter(L"ColorSpace") : Parameter();
                in.srgb = !space.IsValid() || CString(space.GetValue()) == L"color";
                const Parameter port(source);
                in.alpha = port.IsValid() && std::wcsstr(port.GetScriptName().GetWideString(), L"Alpha") != nullptr;   // "Alpha" or "outAlpha"
                made += "picture " + std::string(CString(key.c_str()).GetAsciiString()) + (in.srgb ? " s" : "") + (in.alpha ? " a" : "") + ";";
                return in;
            }
        }
        text += std::string("; what feeds ") + p.GetName().GetAsciiString() + " is not read";
    }
    const Parameter red = p.GetParameter(L"red");
    if (red.IsValid()) {
        const wchar_t* parts[3] = {L"red", L"green", L"blue"};
        for (int k = 0; k < 3; ++k) in.value[k] = float(double(p.GetParameter(parts[k]).GetValue()));
    } else in.value[0] = in.value[1] = in.value[2] = float(double(p.GetValue()));
    char numbers[80];
    snprintf(numbers, sizeof numbers, "%.6g %.6g %.6g;", in.value[0], in.value[1], in.value[2]);
    made += numbers;
    return in;
}

// A mix wired to `p`: its picture (`map`), or with no picture feeding it the value it comes to (`value`, linear).
// `colour`: the picture holds screen colours.
void MixOf(const Shader& shader, const Parameter& p, bool colour, uint32_t& map, float value[3], std::string& text) {
    std::string made = colour ? "screen " : "numbers ", notes;
    const MixInput in = MixInputOf(p, 0, made, notes);
    const std::string name = p.GetScriptName().GetAsciiString();
    int w = 0, h = 0;
    if (!MixSize(in, w, h)) {
        MixEvaluate(in, 0.5f, 0.5f, value);
        if (!colour) value[0] = value[1] = value[2] = MixNumber(value);
        text += "; " + name + " from colour nodes" + notes;
        return;
    }
    Baked& baked = g_baked[std::wstring(shader.GetFullName().GetWideString()) + L"." + p.GetScriptName().GetWideString()];
    if (!baked.id || baked.made != made) {
        std::vector<uint8_t> rgba;
        MixBake(in, colour, w, h, rgba);
        const uint32_t id = baked.id ? baked.id : g_nextTexture;
        std::string err;
        if (!InteropSetTexture(id, rgba.data(), w, h, err)) { text += "; mix not made: " + err; return; }
        if (!baked.id) ++g_nextTexture;
        baked.id = id; baked.made = made;
    }
    map = baked.id;
    text += "; " + name + " from colour nodes " + std::to_string(w) + "x" + std::to_string(h) + notes;
}

char SplitOutput(const CRef& source);

// ---- layers: pictures tiled by Mapping nodes, and two of them blended through a mask ----
bool Untiled(const float tile[4]) { return tile[0] == 1.0f && tile[1] == 1.0f && tile[2] == 0.0f && tile[3] == 0.0f; }

// The node that holds the first picture behind a connection (coordinates are not followed into).
bool ImageNodeOf(const CRef& source, int depth, Shader& node, CRef& clip) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 8) return false;
    CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        const CRef from = p.GetSource();
        if (!from.IsValid() || std::string(p.GetScriptName().GetAsciiString()) == "Vector") continue;
        if (ImageClip2(from).IsValid()) { node = shader; clip = from; return true; }
        if (ImageNodeOf(from, depth + 1, node, clip)) return true;
    }
    return false;
}

// How an image texture lies on the UVs: its Vector from a Mapping node. What cannot be followed is said.
void TilingOf(const Shader& node, float tile[4], std::string& text) {
    tile[0] = tile[1] = 1.0f; tile[2] = tile[3] = 0.0f;
    if (!IsProgram(node, "CyclesImageTexture")) return;
    auto isUv = [](const Parameter& p) {
        const Shader from = SourceShader(p);
        if (!from.IsValid() || IsProgram(from, "CyclesUVMap")) return true;
        const Parameter port(SourceOf(p));
        return IsProgram(from, "CyclesTextureCoordinate") && port.IsValid() && std::wcsstr(port.GetScriptName().GetWideString(), L"UV") != nullptr;
    };
    const Parameter vector = Through(node.GetParameter(L"Vector"));
    const Shader mapping = SourceShader(vector);
    if (!IsProgram(mapping, "CyclesMapping")) {
        if (!isUv(vector)) Warn(text, "a picture's coordinates are not UVs: shown on the UVs");
        return;
    }
    auto number = [&](const wchar_t* name, float without) { const Parameter q = mapping.GetParameter(name); return q.IsValid() ? float(double(q.GetValue())) : without; };
    const Parameter type = mapping.GetParameter(L"Type");
    std::string kind = type.IsValid() ? CString(type.GetValue()).GetAsciiString() : "Point";
    for (char& c : kind) c = char(tolower(static_cast<unsigned char>(c)));
    const float sx = number(L"ScaleX", 1), sy = number(L"ScaleY", 1), tx = number(L"TranslationX", 0), ty = number(L"TranslationY", 0);
    if (number(L"RotationX", 0) != 0 || number(L"RotationY", 0) != 0 || number(L"RotationZ", 0) != 0) Warn(text, "a Mapping's rotation is not followed");
    if (!isUv(Through(mapping.GetParameter(L"Vector")))) Warn(text, "a Mapping's coordinates are not UVs: shown on the UVs");
    if (kind == "texture") {   // the inverse mapping
        tile[0] = sx != 0 ? 1.0f / sx : 0.0f; tile[1] = sy != 0 ? 1.0f / sy : 0.0f;
        tile[2] = -tx * tile[0]; tile[3] = -ty * tile[1];
    } else { tile[0] = sx; tile[1] = sy; tile[2] = tx; tile[3] = ty; }
}

// A Mix node that blends two layers: of the Mix type, with a picture as its factor or tiled pictures on its sides.
struct Layering { Shader shader; Parameter factor, a, b; };

bool LayeringOf(const Parameter& wired, Layering& m) {
    if (!wired.IsValid()) return false;
    m.shader = SourceShader(Through(wired));
    const bool old = IsProgram(m.shader, "CyclesMixRGB"), numbers = IsProgram(m.shader, "CyclesMixFloat");
    if (!old && !numbers && !IsProgram(m.shader, "CyclesMixColor")) return false;
    if (!numbers) {
        const Parameter type = m.shader.GetParameter(L"Type");
        if (type.IsValid() && CString(type.GetValue()) != L"Mix" && !CString(type.GetValue()).IsEmpty()) return false;
    }
    m.factor = m.shader.GetParameter(old ? L"Fac" : L"Factor");
    m.a = m.shader.GetParameter(old ? L"Color1" : L"A");
    m.b = m.shader.GetParameter(old ? L"Color2" : L"B");
    CRef clip;
    const CRef factor = SourceOf(Through(m.factor));
    if (factor.IsValid() && FindNormalClip(factor, true, 0, clip)) return true;
    for (int k = 0; k < 2; ++k) {
        Shader node;
        float tile[4];
        std::string unused;
        const CRef from = SourceOf(Through(k ? m.b : m.a));
        if (!from.IsValid() || !ImageNodeOf(from, 0, node, clip)) continue;
        TilingOf(node, tile, unused);
        if (!Untiled(tile)) return true;
    }
    return false;
}

// One input of a Mix: a picture taken as it is, or colour nodes and plain values to be worked out.
struct LayerSide {
    bool pictured = false, direct = false;   // a picture is behind it; and wired straight in
    CRef clip;
    float tile[4] = {1, 1, 0, 0};
};

LayerSide LayerSideOf(const Parameter& p, std::string& text) {
    LayerSide side;
    const Parameter fed = Through(p);
    const CRef source = SourceOf(fed);
    Shader node;
    if (!source.IsValid() || !ImageNodeOf(source, 0, node, side.clip)) return side;
    side.pictured = true;
    TilingOf(node, side.tile, text);
    const Parameter port(source);
    const bool alpha = port.IsValid() && std::wcsstr(port.GetScriptName().GetWideString(), L"Alpha") != nullptr;
    side.direct = !alpha && !IsMix(SourceShader(fed));
    if (side.direct && SplitOutput(source) && SplitOutput(source) != 'A') Warn(text, "a channel split from a layer's picture is read as the picture");
    return side;
}

enum class LayerKind { Colour, Normal, Number };

// The texture for one side of a layering. `numbers`: its value is wanted as Cycles sees it (the mask).
uint32_t LayerTexture(const Shader& shader, const Parameter& p, LayerKind kind, bool numbers, LayerSide& side, std::string& made, std::string& text) {
    side = LayerSideOf(p, text);
    if (side.direct && !numbers) {
        ImageClip2 clip(side.clip);
        std::string loaded;
        const uint32_t id = LoadClip(clip, kind == LayerKind::Normal, loaded);
        text += "; " + std::string(p.GetScriptName().GetAsciiString()) + " " + loaded;
        made = "picture " + std::to_string(id);
        return id;
    }
    std::string notes;
    made = kind == LayerKind::Colour ? "screen " : kind == LayerKind::Normal ? "normal " : "numbers ";
    const MixInput in = MixInputOf(p, 0, made, notes);
    int w = 1, h = 1;
    const bool sized = MixSize(in, w, h);
    if (!sized) w = h = 1;
    Baked& baked = g_baked[std::wstring(shader.GetFullName().GetWideString()) + L"." + p.GetScriptName().GetWideString() + L"|layer"];
    if (baked.id && baked.made == made) return baked.id;
    std::vector<uint8_t> rgba;
    if (kind == LayerKind::Normal) {   // three numbers: only a plain value can stand in for a picture
        if (sized) { Warn(text, "a normal layer behind colour nodes is not read"); }
        rgba = {128, 128, 255, 255};
        if (!sized && (in.value[0] != 0 || in.value[1] != 0 || in.value[2] != 0))
            for (int k = 0; k < 3; ++k) rgba[k] = uint8_t((std::min)((std::max)(in.value[k], 0.0f), 1.0f) * 255.0f + 0.5f);
        w = h = 1;
    } else MixBake(in, kind == LayerKind::Colour, w, h, rgba);
    const uint32_t id = baked.id ? baked.id : g_nextTexture;
    std::string err;
    if (!InteropSetTexture(id, rgba.data(), w, h, err)) { Warn(text, "layer not made: " + err); return 0; }
    if (!baked.id) ++g_nextTexture;
    baked.id = id; baked.made = made;
    return id;
}

// The same for the heights, which stay with the processor.
std::shared_ptr<const HeightMap> LayerHeight(const Parameter& p, bool numbers, float tile[4], std::string& text) {
    const LayerSide side = LayerSideOf(p, text);
    std::memcpy(tile, side.tile, sizeof side.tile);
    if (side.direct && !numbers) { ImageClip2 clip(side.clip); return LoadHeight(clip, text); }
    std::string made, notes;
    const MixInput in = MixInputOf(p, 0, made, notes);
    const std::wstring key = L"made|" + std::wstring(CString(made.c_str()).GetWideString());
    const auto known = g_heights.find(key);
    if (known != g_heights.end()) return known->second;
    int w = 1, h = 1;
    if (!MixSize(in, w, h)) w = h = 1;
    std::vector<uint8_t> rgba;
    MixBake(in, false, w, h, rgba);
    auto map = std::make_shared<HeightMap>();
    map->Make(rgba.data(), w, h);
    while (map->levels.size() > 1 && (std::max)(map->levels[0].width, map->levels[0].height) > 2048) map->levels.erase(map->levels.begin());
    g_heights[key] = map;
    return map;
}

// What a material's inputs have told about its tiling and its mask so far.
struct LayersRead { bool tiled = false, tiledB = false, masked = false; std::string mask; };

void TakeTiling(float into[4], bool& taken, const float found[4], const std::string& what, std::string& text) {
    if (!taken) { std::memcpy(into, found, 4 * sizeof(float)); taken = true; }
    else if (!std::equal(into, into + 4, found)) Warn(text, what + " is tiled unlike the material's other pictures: shown with their tiling");
}

// A layered input of a Cycles shader: the pictures of both layers and the material's mask.
void LayerOf(const Layering& m, LayerKind kind, const std::string& name, MaterialInfo& info, LayersRead& read, uint32_t& below, uint32_t& above, std::string& text) {
    LayerSide a, b, mask;
    std::string madeA, madeB, madeMask;
    const uint32_t first = LayerTexture(m.shader, m.a, kind, false, a, madeA, text), second = LayerTexture(m.shader, m.b, kind, false, b, madeB, text);
    // the mask is worked out as numbers, so that a screen-colour picture, an alpha or colour nodes count as in Cycles
    const uint32_t between = LayerTexture(m.shader, m.factor, LayerKind::Number, true, mask, madeMask, text);
    if (!first || !second || !between) { Warn(text, name + " layers not read"); below = first; above = 0; return; }
    below = first; above = second;
    if (a.pictured) TakeTiling(info.tile, read.tiled, a.tile, name, text);
    if (b.pictured) TakeTiling(info.tileB, read.tiledB, b.tile, name + " (upper layer)", text);
    if (!read.masked) {
        info.mask = between;
        read.masked = true; read.mask = madeMask;
        std::memcpy(info.tileMask, mask.tile, sizeof mask.tile);
    } else if (read.mask != madeMask || !std::equal(info.tileMask, info.tileMask + 4, mask.tile)) Warn(text, name + " has a mask of its own: shown with the first");
    text += "; " + name + " from two layers";
}

// The Color input of the normal map node on the way from a Normal input.
Parameter NormalColorOf(const CRef& source, int depth) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 8) return Parameter();
    if (ProgramOf(shader).find("normalmap") != std::string::npos) return shader.GetParameter(L"Color");
    CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const CRef from = Parameter(params[i]).GetSource();
        if (!from.IsValid()) continue;
        const Parameter found = NormalColorOf(from, depth + 1);
        if (found.IsValid()) return found;
    }
    return Parameter();
}

// A Cycles Displacement node on the material's Normal (bump map) port, which is where Sycles reads displacement from.
void DisplacementOf(const Material& material, MaterialInfo& info, std::string& text) {
    CRef source;
    CParameterRefArray& params = material.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter p(params[i]);
        if (std::string(p.GetScriptName().GetAsciiString()) == "normal") { source = p.GetSource(); break; }
    }
    Shader shader = ShaderBehind(source);
    const auto displaces = [](const Shader& s) { const std::string p = ProgramOf(s); return p.find("cyclesdisplacement") != std::string::npos || p.find("cyclesvectordisplacement") != std::string::npos; };
    for (int pass = 0; pass < 3 && shader.IsValid() && !displaces(shader); ++pass) {   // past a type converter
        CRef next;
        CParameterRefArray& own = shader.GetParameters();
        for (LONG i = 0; i < own.GetCount() && !next.IsValid(); ++i) next = Parameter(own[i]).GetSource();
        shader = ProgramOf(shader).find("converter") != std::string::npos || ProgramOf(shader).find("_to_") != std::string::npos ? ShaderBehind(next) : Shader();
    }
    if (!shader.IsValid() || !displaces(shader)) return;
    Displacement d;
    d.scale = 1.0f;
    CParameterRefArray& inputs = shader.GetParameters();
    if (ProgramOf(shader).find("cyclesvectordisplacement") != std::string::npos) {   // colours: where the point moves, not how far along the normal
        d.vector = true;
        for (LONG i = 0; i < inputs.GetCount(); ++i) {
            const Parameter p(inputs[i]);
            const std::string name = p.GetScriptName().GetAsciiString();
            if (name == "Midlevel") d.midlevel = float(double(p.GetValue()));
            else if (name == "Scale") d.scale = float(double(p.GetValue()));
            else if (name == "Space") { const CString space = CString(p.GetValue()); d.space = space == L"tangent" ? 1 : space == L"world" ? 2 : 0; }
            else if (name == "Vector") {
                CRef clipRef;
                if (!p.GetSource().IsValid() || !FindNormalClip(p.GetSource(), true, 0, clipRef)) { Warn(text, "vector displacement: its Vector is not wired to an image that can be read"); return; }
                ImageClip2 clip(clipRef);
                const Shader image = ShaderBehind(p.GetSource());
                bool srgb = false;
                if (image.IsValid() && IsProgram(image, "CyclesImageTexture")) {
                    const Parameter space = image.GetParameter(L"ColorSpace");
                    srgb = !space.IsValid() || CString(space.GetValue()) == L"color";
                }
                d.map = LoadColours(clip, srgb, text);
                if (!d.map) return;
                if (image.IsValid()) { float tile[4]; TilingOf(image, tile, text); std::memcpy(d.tile, tile, sizeof tile); }
            }
        }
        d.on = true;
        info.displacement = d;
        info.displaceCycles = true;
        text += "; vector displacement " + std::to_string(d.scale) + (d.space == 1 ? " in tangent space" : d.space == 2 ? " in world space" : " in object space");
        return;
    }
    for (LONG i = 0; i < inputs.GetCount(); ++i) {
        const Parameter p(inputs[i]);
        const std::string name = p.GetScriptName().GetAsciiString();
        if (name == "Midlevel") d.midlevel = float(double(p.GetValue()));
        else if (name == "Scale") d.scale = float(double(p.GetValue()));
        else if (name == "Space") info.displaceWorld = CString(p.GetValue()) == L"world";
        else if (name == "Height") {
            if (!p.GetSource().IsValid()) { d.height = float(double(p.GetValue())); continue; }
            CRef clipRef;
            Layering m;
            if (LayeringOf(p, m)) {
                d.map = LayerHeight(m.a, false, d.tile, text);
                d.mapB = LayerHeight(m.b, false, d.tileB, text);
                d.mask = LayerHeight(m.factor, true, d.tileMask, text);
                if (!d.Blended()) d.map.reset();
            } else if (NeedsNodes(p) && FindNormalClip(p.GetSource(), true, 0, clipRef)) {
                d.map = LayerHeight(p, true, d.tile, text);   // colour nodes: all worked out into one picture
            } else if (FindNormalClip(p.GetSource(), true, 0, clipRef)) {
                d.map = LayerHeight(p, false, d.tile, text);
            }
            if (!d.map) { Warn(text, "displacement height is wired to something without a readable image"); return; }
        }
    }
    d.on = true;
    info.displacement = d;
    info.displaceCycles = true;
    text += "; displacement " + std::to_string(d.scale) + (d.Blended() ? " by two layers" : d.map ? " by an image" : " by a number");
}

// The inputs of a Vulkan PBR node: an image wired to an input replaces its value.
void PbrOf(const Material& material, const Shader& shader, MaterialInfo& info, std::string& text) {
    info.pbr = true;
    info.color[0] = info.color[1] = info.color[2] = 0.8f;
    CParameterRefArray& inputs = shader.GetParameters();
    float depth = 0.03f, midlevel = 0.5f;
    bool displaced = false;
    CRef heightSource;
    // glTF 2.0 and its KHR_materials_ior / specular / transmission / emissive_strength
    float ior = 1.5f, specular = 1.0f, specularTint[3] = {1, 1, 1}, strength = 1.0f, emitted[3] = {0, 0, 0};
    uint32_t packedMap = 0;
    float albedoTint[3] = {1, 1, 1};
    bool hasTint = false;
    for (LONG i = 0; i < inputs.GetCount(); ++i) {
        const Parameter p(inputs[i]);
        const std::string name = p.GetScriptName().GetAsciiString();
        if (name == "out") continue;
        auto number = [&]() { return float(double(p.GetValue())); };
        auto colour = [&](float out[3]) {
            const wchar_t* parts[3] = {L"red", L"green", L"blue"};
            for (int k = 0; k < 3; ++k) { const Parameter c = p.GetParameter(parts[k]); if (c.IsValid()) out[k] = float(double(c.GetValue())); }
        };
        if (name == "alpha_mode") { info.alphaMode = (std::min)((std::max)(int(std::lround(number())), 0), 2); continue; }
        if (name == "opacity") { info.alpha = (std::min)((std::max)(number(), 0.0f), 1.0f); continue; }
        if (name == "alpha_cutoff") { info.alphaCutoff = number(); continue; }
        if (name == "ior") { ior = number(); continue; }
        if (name == "specular") { specular = number(); continue; }
        if (name == "specular_color") {   // Softimage leaves a new colour at black, not at its default of white: black means no tint
            colour(specularTint);
            if (specularTint[0] + specularTint[1] + specularTint[2] <= 0.0f) specularTint[0] = specularTint[1] = specularTint[2] = 1.0f;
            continue;
        }
        if (name == "transmission") { info.transmission = number(); continue; }
        if (name == "emissive_strength") { strength = number(); continue; }
        if (name == "ao_strength") { info.aoStrength = (std::min)((std::max)(number(), 0.0f), 1.0f); continue; }
        if (name == "normal_scale") { info.normalScale = number(); continue; }
        if (name == "displacement_mode") { displaced = number() >= 0.5f; continue; }
        if (name == "height_midlevel") { midlevel = number(); continue; }
        if (name == "albedo_tint") { colour(albedoTint); hasTint = albedoTint[0] + albedoTint[1] + albedoTint[2] > 0.0f; continue; }
        if (name == "coat") { info.coat = (std::min)((std::max)(number(), 0.0f), 1.0f); continue; }
        if (name == "coat_roughness") { info.coatRoughness = number(); continue; }
        if (name == "coat_ior") { info.coatIor = (std::max)(number(), 1.0f); continue; }
        if (name == "coat_tint") {   // a new colour input is black: no tint
            colour(info.coatTint);
            if (info.coatTint[0] + info.coatTint[1] + info.coatTint[2] <= 0.0f) info.coatTint[0] = info.coatTint[1] = info.coatTint[2] = 1.0f;
            for (float& c : info.coatTint) { c = (std::min)((std::max)(c, 0.0f), 1.0f); c = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
            continue;
        }
        if (name == "sheen") { info.sheen = (std::min)((std::max)(number(), 0.0f), 1.0f); continue; }
        if (name == "sheen_roughness") { info.sheenRoughness = number(); continue; }
        if (name == "sheen_color") {   // shown as a screen colour: the light it adds is linear
            colour(info.sheenTint);
            for (float& c : info.sheenTint) { c = (std::min)((std::max)(c, 0.0f), 1.0f); c = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
            continue;
        }
        if (name == "anisotropy") { info.anisotropy = (std::min)((std::max)(number(), 0.0f), 1.0f); continue; }
        if (name == "anisotropy_rotation") { info.anisotropyRotation = number(); continue; }
        uint32_t map = 0;
        CRef clipRef;
        float mixed[3] = {0, 0, 0};
        const bool mix = name != "normal_map" && name != "orm_map" && p.GetSource().IsValid() && NeedsNodes(p);
        if (mix) MixOf(shader, p, name == "albedo" || name == "emissive", map, mixed, text);
        else if (p.GetSource().IsValid()) {
            std::string loaded;
            if (FindNormalClip(p.GetSource(), true, 0, clipRef)) { ImageClip2 clip(clipRef); map = LoadClip(clip, name == "normal_map", loaded); }
            text += "; " + name + (map ? " " + loaded : " is wired to something without a readable image" + (loaded.empty() ? std::string() : " (" + loaded + ")"));
        }
        if (name == "albedo" && mix && !map) {
            for (int k = 0; k < 3; ++k) info.color[k] = Screen(mixed[k]);
        } else if (name == "albedo") {
            info.texture = map;
            const wchar_t* parts[3] = {L"red", L"green", L"blue"};
            for (int k = 0; k < 3; ++k) {
                const Parameter c = p.GetParameter(parts[k]);
                if (map) info.color[k] = 1.0f;
                else if (c.IsValid()) info.color[k] = float(double(c.GetValue()));
            }
        } else if (name == "roughness") { info.roughnessMap = map; info.roughness = map ? 1.0f : mix ? mixed[0] : float(double(p.GetValue())); }
        else if (name == "metallic") { info.metallicMap = map; info.metallic = map ? 1.0f : mix ? mixed[0] : float(double(p.GetValue())); }
        else if (name == "normal_map") info.normalMap = map;
        else if (name == "flip_green") info.flipGreen = bool(p.GetValue());
        else if (name == "ao_map") info.aoMap = map;
        else if (name == "height_map") { info.heightMap = map; heightSource = p.GetSource(); }
        else if (name == "height_depth") depth = float(double(p.GetValue()));
        else if (name == "orm_map") packedMap = map;
        else if (name == "emissive") {
            info.emissiveMap = map;
            if (mix && !map) std::memcpy(emitted, mixed, sizeof emitted); else if (!map) colour(emitted);
        }
    }
    if (info.texture && hasTint) for (int k = 0; k < 3; ++k) info.color[k] = (std::min)((std::max)(albedoTint[k], 0.0f), 1.0f);   // a picture times the factor
    // the node's colours are what is seen on screen; the light given off is linear
    auto linear = [](float c) { c = (std::min)((std::max)(c, 0.0f), 1.0f); return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
    for (int k = 0; k < 3; ++k) {
        info.emission[k] = (info.emissiveMap ? 1.0f : linear(emitted[k])) * strength;
        info.specularShade[k] = 1.0f - (std::min)((std::max)(specularTint[k], 0.0f), 1.0f);
    }
    // a packed map (occlusion red, roughness green, metallic blue) fills what has no map of its own; its factors are then 1
    if (packedMap) {
        if (!info.aoMap) info.aoMap = packedMap;
        if (!info.roughnessMap) { info.roughnessMap = packedMap; info.roughness = 1.0f; info.packedMaps |= 2; }
        if (!info.metallicMap) { info.metallicMap = packedMap; info.metallic = 1.0f; info.packedMaps |= 4; }
    }
    info.ior = (std::max)(ior, 1.0f);
    {   // how much a dielectric reflects follows its index of refraction and the specular factor (KHR_materials_specular)
        const float at = (info.ior - 1.0f) / (info.ior + 1.0f);
        info.specularBias = at * at * (std::min)((std::max)(specular, 0.0f), 1.0f) / 0.04f - 1.0f;
    }
    info.heightScale = info.heightMap ? (std::max)(depth, 0.0f) : 0.0f;
    if (displaced && heightSource.IsValid()) {   // true displacement takes the place of the parallax
        CRef clipRef;
        if (FindNormalClip(heightSource, true, 0, clipRef)) {
            ImageClip2 clip(clipRef);
            info.displacement.map = LoadHeight(clip, text);
        }
        if (info.displacement.map) {
            info.displacement.on = true;
            info.displacement.midlevel = midlevel;
            info.displacement.scale = (std::max)(depth, 0.0f);
            info.displaceCycles = info.displaceWorld = false;
            info.heightScale = 0.0f;
        }
    }
    if (!info.normalMap) info.normalMap = NormalMapOf(material, text);   // a normal map node on the material's own port
}

// The Sycles add-on's Cycles shaders, so that one material renders in Cycles and shows here: the Principled BSDF (the
// settings of Sycles 2.1 and those renamed since 2.2), and a Subsurface Scattering, Glass or Refraction shader on its
// own. Cycles colours are linear.
// The output of a Separate Color node that a connection comes from: 'A' (red), 'B' (green), 'C' (blue); 0 when it comes from another kind of node.
char SplitOutput(const CRef& source) {
    const Parameter out(source);
    if (!out.IsValid()) return 0;
    const Shader owner(SIObject(source).GetParent());
    if (!owner.IsValid()) return 0;
    std::string program = owner.GetProgID().GetAsciiString();
    std::transform(program.begin(), program.end(), program.begin(), [](char c) { return char(tolower(static_cast<unsigned char>(c))); });
    if (program.find("separatecolor") == std::string::npos && program.find("separatergb") == std::string::npos) return 0;
    const std::string name = out.GetScriptName().GetAsciiString();
    return name.empty() ? char(0) : name.back();
}

// A packed picture split by a node: 2 for its green, 3 for its blue, 0 for anything else (which is painted).
int PackedChannel(const CRef& source) {
    const char last = SplitOutput(source);
    if (!last) return 0;
    const Shader owner(SIObject(source).GetParent());
    const bool old = std::string(owner.GetProgID().GetAsciiString()).find("SeparateRGB") != std::string::npos;
    const Parameter model = owner.GetParameter(L"mode");
    if (!old && model.IsValid() && !CString(model.GetValue()).IsEmpty() && CString(model.GetValue()) != L"rgb") return 0;
    const Parameter colour = owner.GetParameter(old ? L"Image" : L"Color");
    if (!colour.IsValid()) return 0;
    const CRef from = colour.GetSource();
    if (!from.IsValid()) return 0;
    const Shader picture(SIObject(from).GetParent());
    const Shader behind = picture.IsValid() ? picture : Shader(from);
    if (!behind.IsValid() || std::string(behind.GetProgID().GetAsciiString()).find("CyclesImageTexture") == std::string::npos) return 0;
    if (old) return last == 'G' ? 2 : last == 'B' ? 3 : 0;
    return last == 'B' ? 2 : last == 'C' ? 3 : 0;
}

enum CyclesKind { CyclesNone, CyclesPrincipled, CyclesSubsurface, CyclesGlass, CyclesRefraction };
const char* const kCyclesNames[] = {"", "Principled", "Subsurface", "Glass", "Refraction"};

CyclesKind CyclesKindOf(const std::string& program) {
    const char* parts[] = {"CyclesPrincipledBSDF", "CyclesSubsurfaceScattering", "CyclesGlassBSDF", "CyclesRefractionBSDF"};
    for (int i = 0; i < 4; ++i) if (program.find(parts[i]) != std::string::npos) return CyclesKind(i + 1);
    return CyclesNone;
}

bool NeedsPaint(const CRef& source, int depth);
void PaintInputs(const Shader& shader, const std::vector<std::pair<int, Parameter>>& inputs, MaterialInfo& info, std::string& text);
struct VolumeReader;
bool NormalReader(VolumeReader& reader, const Parameter& normal, volgraph::Input& out);
bool ClosureOf(const Shader& surface, MaterialInfo& info, std::string& text);

bool BumpHeights(const Parameter& normal, std::vector<std::pair<int, Parameter>>& painted);
struct VolumeReader;
volgraph::Input BumpReader(VolumeReader& reader, const Parameter& normal, int depth);
Shader BumpNodeOn(const Parameter& normal);
Shader NormalNodeOn(const Parameter& normal);

void CyclesOf(const Shader& shader, CyclesKind kind, MaterialInfo& info, std::string& text) {
    const bool principled = kind == CyclesPrincipled, glass = kind == CyclesGlass || kind == CyclesRefraction;
    info.pbr = true;
    info.color[0] = info.color[1] = info.color[2] = 0.8f;
    if (kind == CyclesSubsurface) { info.roughness = 1.0f; info.specularBias = -1.0f; info.subsurface = 1.0f; }
    if (glass) { info.transmission = 1.0f; info.roughness = 0.0f; }
    float base[3] = {0.8f, 0.8f, 0.8f}, radius[3] = {principled ? 1.0f : 0.1f, principled ? 0.2f : 0.1f, 0.1f}, emitted[3] = {0, 0, 0}, tint[3] = {1, 1, 1};
    float strength = 1.0f, scale = 1.0f, level = 0.5f;
    std::vector<std::pair<int, Parameter>> painted;
    CParameterRefArray& inputs = shader.GetParameters();
    LayersRead layers;
    for (LONG i = 0; i < inputs.GetCount(); ++i) {
        const Parameter p(inputs[i]);
        const std::string name = p.GetScriptName().GetAsciiString();
        const bool wired = p.GetSource().IsValid() && name != "out";
        const bool normal = name == "Normal";
        const bool tinted = name == "BaseColor" || (!principled && name == "Color");
        const int slot = tinted ? PaintColour : name == "Roughness" && kind != CyclesSubsurface ? PaintRoughness : name == "Metallic" ? PaintMetallic : name == "Alpha" ? PaintAlpha
                       : name == "Emission" || name == "EmissionColor" ? PaintEmission : -1;
        const int packed = wired && (slot == PaintRoughness || slot == PaintMetallic) ? PackedChannel(p.GetSource()) : 0;
        if (wired && slot >= 0 && packed != (slot == PaintRoughness ? 2 : 3) && NeedsPaint(p.GetSource(), 0)) {
            painted.push_back({slot, p});
            if (slot == PaintColour) base[0] = base[1] = base[2] = 1.0f;
            continue;
        }
        if (wired && normal && NormalNodeOn(p).IsValid()) { painted.push_back({PaintNormal, p}); continue; }   // Bevel, Set Normal: painted as a direction
        const bool bumped = wired && normal && BumpHeights(p, painted);   // (a normal map under the Bump node is still read below)
        uint32_t map = 0;
        float mixed[3] = {0, 0, 0};
        // two layers blended by a mask are drawn as such; other colour nodes are worked out into one picture
        Layering m;
        const Parameter blend = normal && wired ? NormalColorOf(p.GetSource(), 0) : p;
        const bool layered = wired && (tinted || normal || (name == "Roughness" && kind != CyclesSubsurface)) && LayeringOf(blend, m);
        const bool glows = name == "EmissionColor", seeThrough = name == "Alpha";
        const bool mix = !layered && wired && (tinted || name == "Roughness" || name == "Metallic" || glows || seeThrough) && NeedsNodes(p);
        if (layered) LayerOf(m, tinted ? LayerKind::Colour : normal ? LayerKind::Normal : LayerKind::Number, name, info, layers, map,
                             tinted ? info.textureB : normal ? info.normalB : info.roughnessB, text);
        else if (mix) MixOf(shader, p, tinted || glows, map, mixed, text);
        else if (wired && (tinted || name == "Roughness" || name == "Metallic" || normal || name == "EmissionColor")) {
            CRef clipRef;
            std::string loaded;
            // for the normal input only an image behind a normal map node counts (a bump node's height map does not)
            if (FindNormalClip(p.GetSource(), !normal, 0, clipRef)) { ImageClip2 clip(clipRef); map = LoadClip(clip, normal, loaded); }
            if (map) text += "; " + name + " " + loaded;
            if (!map && !bumped) Warn(text, name + " is wired to something without a readable image");
        } else if (wired && name == "Alpha") {   // a picture: its alpha channel (the Alpha output) or its grey (the Color output) makes the surface transparent
            CRef clipRef;
            std::string loaded;
            const Parameter from(p.GetSource());
            const std::string output = from.IsValid() ? from.GetScriptName().GetAsciiString() : "";
            if (FindNormalClip(p.GetSource(), true, 0, clipRef)) { ImageClip2 clip(clipRef); info.alphaMap = LoadClip(clip, false, loaded); }
            if (info.alphaMap) {
                info.alphaGrey = output.find("lpha") == std::string::npos;   // outAlpha, else outColor
                info.alphaMode = 2;
                text += "; Alpha " + loaded + (info.alphaGrey ? " (grey of " + output + ")" : " (alpha channel)");
            } else text += "; Alpha is wired to something without a readable image" + (loaded.empty() ? std::string() : " (" + loaded + ")");
        } else if (wired) text += "; the shader wired to " + name + " is not read";
        if (!layered && map) {   // the picture lies on the UVs as its Mapping says
            Shader node;
            CRef clipRef;
            if (ImageNodeOf(p.GetSource(), 0, node, clipRef)) {
                float tile[4];
                TilingOf(node, tile, text);
                if (!seeThrough || !Untiled(tile)) TakeTiling(info.tile, layers.tiled, tile, name, text);   // (a plain mask leaves the other pictures their tiling)
            }
        }
        auto colour = [&](float out[3]) {
            const wchar_t* parts[3] = {L"red", L"green", L"blue"};
            for (int k = 0; k < 3; ++k) { const Parameter c = p.GetParameter(parts[k]); if (c.IsValid()) out[k] = float(double(c.GetValue())); }
        };
        auto value = [&]() { return float(double(p.GetValue())); };
        if (tinted) { info.texture = map; if (mix && !map) std::memcpy(base, mixed, sizeof base); else colour(base); }
        else if (name == "Roughness") {
            if (kind != CyclesSubsurface) {
                info.roughnessMap = map; info.roughness = map ? 1.0f : mix ? mixed[0] : value();
                if (map && wired && PackedChannel(p.GetSource()) == 2) info.packedMaps |= 2;   // a picture split by a Separate Color node: its green
            }
        }
        else if (name == "Metallic") {
            info.metallicMap = map; info.metallic = map ? 1.0f : mix ? mixed[0] : value();
            if (map && wired && PackedChannel(p.GetSource()) == 3) info.packedMaps |= 4;   // its blue
        }
        else if (normal) {
            info.normalMap = map;
            float amount = 1.0f;
            if (map && NormalStrength(p.GetSource(), 0, amount)) info.normalScale = amount;
        }
        else if (name == "IOR") info.ior = value();
        else if (name == "Specular" || name == "SpecularIORLevel") level = value();
        else if (name == "SpecularTint") { if (p.GetParameter(L"red").IsValid()) colour(tint); }   // a number in 2.1
        else if (name == "Subsurface" || name == "SubsurfaceWeight") info.subsurface = value();
        else if (name == "SubsurfaceColor") { if (!wired) colour(info.subsurfaceColor); }   // 2.1; wired: usually the skin picture
        else if (name == "RadiusX") radius[0] = value();
        else if (name == "RadiusY") radius[1] = value();
        else if (name == "RadiusZ") radius[2] = value();
        else if (name == "SubsurfaceScale" || (kind == CyclesSubsurface && name == "Scale")) scale = value();
        else if (name == "Transmission" || name == "TransmissionWeight") info.transmission = value();
        else if (name == "Emission" || name == "EmissionColor") {
            if (map) { info.emissiveMap = map; emitted[0] = emitted[1] = emitted[2] = 1.0f; }   // a picture gives the colour; the strength still scales it
            else if (mix) std::memcpy(emitted, mixed, sizeof emitted);
            else colour(emitted);
        }
        else if (name == "EmissionStrength") strength = value();
        else if (name == "CoatWeight") info.coat = (std::min)((std::max)(value(), 0.0f), 1.0f);
        else if (name == "CoatRoughness") info.coatRoughness = value();
        else if (name == "CoatIOR") info.coatIor = (std::max)(value(), 1.0f);
        else if (name == "CoatTint") { if (!wired) colour(info.coatTint); }
        else if (name == "SheenWeight") { info.sheen = (std::min)((std::max)(value(), 0.0f), 1.0f); info.sheenKind = 1; }
        else if (name == "SheenRoughness") info.sheenRoughness = value();
        else if (name == "SheenTint") { if (!wired) colour(info.sheenTint); }
        else if (name == "Anisotropic") info.anisotropy = (std::min)((std::max)(value(), 0.0f), 1.0f);
        else if (name == "AnisotropicRotation") info.anisotropyRotation = value();
        else if (seeThrough && mix && map) { info.alphaMap = map; info.alphaGrey = true; info.alphaMode = 2; }   // a picture faded or combined by Mix nodes
        else if (seeThrough && (mix || !wired)) { info.alpha = (std::min)((std::max)(mix ? mixed[0] : value(), 0.0f), 1.0f); if (info.alpha < 0.999f) info.alphaMode = 2; }   // Cycles blends by alpha
    }
    if (principled || kind == CyclesGlass) {   // how much a dielectric reflects follows its index of refraction
        const float ior = (std::max)(info.ior, 1.0f), at = (ior - 1.0f) / (ior + 1.0f);
        info.specularBias = at * at * 2.0f * level / 0.04f - 1.0f;
    }
    if (kind == CyclesRefraction) info.specularBias = -1.0f;
    for (int k = 0; k < 3; ++k) {
        const float linear = (std::max)(base[k], 0.0f);   // the renderer takes the tint as a screen colour
        info.color[k] = info.texture ? 1.0f : Screen(linear);
        info.subsurfaceRadius[k] = radius[k] * scale;
        info.emission[k] = emitted[k] * strength;
        info.specularShade[k] = 1.0f - tint[k];
    }
    for (const auto& one : painted) if (one.first == PaintEmission) info.emission[0] = info.emission[1] = info.emission[2] = strength;
    if (!painted.empty()) PaintInputs(shader, painted, info, text);
}

// Short lines of their own, so that they reach the script editor (the long summary of a material only goes to the file).
void SayWarnings(const Material& material) {
    for (const std::string& what : g_warnings) {
        const std::string line = std::string("material ") + material.GetName().GetAsciiString() + ": " + what;
        if (g_warned.size() < 200 && g_warned.insert(line).second) Report(line + "\n", true);
    }
    g_warnings.clear();
}

void ColourOf(const Parameter& colour, float out[3]);

// ---- volumes: the Cycles Principled Volume on a material's Volume port, and the nodes wired to its Density ----
Shader VolumeShader(const Material& material) {
    CParameterRefArray& params = material.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const Parameter volume(params[i]);
        if (std::string(volume.GetScriptName().GetAsciiString()) != "volume" || !volume.GetSource().IsValid()) continue;
        Shader shader(volume.GetSource());
        return shader.IsValid() ? shader : Shader(SIObject(volume.GetSource()).GetParent());
    }
    return Shader();
}

float NumberOf(const Parameter& p, float fallback) {
    if (!p.IsValid()) return fallback;
    const CValue v = p.GetValue();
    return v.IsEmpty() ? fallback : float(double(v));
}
std::string TextOf(const Parameter& p, const char* fallback) {
    if (!p.IsValid()) return fallback;
    const CValue v = p.GetValue();
    return v.IsEmpty() ? fallback : std::string(CString(v).GetAsciiString());
}
std::string Lower(std::string s) { for (char& c : s) c = char(std::tolower((unsigned char)c)); return s; }

// A clip's picture as bytes for the density grids, read once (the file's name and the clip's name tell it from others)
std::map<std::wstring, std::shared_ptr<const std::vector<uint8_t>>> g_volumePictures;
std::map<std::wstring, std::pair<int, int>> g_volumePictureSizes;
std::shared_ptr<const std::vector<uint8_t>> VolumePixels(ImageClip2& clip, int& w, int& h, std::string& note) {
    const std::wstring path = clip.GetFileName().GetWideString();
    const std::wstring key = std::wstring(clip.GetFullName().GetWideString()) + L"|" + path;
    const auto known = g_volumePictures.find(key);
    if (known != g_volumePictures.end()) { w = g_volumePictureSizes[key].first; h = g_volumePictureSizes[key].second; return known->second; }
    std::vector<uint8_t> rgba;
    std::shared_ptr<const std::vector<uint8_t>> picture;
    if ((ShowsItsFile(clip) && ImageFileRead(path, rgba, w, h)) || ReadImage(clip, rgba, w, h, note)) picture = std::make_shared<const std::vector<uint8_t>>(std::move(rgba));
    g_volumePictures[key] = picture;
    g_volumePictureSizes[key] = {w, h};
    return picture;
}

struct VolumeReader {
    volgraph::Graph& graph;
    std::map<ULONG, int> done;          // shaders already made into nodes, by object id
    std::string key;
    int depth = 0;

    volgraph::Input Read(const Parameter& p, float fallback) {
        volgraph::Input in;
        in.value = {NumberOf(p, fallback), NumberOf(p, fallback), NumberOf(p, fallback)};
        key += std::to_string(in.value.x) + ",";
        const CRef source = p.IsValid() ? CRef(Through(p).GetSource()) : CRef();   // (past Softimage's converters)
        if (!source.IsValid() || depth > 24) return in;
        Shader shader(source);
        std::string output;
        if (!shader.IsValid()) { output = Lower(SIObject(source).GetName().GetAsciiString()); shader = Shader(SIObject(source).GetParent()); }
        if (!shader.IsValid()) return in;
        const size_t dot = output.rfind('.');
        std::string name = dot == std::string::npos ? output : output.substr(dot + 1);
        if (name.size() > 3 && name.compare(0, 3, "out") == 0) name = name.substr(3);   // outFac, outColor, outObject, outX ...
        const std::string program = shader.GetProgID().GetAsciiString();
        if (program.find("CyclesObjectInfo") != std::string::npos) return ObjectValue(name);
        if (program.find("CyclesGeometry") != std::string::npos) return GeometryValue(name);
        if (program.find("CyclesUVMap") != std::string::npos) {   // a named UV set: read on the mesh's points like a colour set
            const std::string set = TextOf(shader.GetParameter(L"Attribute"), "");
            if (!set.empty()) return OwnValue(("uv:" + set).c_str(), "vector");
        }
        const int node = NodeOf(shader);
        if (node < 0) return in;
        in.node = node;
        in.output = name;
        key += "<" + in.output + ">";
        return in;
    }
    // What a mesh or its object says of a place: read like a colour set, under a name no colour set can have (PaintParts
    // fills it in). `output` says what a number gets of it: "vector" the average, "color" the brightness, "fac" itself.
    volgraph::Input OwnValue(const char* what, const char* output) {
        const std::string name = std::string("\x01") + what;
        const auto found = std::find(graph.attributes.begin(), graph.attributes.end(), name);
        const float place = float(found - graph.attributes.begin());
        if (found == graph.attributes.end()) graph.attributes.push_back(name);
        volgraph::Input in;
        in.output = output;
        for (size_t i = 0; i < graph.nodes.size() && in.node < 0; ++i)
            if (graph.nodes[i].kind == volgraph::Attribute && graph.nodes[i].p[0] == place) in.node = int(i);
        if (in.node < 0) {
            volgraph::Node n;
            n.kind = volgraph::Attribute;
            n.p[0] = place;
            in.node = int(graph.nodes.size());
            graph.nodes.push_back(n);
        }
        key += std::string("<") + what + ">";
        return in;
    }
    volgraph::Input Plain(float v) {
        volgraph::Input in;
        in.value = {v, v, v};
        key += "=" + std::to_string(v) + ",";
        return in;
    }
    void Once(const char* note) { if (std::find(graph.notes.begin(), graph.notes.end(), note) == graph.notes.end()) graph.notes.push_back(note); }
    volgraph::Input ObjectValue(const std::string& output) {
        if (output == "random") return OwnValue("random", "x");
        if (output == "location") return OwnValue("location", "vector");
        if (output == "color") return OwnValue("color", "color");
        if (output == "objectindex") return OwnValue("passid", "x");
        return Plain(output == "alpha" ? 1.0f : 0.0f);   // (Sycles gives every object alpha 1 and every material index 0)
    }
    volgraph::Input GeometryValue(const std::string& output) {
        if (output == "position") return OwnValue("position", "vector");
        if (output == "normal") return OwnValue("normal", "vector");
        if (output == "truenormal") return OwnValue("truenormal", "vector");
        if (output == "tangent") return OwnValue("tangent", "vector");
        if (output == "pointiness") return OwnValue("pointiness", "x");
        if (output == "randomperisland") return OwnValue("island", "x");
        if (output == "incoming") { Once("Geometry Incoming depends on the view: the surface's normal stands for it"); return OwnValue("normal", "vector"); }
        Once(output == "backfacing" ? "Geometry Backfacing depends on the view: taken as the front" : "Geometry Parametric is not read (taken as 0)");
        return Plain(0.0f);
    }
    // the object's matrix and its inverse, as the rows of Attribute nodes the mesh fills in (see volgraph::VectorTransform)
    void MatrixRows(volgraph::Node& n) {
        for (int k = 0; k < 4; ++k) { n.in[2 + k] = OwnValue(("m" + std::to_string(k)).c_str(), "vector"); n.in[6 + k] = OwnValue(("i" + std::to_string(k)).c_str(), "vector"); }
    }
    // a colour input: the node on it, else its own colour
    void Colour(const Shader& shader, const wchar_t* name, volgraph::Input& into) {
        const Parameter p = shader.GetParameter(name);
        if (!p.IsValid()) return;
        if (p.GetSource().IsValid()) { into = Read(p, 0.0f); return; }
        float c[3] = {0, 0, 0};
        ColourOf(p, c);
        into = volgraph::Input();
        into.value = {c[0], c[1], c[2]};
        key += std::to_string(c[0]) + "," + std::to_string(c[1]) + "," + std::to_string(c[2]) + ";";
    }
    // a vector input: the node on it, else the three numbers the node's page edits, else the port's own value
    void Vector(const Shader& shader, const wchar_t* port, const wchar_t* numbers, volgraph::Input& into, float fallback) {
        const Parameter p = shader.GetParameter(port);
        if (p.IsValid() && p.GetSource().IsValid()) { into = Read(p, fallback); return; }
        float v[3] = {fallback, fallback, fallback};
        const wchar_t* axes[3] = {L"x", L"y", L"z"};
        const wchar_t* upper[3] = {L"X", L"Y", L"Z"};
        for (int k = 0; k < 3; ++k) {
            if (*numbers) v[k] = NumberOf(shader.GetParameter((std::wstring(numbers) + upper[k]).c_str()), fallback);
            else if (p.IsValid()) v[k] = NumberOf(p.GetParameter(axes[k]), fallback);
        }
        into = volgraph::Input();
        into.value = {v[0], v[1], v[2]};
        key += std::to_string(v[0]) + "," + std::to_string(v[1]) + "," + std::to_string(v[2]) + ";";
    }
    // the sixteen settings of a node that are not inputs, and its inputs, by the order in volume_graph.cpp
    int NodeOf(const Shader& shader) {
        const ULONG id = shader.GetObjectID();
        const auto known = done.find(id);
        if (known != done.end()) return known->second;
        volgraph::Node n;
        const std::string program = shader.GetProgID().GetAsciiString();
        auto has = [&](const char* part) { return program.find(part) != std::string::npos; };
        auto in = [&](int k, const wchar_t* name, float fallback) { n.in[k] = Read(shader.GetParameter(name), fallback); };
        const int at = int(graph.nodes.size());
        graph.nodes.push_back(n);   // (its place is taken before its inputs are read, so that loops end)
        done[id] = at;
        ++depth;
        key += "{" + program + ":";
        if (has("CyclesVertexColor") || has("CyclesAttribute")) {
            const bool layer = has("CyclesVertexColor");
            const std::string name = TextOf(shader.GetParameter(layer ? L"LayerName" : L"Attribute"), "");
            if (name.empty()) graph.notes.push_back(std::string(layer ? "a Vertex Color node has no layer name" : "an Attribute node has no name") + ": black, as in the render");
            n.kind = volgraph::Attribute;
            const auto at_name = std::find(graph.attributes.begin(), graph.attributes.end(), name);
            n.p[0] = float(at_name - graph.attributes.begin());
            if (at_name == graph.attributes.end()) graph.attributes.push_back(name);
            key += name;
        } else if (has("CyclesWhiteNoise")) {
            n.kind = volgraph::WhiteNoise; n.mode = Lower(TextOf(shader.GetParameter(L"NoiseDimensions"), "3d"));
            Vector(shader, L"Vector", L"Vector", n.in[0], 0.0f);
            in(1, L"W", 0.0f);
            key += n.mode;
        } else if (has("CyclesGaborTexture")) {
            n.kind = volgraph::Gabor; n.mode = Lower(TextOf(shader.GetParameter(L"gabor_type"), "2d"));
            in(0, L"vector", 0.0f); in(1, L"scale", 5.0f); in(2, L"frequency", 2.0f); in(3, L"anisotropy", 1.0f); in(4, L"orientation_2d", 45.0f);
            Vector(shader, L"orientation_3d", L"orientation_3d_", n.in[5], 0.0f);
            key += n.mode;
        } else if (has("CyclesNoiseTexture")) {
            n.kind = volgraph::Noise; n.mode = TextOf(shader.GetParameter(L"type"), "fbm");
            n.p[0] = shader.GetParameter(L"normalize").IsValid() && bool(shader.GetParameter(L"normalize").GetValue()) ? 1.0f : 0.0f;
            if (TextOf(shader.GetParameter(L"NoiseDimensions"), "3d") != "3d") graph.notes.push_back("Noise Texture: only 3D is worked out (taken as 3D)");
            in(0, L"Vector", 0.0f); in(1, L"Scale", 5.0f); in(2, L"Detail", 2.0f); in(3, L"Roughness", 0.5f); in(4, L"Lacunarity", 2.0f);
            in(5, L"Distortion", 0.0f); in(6, L"Offset", 0.0f); in(7, L"Gain", 1.0f);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesVoronoiTexture")) {
            n.kind = volgraph::Voronoi; n.mode = TextOf(shader.GetParameter(L"Feature"), "f1");
            const std::string metric = TextOf(shader.GetParameter(L"Distance"), "distance");
            n.p[0] = shader.GetParameter(L"normalize").IsValid() && bool(shader.GetParameter(L"normalize").GetValue()) ? 1.0f : 0.0f;
            n.p[1] = metric == "manhattan" ? 1.0f : metric == "chebychev" ? 2.0f : metric == "minkowski" ? 3.0f : 0.0f;
            if (TextOf(shader.GetParameter(L"VoronoiDimensions"), "3d") != "3d") graph.notes.push_back("Voronoi Texture: only 3D is worked out (taken as 3D)");
            in(0, L"Vector", 0.0f); in(1, L"Scale", 5.0f); in(2, L"Detail", 0.0f); in(3, L"Roughness", 0.5f); in(4, L"Lacunarity", 2.0f);
            in(5, L"Smoothness", 1.0f); in(6, L"Exponent", 0.5f); in(7, L"Randomness", 1.0f);
            key += n.mode + metric + std::to_string(n.p[0]);
        } else if (has("CyclesGradientTexture")) {
            n.kind = volgraph::Gradient; n.mode = TextOf(shader.GetParameter(L"Type"), "Linear");
            in(0, L"Vector", 0.0f);
            key += n.mode;
        } else if (has("CyclesMath") && !has("VectorMath")) {
            n.kind = volgraph::Math; n.mode = TextOf(shader.GetParameter(L"Type"), "add");
            n.p[0] = shader.GetParameter(L"UseClamp").IsValid() && bool(shader.GetParameter(L"UseClamp").GetValue()) ? 1.0f : 0.0f;
            in(0, L"Value1", 0.0f); in(1, L"Value2", 0.0f); in(2, L"Value3", 0.0f);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesMapRange") && !has("VectorMapRange")) {
            n.kind = volgraph::MapRange; n.mode = TextOf(shader.GetParameter(L"Type"), "linear");
            n.p[0] = !shader.GetParameter(L"Clamp").IsValid() || bool(shader.GetParameter(L"Clamp").GetValue()) ? 1.0f : 0.0f;
            in(0, L"Value", 1.0f); in(1, L"FromMin", 0.0f); in(2, L"FromMax", 1.0f); in(3, L"ToMin", 0.0f); in(4, L"ToMax", 1.0f); in(5, L"Steps", 4.0f);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesClamp")) {
            n.kind = volgraph::Clamp; n.mode = TextOf(shader.GetParameter(L"Type"), "min_max");
            in(0, L"Value", 1.0f); in(1, L"Min", 0.0f); in(2, L"Max", 1.0f);
            key += n.mode;
        } else if (has("CyclesMixFloat")) {
            n.kind = volgraph::MixFloat;
            n.p[0] = shader.GetParameter(L"UseClamp").IsValid() && bool(shader.GetParameter(L"UseClamp").GetValue()) ? 1.0f : 0.0f;
            in(0, L"Factor", 0.5f); in(1, L"A", 0.0f); in(2, L"B", 0.0f);
            key += std::to_string(n.p[0]);
        } else if (has("CyclesTextureCoordinate")) {
            n.kind = volgraph::Coordinates;
        } else if (has("CyclesMapping")) {
            n.kind = volgraph::Mapping; n.mode = TextOf(shader.GetParameter(L"Type"), "Point");
            in(0, L"Vector", 0.0f);
            const wchar_t* t[3] = {L"TranslationX", L"TranslationY", L"TranslationZ"}, *r[3] = {L"RotationX", L"RotationY", L"RotationZ"}, *sc[3] = {L"ScaleX", L"ScaleY", L"ScaleZ"};
            float* tv[3] = {&n.in[1].value.x, &n.in[1].value.y, &n.in[1].value.z}, *rv[3] = {&n.in[2].value.x, &n.in[2].value.y, &n.in[2].value.z}, *sv[3] = {&n.in[3].value.x, &n.in[3].value.y, &n.in[3].value.z};
            for (int k = 0; k < 3; ++k) {
                *tv[k] = NumberOf(shader.GetParameter(t[k]), 0.0f); *rv[k] = NumberOf(shader.GetParameter(r[k]), 0.0f); *sv[k] = NumberOf(shader.GetParameter(sc[k]), 1.0f);
                key += std::to_string(*tv[k]) + "," + std::to_string(*rv[k]) + "," + std::to_string(*sv[k]) + ";";
            }
            key += n.mode;
        } else if (has("CyclesSeparateXYZ")) {
            n.kind = volgraph::SeparateXYZ;
            in(0, L"Vector", 0.0f);
        } else if (has("CyclesRGBToBW")) {
            n.kind = volgraph::RgbToBw;
            in(0, L"Color", 0.0f);
        } else if (has("CyclesInvert")) {
            n.kind = volgraph::Invert;
            in(0, L"Fac", 1.0f); in(1, L"Color", 0.0f);
        } else if (has("CyclesColorRamp")) {
            n.kind = volgraph::Ramp;
            in(0, L"Fac", 0.5f);
            const Parameter gradient = shader.GetParameter(L"Gradient");
            const Parameter markers = gradient.IsValid() ? gradient.GetParameter(L"markers") : Parameter();
            std::vector<std::array<float, 5>> stops;
            if (markers.IsValid()) {
                CParameterRefArray& items = markers.GetParameters();
                for (LONG i = 0; i < items.GetCount(); ++i) {
                    const Parameter item(items[i]);
                    const float pos = NumberOf(item.GetParameter(L"pos"), -1.0f);
                    if (pos < 0.0f) continue;   // unused slots hold -1
                    const Parameter value = item.GetParameter(L"value");
                    stops.push_back({pos, NumberOf(value.GetParameter(L"red"), 0.0f), NumberOf(value.GetParameter(L"green"), 0.0f), NumberOf(value.GetParameter(L"blue"), 0.0f), NumberOf(value.GetParameter(L"alpha"), 1.0f)});
                }
            }
            std::sort(stops.begin(), stops.end(), [](const std::array<float, 5>& a, const std::array<float, 5>& b) { return a[0] < b[0]; });
            for (const auto& stop : stops) { n.ramp.insert(n.ramp.end(), stop.begin(), stop.end()); for (float f : stop) key += std::to_string(f) + ","; }
            if (stops.empty()) graph.notes.push_back("Color Ramp: no colour stops could be read (taken as the factor itself)");
            const float interpolation = gradient.IsValid() ? NumberOf(gradient.GetParameter(L"interpolation"), 0.0f) : 0.0f;
            if (interpolation != 0.0f) n.mode = "constant";
            key += "ramp" + std::to_string(interpolation);
        } else if (has("CyclesImageTexture")) {
            n.kind = volgraph::Image;
            in(0, L"Vector", 0.0f);
            auto lowered = [&](const wchar_t* name, const char* fallback) { std::string t = TextOf(shader.GetParameter(name), fallback); for (char& ch : t) ch = char(std::tolower((unsigned char)ch)); return t; };
            n.mode = lowered(L"Extension", "repeat");
            n.p[0] = lowered(L"Interpolation", "linear") == "closest" ? 1.0f : 0.0f;
            const std::string space = lowered(L"ColorSpace", "color");
            n.p[1] = space.find("non") == std::string::npos && space.find("raw") == std::string::npos && space.find("linear") == std::string::npos ? 1.0f : 0.0f;
            if (lowered(L"Projection", "flat") != "flat") graph.notes.push_back("Image Texture: only flat projection is worked out (taken as flat, over the box's X and Y)");
            Shader found;
            CRef clipRef;
            if (ImageNodeOf(shader.GetRef(), 0, found, clipRef)) {
                ImageClip2 clip(clipRef);
                std::string note;
                int w = 0, h = 0;
                n.image = VolumePixels(clip, w, h, note);
                n.imageWidth = w; n.imageHeight = h;
                key += "img:" + std::string(clip.GetFileName().GetAsciiString()) + n.mode + std::to_string(n.p[0]) + std::to_string(n.p[1]);
                if (!n.image) graph.notes.push_back("Image Texture: the picture could not be read: " + note);
            } else graph.notes.push_back("Image Texture: no picture is wired (taken as 0)");
        } else if (has("CyclesCheckerTexture")) {
            n.kind = volgraph::Checker;
            in(0, L"Vector", 0.0f); Colour(shader, L"Color1", n.in[1]); Colour(shader, L"Color2", n.in[2]); in(3, L"Scale", 5.0f);
        } else if (has("CyclesBrickTexture")) {
            n.kind = volgraph::Brick;
            in(0, L"Vector", 0.0f); Colour(shader, L"Color1", n.in[1]); Colour(shader, L"Color2", n.in[2]); Colour(shader, L"Mortar", n.in[3]);
            in(4, L"Scale", 5.0f); in(5, L"MortarSize", 0.02f); in(6, L"MortarSmooth", 0.1f); in(7, L"Bias", 0.0f); in(8, L"BrickWidth", 0.5f); in(9, L"RowHeight", 0.25f);
            const wchar_t* names[4] = {L"Offset", L"OffsetFrequency", L"Squash", L"SquashFrequency"};
            const float without[4] = {0.5f, 2.0f, 1.0f, 2.0f};
            for (int k = 0; k < 4; ++k) { n.p[k] = NumberOf(shader.GetParameter(names[k]), without[k]); key += std::to_string(n.p[k]) + ","; }
        } else if (has("CyclesWaveTexture")) {
            n.kind = volgraph::Wave;
            in(0, L"Vector", 0.0f); in(1, L"Scale", 5.0f); in(2, L"Distortion", 0.0f); in(3, L"Detail", 2.0f); in(4, L"DetailScale", 1.0f); in(5, L"DetailRoughness", 0.5f); in(6, L"PhaseOffset", 0.0f);
            const bool rings = Lower(TextOf(shader.GetParameter(L"Type"), "Bands")) == "rings";
            const std::string direction = Lower(TextOf(shader.GetParameter(rings ? L"rings_direction" : L"bands_direction"), rings ? "spherical" : "diagonal"));
            const std::string profile = Lower(TextOf(shader.GetParameter(L"Profile"), "Sine"));
            n.p[0] = rings ? 1.0f : 0.0f;
            n.p[1] = direction == "x" ? 0.0f : direction == "y" ? 1.0f : direction == "z" ? 2.0f : 3.0f;
            n.p[2] = profile == "saw" ? 1.0f : profile == "triangle" ? 2.0f : 0.0f;
            key += direction + profile + (rings ? "r" : "b");
        } else if (has("CyclesMagicTexture")) {
            n.kind = volgraph::Magic;
            in(0, L"Vector", 0.0f); in(1, L"Scale", 5.0f); in(2, L"Distortion", 1.0f);
            n.p[0] = NumberOf(shader.GetParameter(L"Depth"), 2.0f);
            key += std::to_string(n.p[0]);
        } else if (has("CyclesSeparateColor") || has("CyclesSeparateRGB") || has("CyclesSeparateHSV")) {
            n.kind = volgraph::SeparateColor;
            const bool old = has("CyclesSeparateRGB"), hsv = has("CyclesSeparateHSV");
            n.mode = old ? "rgb" : hsv ? "hsv" : "abc";
            const std::string model = Lower(TextOf(shader.GetParameter(L"mode"), "rgb"));
            n.p[0] = old ? 0.0f : hsv || model == "hsv" ? 1.0f : model == "hsl" ? 2.0f : 0.0f;
            Colour(shader, old ? L"Image" : L"Color", n.in[0]);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesCombineColor") || has("CyclesCombineRGB") || has("CyclesCombineHSV")) {
            n.kind = volgraph::CombineColor;
            const bool old = has("CyclesCombineRGB"), hsv = has("CyclesCombineHSV");
            const std::string model = Lower(TextOf(shader.GetParameter(L"mode"), "rgb"));
            n.p[0] = old ? 0.0f : hsv || model == "hsv" ? 1.0f : model == "hsl" ? 2.0f : 0.0f;
            const wchar_t* names[3] = {old ? L"R" : hsv ? L"H" : L"A", old ? L"G" : hsv ? L"S" : L"B", old ? L"B" : hsv ? L"V" : L"C"};
            for (int k = 0; k < 3; ++k) in(k, names[k], 0.0f);
            key += std::to_string(n.p[0]);
        } else if (has("CyclesVectorMapRange")) {
            n.kind = volgraph::VectorMapRange; n.mode = TextOf(shader.GetParameter(L"Type"), "linear");
            n.p[0] = !shader.GetParameter(L"Clamp").IsValid() || bool(shader.GetParameter(L"Clamp").GetValue()) ? 1.0f : 0.0f;
            Vector(shader, L"Vector", L"", n.in[0], 0.0f);
            const wchar_t* ends[5] = {L"FromMin", L"FromMax", L"ToMin", L"ToMax", L"Steps"};
            const float without[5] = {0.0f, 1.0f, 0.0f, 1.0f, 4.0f};
            for (int k = 0; k < 5; ++k) Vector(shader, (std::wstring(ends[k]) + L"Vector").c_str(), ends[k], n.in[k + 1], without[k]);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesMixVector")) {
            n.kind = volgraph::MixVector;
            n.p[0] = shader.GetParameter(L"UseClamp").IsValid() && bool(shader.GetParameter(L"UseClamp").GetValue()) ? 1.0f : 0.0f;
            n.p[1] = has("NonUniform") ? 1.0f : 0.0f;
            if (has("NonUniform")) Vector(shader, L"Factor", L"", n.in[0], 0.5f);
            else in(0, L"Factor", 0.5f);
            Vector(shader, L"A", L"", n.in[1], 0.0f); Vector(shader, L"B", L"", n.in[2], 0.0f);
            key += std::to_string(n.p[0]);
        } else if (has("CyclesVectorRotate")) {
            n.kind = volgraph::VectorRotate; n.mode = Lower(TextOf(shader.GetParameter(L"Type"), "axis_angle"));
            n.p[0] = shader.GetParameter(L"Invert").IsValid() && bool(shader.GetParameter(L"Invert").GetValue()) ? 1.0f : 0.0f;
            Vector(shader, L"Vector", L"", n.in[0], 0.0f); Vector(shader, L"Center", L"Center", n.in[1], 0.0f);
            Vector(shader, L"Axis", L"Axis", n.in[2], 0.0f); Vector(shader, L"VectorRotation", L"VectorRotation", n.in[3], 0.0f);
            in(4, L"Angle", 0.0f);
            key += n.mode + std::to_string(n.p[0]);
        } else if (has("CyclesBlackbody")) {
            n.kind = volgraph::Blackbody;
            in(0, L"Temperature", 1500.0f);
        } else if (has("CyclesFloatCurve")) {
            n.kind = volgraph::Curves; n.p[0] = 1.0f;
            in(0, L"Fac", 1.0f); in(1, L"Value", 0.0f);
            auto curves = std::make_shared<MixNode>();
            curves->extrapolate = shader.GetParameter(L"extrapolate").IsValid() && bool(shader.GetParameter(L"extrapolate").GetValue());
            const unsigned long long hash = ReadCurves(shader, *curves);
            g_curves[shader.GetFullName().GetWideString()] = {shader, hash};
            n.curves = curves;
            key += std::to_string(hash) + (curves->extrapolate ? "on" : "");
        } else if (has("CyclesCombineXYZ")) {
            n.kind = volgraph::CombineXYZ;
            in(0, L"X", 0.0f); in(1, L"Y", 0.0f); in(2, L"Z", 0.0f);
        } else if (has("CyclesMixColor") || has("CyclesMixRGB")) {
            n.kind = volgraph::MixColor;
            const bool old = has("CyclesMixRGB");
            const char* names[] = {"Mix", "Add", "Multiply", "Screen", "Overlay", "Subtract", "Divide", "Difference", "Darken", "Lighten", "Dodge", "Burn", "Hue", "Saturation", "Value", "Color", "Soft Light", "Linear Light", "Exclusion"};
            const std::string chosen = TextOf(shader.GetParameter(L"Type"), "Mix");
            for (int i = 0; i < 19; ++i) if (chosen == names[i]) n.p[0] = float(i);
            auto on = [&](const wchar_t* name, bool without) { const Parameter q = shader.GetParameter(name); return q.IsValid() ? bool(q.GetValue()) : without; };
            n.p[1] = old || on(L"UseClamp", true) ? 1.0f : 0.0f;
            n.p[2] = (old ? on(L"UseClamp", false) : on(L"UseClampResult", false)) ? 1.0f : 0.0f;
            in(0, old ? L"Fac" : L"Factor", 0.5f); Colour(shader, old ? L"Color1" : L"A", n.in[1]); Colour(shader, old ? L"Color2" : L"B", n.in[2]);
            key += chosen + std::to_string(n.p[1]) + std::to_string(n.p[2]);
        } else if (has("VectorMath")) {
            n.kind = volgraph::VectorMath; n.mode = TextOf(shader.GetParameter(L"Type"), "add");
            const wchar_t* vectors[3] = {L"Vector1", L"Vector2", L"Vector3"};
            for (int k = 0; k < 3; ++k) {   // wired, else the three numbers the node's page edits
                const Parameter v = shader.GetParameter(vectors[k]);
                if (v.IsValid() && v.GetSource().IsValid()) { in(k, vectors[k], 0.0f); continue; }
                const std::wstring base = vectors[k];
                n.in[k].value = {NumberOf(shader.GetParameter((base + L"X").c_str()), 0.0f), NumberOf(shader.GetParameter((base + L"Y").c_str()), 0.0f), NumberOf(shader.GetParameter((base + L"Z").c_str()), 0.0f)};
                key += std::to_string(n.in[k].value.x) + "," + std::to_string(n.in[k].value.y) + "," + std::to_string(n.in[k].value.z) + ";";
            }
            in(3, L"Scale", 1.0f);
            key += n.mode;
        } else if (has("CyclesHSV")) {
            n.kind = volgraph::HueSat;
            in(0, L"Hue", 0.5f); in(1, L"Saturation", 1.0f); in(2, L"Value", 1.0f); in(3, L"Fac", 1.0f); Colour(shader, L"Color", n.in[4]);
        } else if (has("CyclesGamma")) {
            n.kind = volgraph::Gamma;
            Colour(shader, L"Color", n.in[0]); in(1, L"Gamma", 1.0f);
        } else if (has("CyclesColor.")) {   // the RGB node
            n.kind = volgraph::Constant;
            Colour(shader, L"ColorIn", n.in[0]);
        } else if (has("CyclesBrightContrast")) {
            n.kind = volgraph::BrightContrast;
            Colour(shader, L"Color", n.in[0]); in(1, L"Bright", 0.0f); in(2, L"Contrast", 0.0f);
        } else if (has("CyclesColorCurves") || has("CyclesRGBCurves") || has("CyclesVectorCurves")) {
            n.kind = volgraph::Curves;
            in(0, L"Fac", 1.0f);
            if (has("CyclesVectorCurves")) Vector(shader, L"Vector", L"Vector", n.in[1], 0.0f); else Colour(shader, L"Color", n.in[1]);
            auto curves = std::make_shared<MixNode>();
            curves->extrapolate = shader.GetParameter(L"extrapolate").IsValid() && bool(shader.GetParameter(L"extrapolate").GetValue());
            const unsigned long long hash = ReadCurves(shader, *curves);
            g_curves[shader.GetFullName().GetWideString()] = {shader, hash};
            n.curves = curves;
            key += std::to_string(hash) + (curves->extrapolate ? "on" : "");
        } else if (has("CyclesUVMap")) {
            n.kind = volgraph::Coordinates;
        } else if (has("CyclesFresnel") || has("CyclesLayerWeight")) {   // painted at several angles of view (PaintAngles)
            n.kind = volgraph::ViewAngle;
            n.mode = has("CyclesFresnel") ? "fresnel" : "layer";
            if (has("CyclesFresnel")) in(0, L"IOR", 1.45f); else in(0, L"Blend", 0.5f);
        } else if (has("CyclesVectorTransform")) {
            n.kind = volgraph::VectorTransform;
            const std::string type = Lower(TextOf(shader.GetParameter(L"Type"), "vector")), from = Lower(TextOf(shader.GetParameter(L"ConvertFrom"), "world")), to = Lower(TextOf(shader.GetParameter(L"ConvertTo"), "object"));
            // Sycles' renders leave the vector as it is, whatever Type and the two spaces say (tried: normal, point, world,
            // object, camera): so does this, from == to
            n.p[0] = type == "point" ? 1.0f : type == "normal" ? 2.0f : 0.0f;
            Vector(shader, L"Vector", L"Vector", n.in[0], 0.0f);
            key += type + from + to;
        } else if (has("CyclesNormal.")) {
            n.kind = volgraph::NormalNode;
            Vector(shader, L"Direction", L"Direction", n.in[0], 0.0f);
            Vector(shader, L"Normal", L"Normal", n.in[1], 0.0f);   // (unwired it is the three numbers, not the surface normal: as Sycles renders it)
        } else if (has("CyclesTangent")) {
            n.kind = volgraph::TangentNode;
            const std::string direction = Lower(TextOf(shader.GetParameter(L"DirectionType"), "radial")), axis = Lower(TextOf(shader.GetParameter(L"Axis"), "z"));
            n.p[0] = direction.find("uv") != std::string::npos ? 1.0f : 0.0f;
            n.p[1] = axis == "x" ? 0.0f : axis == "y" ? 1.0f : 2.0f;
            n.in[0] = OwnValue("normal", "vector"); n.in[1] = OwnValue("tangent", "vector");
            MatrixRows(n);
            key += direction + axis;
        } else if (has("CyclesAmbientOcclusion")) {
            n.kind = volgraph::AoNode;
            Colour(shader, L"Color", n.in[0]);
            const float distance = NumberOf(shader.GetParameter(L"Distance"), 1.0f);
            const bool inside = shader.GetParameter(L"Inside").IsValid() && bool(shader.GetParameter(L"Inside").GetValue());
            char name[64];
            snprintf(name, sizeof name, "ao:%g:%d", distance, inside ? 1 : 0);
            n.in[1] = OwnValue(name, "x");
            const Parameter normal = shader.GetParameter(L"Normal");
            if (normal.IsValid() && normal.GetSource().IsValid()) Once("Ambient Occlusion: a normal wired to it is not read");
            Once("Ambient Occlusion is worked out at the mesh's points against this object alone, as it is seen from them");
            key += std::to_string(distance) + (inside ? "i" : "o");
        } else if (has("CyclesLightPath")) {
            n.kind = volgraph::LightPath;   // the view is a camera ray; Backfacing, Ray Length and the depths are 0 as in Geometry
            Once("Light Path: the viewport follows the camera ray (Is Camera Ray 1, the rest 0)");
        } else if (has("CyclesSceneTime")) {
            n.kind = volgraph::SceneTime;
            const Property pc(Application().GetActiveProject().GetProperties().GetItem(L"Play Control"));
            double frame = 1.0, rate = 25.0;
            if (pc.IsValid()) {
                const CValue now = pc.GetParameterValue(L"current"), r = pc.GetParameterValue(L"Rate");
                if (!now.IsEmpty()) frame = double(now);
                if (!r.IsEmpty() && double(r) > 0.0) rate = double(r);
            }
            n.p[0] = float(frame / rate); n.p[1] = float(frame);
            g_usesSceneTime = true; g_sceneTimeFrame = frame;
            key += std::to_string(frame) + "@" + std::to_string(rate);
        } else if (has("CyclesRaycast")) {
            // unwired, Cycles links the position to the surface's own and the direction to its normal
            n.kind = volgraph::Raycast;
            const Parameter position = shader.GetParameter(L"Position"), direction = shader.GetParameter(L"Direction");
            n.in[0] = position.IsValid() && position.GetSource().IsValid() ? Read(position, 0.0f) : OwnValue("position", "vector");
            n.in[1] = direction.IsValid() && direction.GetSource().IsValid() ? Read(direction, 0.0f) : OwnValue("normal", "vector");
            in(2, L"Length", 1.0f);
            Once("Raycast: only the object's own mesh is hit (the viewport has no other objects' geometry to cast against), so Self Hit equals Is Hit");
        } else if (has("CyclesHairInfo") || has("CyclesParticleInfo") || has("CyclesPointInfo") || has("CyclesVolumeInfo")) {
            // what these read (hair curves, particles, point clouds, volume grids) a mesh does not have: Cycles gives 0 for them,
            // except Particle Info's Random, which hashes the particle index 0 of an object without particles
            n.kind = volgraph::NoData;
            if (has("CyclesParticleInfo")) n.p[0] = 0.8603128f;
            Once("Hair, Particle, Point and Volume Info: the meshes carry no such data, so the outputs are 0 as in Cycles");
        } else if (has("CyclesLightFalloff")) {
            n.kind = volgraph::PassFirst;   // it needs the distance to a light; the view's lights carry no shaders
            in(0, L"Strength", 100.0f);
            Once("Light Falloff: it works on a light's shader, which the viewport does not read; the strength passes through");
        } else if (has("CyclesWavelength")) {
            n.kind = volgraph::Wavelength;
            in(0, L"Wavelength", 500.0f);
        } else if (has("CyclesValue")) {
            n.kind = volgraph::Constant;
            n.in[0].value = {NumberOf(shader.GetParameter(L"Value"), 0.0f), NumberOf(shader.GetParameter(L"Value"), 0.0f), NumberOf(shader.GetParameter(L"Value"), 0.0f)};
            key += std::to_string(n.in[0].value.x);
        } else {
            graph.notes.push_back(program + " cannot be worked out here: its value is taken as 0");
            n.kind = volgraph::Constant;
            --depth; key += "}";
            graph.nodes[size_t(at)] = n;
            return at;
        }
        --depth;
        key += "}";
        graph.nodes[size_t(at)] = n;
        return at;
    }
};

// the light of a Principled Volume's temperature, times its intensity and tint (Stefan-Boltzmann, as Cycles does it)
void VolumeBlackbody(const Shader& volume, float out[3]) {
    const float blackbody = NumberOf(volume.GetParameter(L"BlackbodyIntensity"), 0.0f);
    float tint[3] = {1, 1, 1}, hue[3];
    ColourOf(volume.GetParameter(L"BlackbodyTint"), tint);
    const float t = (std::max)(NumberOf(volume.GetParameter(L"Temperature"), 1000.0f), 0.0f);
    const float t4 = t * t * t * t, sigma = 5.670373e-8f * 1e-6f / 3.14159265f;
    const float intensity = sigma * (1.0f + (t4 - 1.0f) * blackbody);   // mix(1, T^4, blackbody)
    out[0] = out[1] = out[2] = 0.0f;
    if (blackbody > 0.0f && intensity > 0.0f) {
        BlackbodyColour(t, hue);
        for (int k = 0; k < 3; ++k) out[k] = tint[k] * intensity * hue[k];
    }
}

// The volume shaders under a Volume port that is not a Principled Volume alone, with the Mix factors above each.
struct VolumeWalk {
    VolumeReader& reader;
    std::vector<std::pair<volgraph::Input, bool>> mix;
    float turned = 0.0f, scattered = 0.0f;   // for the one anisotropy a box has: weighted by how much each scatters
    void Walk(const Shader& shader, int depth) {
        if (!shader.IsValid() || depth > 8) return;
        const bool add = IsProgram(shader, "CyclesAddClosure"), mixed = IsProgram(shader, "CyclesMixClosure");
        if (add || mixed) {
            const volgraph::Input f = mixed ? reader.Read(shader.GetParameter(L"Fac"), 0.5f) : volgraph::Input();
            const wchar_t* ports[2] = {L"Closure1", L"Closure2"};
            for (int side = 0; side < 2; ++side) {
                const Parameter p = shader.GetParameter(ports[side]);
                if (!p.IsValid() || !p.GetSource().IsValid()) continue;
                reader.key += side ? "+2:" : "+1:";
                if (mixed) mix.push_back({f, side == 0});
                Walk(ShaderBehind(p.GetSource()), depth + 1);
                if (mixed) mix.pop_back();
            }
            return;
        }
        volgraph::Closure c;
        const bool principled = IsProgram(shader, "CyclesPrincipledVolume");
        if (IsProgram(shader, "CyclesScatterVolume")) c.what = volgraph::Closure::Scatter;
        else if (IsProgram(shader, "CyclesAbsorptionVolume")) c.what = volgraph::Closure::Absorption;
        else if (principled) c.what = volgraph::Closure::Principled;
        else { reader.Once("a shader on the Volume port that is not a volume is left out"); return; }
        c.mix = mix;
        c.density = reader.Read(shader.GetParameter(L"Density"), 1.0f);
        reader.Colour(shader, L"Color", c.colour);
        float g = 0.0f;
        if (c.what == volgraph::Closure::Scatter) {
            const std::string phase = TextOf(shader.GetParameter(L"phase"), "henyey_greenstein");
            if (phase == "henyey_greenstein" || phase == "draine") g = NumberOf(shader.GetParameter(L"Anisotropy"), 0.0f);
            else if (phase != "rayleigh") { g = 0.8f; reader.Once("the Fournier-Forand and Mie phases are drawn as strong forward scattering"); }
        } else if (principled) {
            g = NumberOf(shader.GetParameter(L"Anisotropy"), 0.0f);
            float absorption[3] = {0, 0, 0};
            ColourOf(shader.GetParameter(L"AbsorptionColor"), absorption);
            for (int k = 0; k < 3; ++k) c.darkens[k] = (std::max)(1.0f - std::sqrt((std::max)(absorption[k], 0.0f)), 0.0f);
            reader.Colour(shader, L"EmissionColor", c.emission);
            c.strength = reader.Read(shader.GetParameter(L"EmissionStrength"), 0.0f);
            VolumeBlackbody(shader, c.blackbody);
            for (int k = 0; k < 3; ++k) reader.key += std::to_string(c.darkens[k]) + "," + std::to_string(c.blackbody[k]) + ",";
        }
        if (c.what != volgraph::Closure::Absorption) {
            float amount = (std::max)(NumberOf(shader.GetParameter(L"Density"), 1.0f), 0.0f);
            for (const auto& m : mix) amount *= (std::max)(m.second ? 1.0f - m.first.value.x : m.first.value.x, 0.0f);
            turned += g * amount; scattered += amount;
        }
        reader.key += "#" + std::to_string(int(c.what)) + "g" + std::to_string(g);
        reader.graph.closures.push_back(c);
    }
};

std::shared_ptr<VolumeSpec> ReadVolumeSum(const Material& material, const Shader& volume) {
    auto graph = std::make_shared<volgraph::Graph>();
    VolumeReader reader{*graph, {}, {}, 0};
    VolumeWalk walk{reader, {}};
    walk.Walk(volume, 0);
    if (graph->closures.empty()) return nullptr;
    auto spec = std::make_shared<VolumeSpec>();
    spec->surfaceToo = SurfaceShader(material).IsValid();
    spec->anisotropy = walk.scattered > 0.0f ? walk.turned / walk.scattered : 0.0f;
    spec->key = "sum|" + reader.key;
    graph->Prepare();
    for (const std::string& note : graph->notes) Report("volume " + std::string(material.GetName().GetAsciiString()) + ": " + note + "\n", true);
    bool wired = false;
    for (const volgraph::Closure& c : graph->closures) {
        for (const volgraph::Input* in : {&c.density, &c.colour, &c.emission, &c.strength}) wired = wired || in->node >= 0;
        for (const auto& m : c.mix) wired = wired || m.first.node >= 0;
    }
    if (wired) { spec->graph = graph; return spec; }
    // numbers only: the same everywhere in the box, no grid needed
    const float low[3] = {0, 0, 0}, size[3] = {1, 1, 1};
    std::vector<float> density, colour, emission, absorbed;
    volgraph::Bake(*graph, low, size, 1, 1, 1, density, &colour, &emission, &absorbed);
    spec->density = density[0];
    for (int k = 0; k < 3; ++k) { spec->colour[k] = colour[k]; spec->absorbed[k] = absorbed[k]; spec->emission[k] = emission[k]; spec->absorption[k] = 1.0f; }
    spec->emissionStrength = 1.0f;
    return spec;
}

std::shared_ptr<VolumeSpec> ReadVolume(const Material& material) {
    const Shader volume = VolumeShader(material);
    if (!volume.IsValid()) return nullptr;
    if (!IsProgram(volume, "CyclesPrincipledVolume")) return ReadVolumeSum(material, volume);
    auto spec = std::make_shared<VolumeSpec>();
    spec->surfaceToo = SurfaceShader(material).IsValid();
    ColourOf(volume.GetParameter(L"Color"), spec->colour);
    ColourOf(volume.GetParameter(L"EmissionColor"), spec->emission);
    spec->anisotropy = NumberOf(volume.GetParameter(L"Anisotropy"), 0.0f);
    spec->emissionStrength = NumberOf(volume.GetParameter(L"EmissionStrength"), 0.0f);
    spec->density = NumberOf(volume.GetParameter(L"Density"), 1.0f);
    ColourOf(volume.GetParameter(L"AbsorptionColor"), spec->absorption);
    VolumeBlackbody(volume, spec->blackbody);
    spec->key = std::to_string(spec->density) + "|";
    const Parameter density = volume.GetParameter(L"Density");
    if (density.IsValid() && density.GetSource().IsValid()) {
        auto graph = std::make_shared<volgraph::Graph>();
        VolumeReader reader{*graph, {}, {}, 0};
        graph->root = reader.Read(density, spec->density);
        graph->Prepare();
        spec->key += reader.key;
        for (const std::string& note : graph->notes) Report("volume " + std::string(material.GetName().GetAsciiString()) + ": " + note + "\n", true);
        if (graph->root.node >= 0) spec->graph = graph;
    }
    // wired colours: the density's graph carries them too (a graph with no wired density has a constant one)
    const Parameter wired[3] = {volume.GetParameter(L"Color"), volume.GetParameter(L"EmissionColor"), volume.GetParameter(L"EmissionStrength")};
    bool any = false;
    for (const Parameter& w : wired) if (w.IsValid() && w.GetSource().IsValid()) any = true;
    if (any) {
        if (!spec->graph) spec->graph = std::make_shared<volgraph::Graph>();
        volgraph::Graph& graph = *spec->graph;
        VolumeReader reader{graph, {}, {}, 0};
        if (graph.nodes.empty() || graph.root.node < 0) { graph.root = volgraph::Input(); graph.root.value = {spec->density, spec->density, spec->density}; }
        auto take = [&](const Parameter& w, float fallback, volgraph::Input& to, bool& used) {
            if (!w.IsValid() || !w.GetSource().IsValid()) return;
            to = reader.Read(w, fallback);
            used = to.node >= 0;
        };
        bool strength = false;
        take(wired[0], 0.5f, graph.colour, graph.useColour);
        take(wired[1], 1.0f, graph.emission, graph.useEmission);
        take(wired[2], spec->emissionStrength, graph.strength, strength);
        graph.strength.value = {spec->emissionStrength, spec->emissionStrength, spec->emissionStrength};
        if (strength || graph.useEmission) {   // the emission grid holds colour times strength
            graph.useEmission = true;
            if (graph.emission.node < 0) graph.emission.value = {spec->emission[0], spec->emission[1], spec->emission[2]};
        }
        if (graph.colour.node < 0) graph.colour.value = {spec->colour[0], spec->colour[1], spec->colour[2]};
        graph.Prepare();
        spec->key += "|c" + reader.key;
        for (const std::string& note : graph.notes) Report("volume " + std::string(material.GetName().GetAsciiString()) + ": " + note + "\n", true);
    }
    return spec;
}

// ---- surfaces painted from nodes, and Mix and Add shaders ----
const MaterialInfo& MaterialOf(const Material& material);
bool NeedsPaint(const CRef& source, int depth) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 16) return false;
    const std::string program = shader.GetProgID().GetAsciiString();
    for (const char* part : {"NoiseTexture", "Voronoi", "GradientTexture", "CheckerTexture", "BrickTexture", "WaveTexture", "MagicTexture", "ColorRamp", "CyclesMath", "MapRange", "CyclesClamp", "SeparateXYZ", "CombineXYZ", "RGBToBW", "VectorMath", "CyclesHSV", "CyclesGamma", "CyclesColor.", "CyclesVertexColor", "CyclesAttribute",
                             "SeparateColor", "SeparateRGB", "SeparateHSV", "CombineColor", "CombineRGB", "CombineHSV", "MixVector", "VectorRotate", "FloatCurve", "Blackbody",
                             "WhiteNoise", "CyclesGaborTexture", "CyclesObjectInfo", "CyclesGeometry", "CyclesFresnel", "CyclesLayerWeight", "VectorTransform", "VectorCurves", "CyclesTangent", "CyclesNormal.", "CyclesWavelength", "CyclesAmbientOcclusion", "CyclesLightPath", "CyclesSceneTime", "CyclesLightFalloff", "CyclesHairInfo", "CyclesParticleInfo", "CyclesPointInfo", "CyclesVolumeInfo", "CyclesRaycast"})
        if (program.find(part) != std::string::npos) return true;
    if (program.find("CyclesMapping") != std::string::npos)   // only its turning needs painting: tiling and offset are the picture's own
        for (const wchar_t* name : {L"RotationX", L"RotationY", L"RotationZ"}) if (NumberOf(shader.GetParameter(name), 0.0f) != 0.0f) return true;
    CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const CRef from = Parameter(params[i]).GetSource();
        if (from.IsValid() && NeedsPaint(from, depth + 1)) return true;
    }
    return false;
}

// Paints `slot` over the UV square and hands it to the renderer as texture `baked` (made the first time). `place` gives,
// for a texel, where on the object it is. Returns the strength an emission picture is to be scaled by.
struct Place { float g[3], o[3]; const float* attributes; };
template <class Where> float PaintPicture(const SurfacePaint& paint, int slot, const Where& place, uint32_t& baked, std::string& text, float least = 1.0f) {
    const int side = PaintSide(paint);
    const bool colour = slot == PaintColour || slot == PaintEmission;
    const bool heights = slot == PaintBump;
    std::vector<float> values(size_t(side) * size_t(side) * 3, 0.0f);
    auto rows = [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < side; ++x) {
                const float uv[2] = {(float(x) + 0.5f) / float(side), (float(y) + 0.5f) / float(side)};
                const Place at = place(x, y, uv);
                volgraph::Surface(paint.graph, paint.input[slot], at.g, at.o, uv, !colour && slot != PaintNormal, &values[(size_t(y) * side + x) * 3], at.attributes);
            }
    };
    const int threads = (std::min)((std::max)(int(std::thread::hardware_concurrency()), 1), 16);
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(rows, side * t / threads, side * (t + 1) / threads);
    for (std::thread& t : pool) t.join();
    if (heights) {   // a Bump node's height: handed over as its slopes per UV (red along u, green along v), returning the steepest
        std::vector<float> slopes(size_t(side) * size_t(side) * 2);
        float steepest = 0.0f;
        auto at = [&](int x, int y) { return values[(size_t(y) * side + x) * 3]; };
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {   // (one sided at the square's edges: the heights need not repeat)
                const int l = (std::max)(x - 1, 0), r = (std::min)(x + 1, side - 1), d = (std::max)(y - 1, 0), u = (std::min)(y + 1, side - 1);
                float* to = &slopes[(size_t(y) * side + x) * 2];
                to[0] = (at(r, y) - at(l, y)) * float(side) / float(r - l);
                to[1] = (at(x, u) - at(x, d)) * float(side) / float(u - d);
                for (int k = 0; k < 2; ++k) { if (!(std::fabs(to[k]) < 1e6f)) to[k] = 0.0f; steepest = (std::max)(steepest, std::fabs(to[k])); }
            }
        std::vector<uint8_t> packed(size_t(side) * size_t(side) * 4, 255);
        for (size_t i = 0; i < size_t(side) * size_t(side); ++i)
            for (int k = 0; k < 2; ++k) packed[i * 4 + k] = uint8_t((slopes[i * 2 + k] / (std::max)(steepest, 1e-6f) + 1.0f) * 127.5f + 0.5f);
        const uint32_t id = baked ? baked : g_nextTexture;
        std::string err;
        if (!InteropSetTexture(id, packed.data(), side, side, err)) { Warn(text, "a bump picture could not be made: " + err); return 0.0f; }
        if (!baked) ++g_nextTexture;
        baked = id;
        return steepest;
    }
    if (slot == PaintNormal) {   // a direction in the world: three numbers from -1 to 1, as colours
        std::vector<uint8_t> packed(size_t(side) * size_t(side) * 4, 255);
        for (size_t i = 0; i < size_t(side) * size_t(side); ++i) {
            float* v = &values[i * 3];
            const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            for (int k = 0; k < 3; ++k) {
                const float c = length > 1e-9f && length < 1e9f ? v[k] / length : k == 1 ? 1.0f : 0.0f;
                packed[i * 4 + k] = uint8_t((c * 0.5f + 0.5f) * 255.0f + 0.5f);
            }
        }
        const uint32_t id = baked ? baked : g_nextTexture;
        std::string err;
        if (!InteropSetTexture(id, packed.data(), side, side, err)) { Warn(text, "a normal picture could not be made: " + err); return 1.0f; }
        if (!baked) ++g_nextTexture;
        baked = id;
        return 1.0f;
    }
    float strength = slot == PaintEmission ? least : 1.0f;
    if (slot == PaintEmission) for (float v : values) strength = (std::max)(strength, v);   // brighter than 1: kept in the strength
    std::vector<uint8_t> rgba(size_t(side) * size_t(side) * 4, 255);
    for (size_t i = 0; i < size_t(side) * size_t(side); ++i)
        for (int k = 0; k < 3; ++k) {
            float v = values[i * 3 + k] / strength;
            v = v > 0.0f ? (std::min)(v, 1.0f) : 0.0f;
            rgba[i * 4 + k] = uint8_t((colour ? Screen(v) : v) * 255.0f + 0.5f);
        }
    const uint32_t id = baked ? baked : g_nextTexture;
    std::string err;
    if (!InteropSetTexture(id, rgba.data(), side, side, err)) { Warn(text, "a painted picture could not be made: " + err); return strength; }
    if (!baked) ++g_nextTexture;
    baked = id;
    return strength;
}

// Fresnel and Layer Weight change with the angle the surface is seen at: what they feed is painted once more for a row of
// angles, into one picture (a column a slot, a row an angle) that the shader reads between. The pictures above stay the
// face on ones, which reflections and bounce light take. Row k is seen at the cosine (k / (kAngles - 1))^2: closer
// together towards grazing, where the values change fastest (mesh.frag reads it so).
constexpr int kAngles = 8;
int ViewSlots(const SurfacePaint& paint, int& columns) {
    int slots = 0;
    columns = 0;
    for (int slot = 0; slot < PaintBump; ++slot)
        if (paint.use[slot] && volgraph::UsesView(paint.graph, paint.input[slot])) { slots |= 1 << slot; ++columns; }
    return slots;
}

// Returns the strength the emission column is scaled by (the face on picture takes the same). `full(x, y, uv)` gives the
// place of texel x, y of the paint's own size. `angle`: DrawItem::angle.
template <class Where> float PaintAngles(const SurfacePaint& paint, const Where& full, uint32_t& baked, float angle[8], std::string& text) {
    int columns = 0;
    const int slots = ViewSlots(paint, columns);
    for (int k = 0; k < 8; ++k) angle[k] = 0.0f;
    if (!slots) { baked = 0; return 1.0f; }
    bool only = true;   // nothing that differs across the surface: a few texels are enough
    for (int slot = 0; slot < kPaintSlots; ++slot) if (slots & (1 << slot)) only = only && volgraph::OnlyView(paint.graph, paint.input[slot]);
    const int side = only ? 4 : (std::min)(PaintSide(paint), 512), width = side * columns, height = side * kAngles;
    std::vector<float> values(size_t(width) * size_t(height) * 3, 0.0f);
    int column = 0;
    std::vector<int> slotOf;
    for (int slot = 0; slot < kPaintSlots; ++slot) if (slots & (1 << slot)) { angle[slot] = float(++column); slotOf.push_back(slot); }
    angle[5] = float(columns);
    auto rows = [&](int from, int to) {
        for (int y = from; y < to; ++y)
            for (int x = 0; x < side; ++x) {
                const int X = x * PaintSide(paint) / side, Y = y % side * PaintSide(paint) / side;
                const float uv[2] = {(float(x) + 0.5f) / float(side), (float(y % side) + 0.5f) / float(side)};
                const Place at = full(X, Y, uv);
                const float t = float(y / side) / float(kAngles - 1);
                for (int c = 0; c < columns; ++c) {
                    const int slot = slotOf[size_t(c)];
                    volgraph::Surface(paint.graph, paint.input[slot], at.g, at.o, uv, slot != PaintColour && slot != PaintEmission,
                                      &values[(size_t(y) * width + size_t(c) * side + x) * 3], at.attributes, t * t);
                }
            }
    };
    const int threads = (std::min)((std::max)(int(std::thread::hardware_concurrency()), 1), 16);
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(rows, height * t / threads, height * (t + 1) / threads);
    for (std::thread& t : pool) t.join();
    float strength = 1.0f;
    const int glows = int(angle[PaintEmission]) - 1;   // its column (-1: none)
    if (glows >= 0) for (size_t i = 0; i < size_t(width) * size_t(height); ++i)
        if (int(i % size_t(width)) / side == glows) for (int k = 0; k < 3; ++k) strength = (std::max)(strength, values[i * 3 + k]);
    std::vector<uint8_t> rgba(size_t(width) * size_t(height) * 4, 255);
    for (size_t i = 0; i < size_t(width) * size_t(height); ++i) {
        const int slot = slotOf[size_t(int(i % size_t(width)) / side)];
        for (int k = 0; k < 3; ++k) {
            float v = values[i * 3 + k] / (slot == PaintEmission ? strength : 1.0f);
            v = v > 0.0f ? (std::min)(v, 1.0f) : 0.0f;
            rgba[i * 4 + k] = uint8_t((slot == PaintColour || slot == PaintEmission ? Screen(v) : v) * 255.0f + 0.5f);
        }
    }
    const uint32_t id = baked ? baked : g_nextTexture;
    std::string err;
    if (!InteropSetTexture(id, rgba.data(), width, height, err)) { Warn(text, "a view dependent picture could not be made: " + err); return strength; }
    if (!baked) ++g_nextTexture;
    baked = id;
    return strength;
}

// (names no colour set can have: what an object or its mesh says of a place)
bool OwnName(const std::string& name) { return !name.empty() && name[0] == '\x01'; }

// Puts a paint's pictures in a material (without an object the UVs stand in for where on it a place is).
void WearPaint(const std::wstring& owner, const std::shared_ptr<SurfacePaint>& paint, MaterialInfo& info, std::string& text) {
    paint->graph.Prepare();
    bool sets = false;
    for (const std::string& name : paint->graph.attributes) sets = sets || !OwnName(name);
    if (sets) {   // Cycles takes vertex colours only where a node asks for them
        info.colourMode = 2;
        const volgraph::Input& base = paint->input[PaintColour];
        if (paint->use[PaintColour] && base.node >= 0 && paint->graph.nodes[size_t(base.node)].kind == volgraph::Attribute && (base.output == "color" || base.output == "vector")
            && !OwnName(paint->graph.attributes[size_t(paint->graph.nodes[size_t(base.node)].p[0])])) {
            // straight into the base colour: on the mesh's points, which needs no UVs
            info.colourMode = 1;
            info.colourSet = paint->graph.attributes[size_t(paint->graph.nodes[size_t(base.node)].p[0])];
            info.color[0] = info.color[1] = info.color[2] = 1.0f;
            info.texture = 0;
            info.packedMaps |= 16;   // (the colours are handed over linear)
            paint->use[PaintColour] = false;
            text += "; colour from the vertex colours " + info.colourSet;
        }
    }
    for (int slot = 0; slot < kPaintSlots; ++slot) if (paint->use[slot] && volgraph::Uses3D(paint->graph, paint->input[slot])) paint->deep = true;
    for (const volgraph::Node& n : paint->graph.nodes) if (n.kind == volgraph::Image) paint->size = (std::min)((std::max)(paint->size, (std::max)(n.imageWidth, n.imageHeight)), 2048);
    for (const std::string& note : paint->graph.notes) Warn(text, note);
    if (paint->deep) {   // each object gets its own pictures (PaintParts): not worked out a second time here, which made every change of a value twice as slow
        text += "; painted from its nodes on each object's UVs";
        // what a picture in each slot changes in the material's settings: the pictures themselves are the object's own
        if (paint->use[PaintColour]) { info.color[0] = info.color[1] = info.color[2] = 1.0f; Untile(info.tile); }
        if (paint->use[PaintRoughness]) { info.roughness = 1.0f; info.packedMaps &= ~2; }
        if (paint->use[PaintMetallic]) { info.metallic = 1.0f; info.packedMaps &= ~4; }
        if (paint->use[PaintAlpha]) { info.alphaGrey = true; info.alpha = 1.0f; info.alphaMode = 2; }
        info.paint = paint;
        return;
    }
    const char* names[] = {"colour", "roughness", "metallic", "alpha", "emission", "bump", "normal"};
    auto flat = [](int, int, const float uv[2]) { return Place{{uv[0], uv[1], 0.5f}, {uv[0] * 2.0f - 1.0f, uv[1] * 2.0f - 1.0f, 0.0f}, nullptr}; };
    float peak = 1.0f;
    info.angleMap = 0;
    {
        const std::wstring key = owner + L"|angles";
        int columns = 0;
        if (ViewSlots(*paint, columns)) {
            Baked& baked = g_baked[key];
            float angle[8];
            peak = PaintAngles(*paint, flat, baked.id, angle, text);
            baked.made = PaintKey(*paint);
            info.angleMap = baked.id;
            std::memcpy(info.angle, angle, sizeof angle);
            text += "; follows the angle of view";
        }
    }
    for (int slot = 0; slot < kPaintSlots; ++slot) {
        if (!paint->use[slot]) continue;
        const std::wstring key = owner + L"|paint" + std::to_wstring(slot);
        Baked& baked = g_baked[key];
        if (!baked.id || baked.made != PaintKey(*paint)) {
            const float strength = PaintPicture(*paint, slot, flat, baked.id, text, peak);
            baked.made = PaintKey(*paint);
            g_paintStrength[key] = strength;
        }
        if (slot == PaintColour) { info.texture = baked.id; info.color[0] = info.color[1] = info.color[2] = 1.0f; Untile(info.tile); }
        else if (slot == PaintRoughness) { info.roughnessMap = baked.id; info.roughness = 1.0f; info.packedMaps &= ~2; }
        else if (slot == PaintMetallic) { info.metallicMap = baked.id; info.metallic = 1.0f; info.packedMaps &= ~4; }
        else if (slot == PaintAlpha) { info.alphaMap = baked.id; info.alphaGrey = true; info.alpha = 1.0f; info.alphaMode = 2; }
        else if (slot == PaintBump) { if (g_paintStrength[key] > 0.0f) { info.normalB = baked.id; info.bumpSlope = g_paintStrength[key]; } }
        else if (slot == PaintNormal) { info.normalB = baked.id; info.bumpSlope = -5.0f; }   // a world direction a pixel (mesh.frag)
        else { info.emissiveMap = baked.id; info.paintStrength = g_paintStrength[key]; for (int k = 0; k < 3; ++k) info.emission[k] *= info.paintStrength; }
        text += std::string("; ") + names[slot] + " painted from its nodes" + (paint->deep ? " on each object's UVs" : "");
    }
    info.paint = paint;
}

void PaintInputs(const Shader& shader, const std::vector<std::pair<int, Parameter>>& inputs, MaterialInfo& info, std::string& text) {
    auto paint = std::make_shared<SurfacePaint>();
    VolumeReader reader{paint->graph, {}, {}, 0};
    for (const auto& one : inputs) {
        if (one.first == PaintNormal) { paint->use[one.first] = NormalReader(reader, one.second, paint->input[one.first]); continue; }
        paint->input[one.first] = one.first == PaintBump ? BumpReader(reader, one.second, 0) : reader.Read(one.second, 0.0f);
        paint->use[one.first] = paint->input[one.first].node >= 0;
    }
    paint->key = reader.key;
    WearPaint(shader.GetFullName().GetWideString(), paint, info, text);
}

// The Bump node on a Normal input (past Softimage's converters), if there is one.
Shader BumpNodeOn(const Parameter& normal) {
    const Shader node = ShaderBehind(CRef(Through(normal).GetSource()));
    return node.IsValid() && std::string(node.GetProgID().GetAsciiString()).find("CyclesBump") != std::string::npos ? node : Shader();
}

// Whether a Normal input is given heights by a Bump node: then they are one more thing to paint.
bool BumpHeights(const Parameter& normal, std::vector<std::pair<int, Parameter>>& painted) {
    const Shader node = BumpNodeOn(normal);
    if (!node.IsValid()) return false;
    const Parameter height = node.GetParameter(L"Height");
    if (height.IsValid() && height.GetSource().IsValid()) painted.push_back({PaintBump, normal});
    return true;
}

// The height a Bump node, and any Bump nodes under it, stand for: each height times its distance and strength.
volgraph::Input BumpReader(VolumeReader& reader, const Parameter& normal, int depth) {
    volgraph::Input none;
    const Shader node = BumpNodeOn(normal);
    if (!node.IsValid() || depth > 4) return none;
    const Parameter height = node.GetParameter(L"Height");
    auto math = [&](const char* mode, const volgraph::Input& a, const volgraph::Input& b) {
        volgraph::Node n;
        n.kind = volgraph::Math; n.mode = mode;
        n.in[0] = a; n.in[1] = b;
        reader.graph.nodes.push_back(n);
        volgraph::Input made;
        made.node = int(reader.graph.nodes.size()) - 1;
        made.output = "value";
        reader.key += mode;
        return made;
    };
    const bool inverted = node.GetParameter(L"Invert").IsValid() && bool(node.GetParameter(L"Invert").GetValue());
    const float scale = (std::max)(NumberOf(node.GetParameter(L"Strength"), 1.0f), 0.0f) * NumberOf(node.GetParameter(L"Distance"), 0.1f) * (inverted ? -1.0f : 1.0f);
    reader.key += "bump" + std::to_string(scale) + ";";
    volgraph::Input sum;
    bool any = false;
    if (height.IsValid() && height.GetSource().IsValid()) {
        volgraph::Input factor;
        factor.value = {scale, scale, scale};
        const volgraph::Input read = reader.Read(height, 0.0f);
        sum = math("multiply", read, factor);
        any = true;
    }
    const Parameter below = node.GetParameter(L"Normal");
    if (below.IsValid() && below.GetSource().IsValid() && BumpNodeOn(below).IsValid()) {
        const volgraph::Input more = BumpReader(reader, below, depth + 1);
        if (more.node >= 0) { sum = any ? math("add", sum, more) : more; any = true; }
    }
    return any ? sum : none;
}

// A Bevel or Set Normal node on a Normal input (past Softimage's converters), if there is one.
Shader NormalNodeOn(const Parameter& normal) {
    const Shader node = ShaderBehind(CRef(Through(normal).GetSource()));
    if (!node.IsValid()) return Shader();
    const std::string program = node.GetProgID().GetAsciiString();
    return program.find("CyclesBevel") != std::string::npos || program.find("CyclesSetNormal") != std::string::npos ? node : Shader();
}

// The direction in the world such a node gives the surface's normal, as something to paint (PaintNormal). Set Normal takes its
// direction in the renderer's axes (Cycles' z is up; Softimage's world: x, z, -y of it) unless a node is wired to it.
bool NormalReader(VolumeReader& reader, const Parameter& normal, volgraph::Input& out) {
    const Shader node = NormalNodeOn(normal);
    if (!node.IsValid()) return false;
    const std::string program = node.GetProgID().GetAsciiString();
    if (program.find("CyclesSetNormal") != std::string::npos) {
        const Parameter direction = node.GetParameter(L"Direction");
        if (direction.IsValid() && direction.GetSource().IsValid()) { out = reader.Read(direction, 0.0f); reader.key += "setnormal;"; return true; }
        const float c[3] = {NumberOf(node.GetParameter(L"direction_x"), 0.0f), NumberOf(node.GetParameter(L"direction_y"), 1.0f), NumberOf(node.GetParameter(L"direction_z"), 0.0f)};
        out = volgraph::Input();
        out.value = {c[0], c[2], -c[1]};
        reader.key += "setnormal" + std::to_string(c[0]) + "," + std::to_string(c[1]) + "," + std::to_string(c[2]) + ";";
        return true;
    }
    const Parameter radius = node.GetParameter(L"Radius"), below = node.GetParameter(L"Normal");
    if (radius.IsValid() && radius.GetSource().IsValid()) reader.Once("Bevel: a radius wired to it is not read; its own value is used");
    if (below.IsValid() && below.GetSource().IsValid()) reader.Once("Bevel: a normal wired to it is not combined with the bevel");
    char name[64];
    snprintf(name, sizeof name, "bevel:%g:%d", double((std::max)(NumberOf(radius, 0.05f), 0.0f)), int((std::max)(NumberOf(node.GetParameter(L"Samples"), 4.0f), 1.0f)));
    out = reader.OwnValue(name, "vector");
    return true;
}

// What a shader that is mixed with others says of a surface.
struct Leaf {
    volgraph::Input colour, roughness, metallic, alpha, emission;
    float specular = 0.0f, ior = 1.5f, transmission = 0.0f;   // specular: 1 when the roughness is this side's to say
    bool solid = true;   // it has a colour of its own (an emitter or a see-through shader has none)
    bool clear = false;  // a Transparent shader
    Parameter normal;
    float front = 1.0f;   // of its diffuse light: 0 for a Translucent shader, which has none on this side
    float through = 0.0f, throughColour[3] = {0, 0, 0};   // light from the other side: how much, and its colour
    bool throughPicture = false;   // that colour is the surface's own (a picture is wired to it)
    float sheen = 0.0f, sheenRoughness = 0.5f, sheenColour[3] = {0, 0, 0};
    bool microfiber = true;   // (a Sheen shader's other model, Ashikhmin's, is drawn as the PBR node's sheen)
    float edge[3] = {1, 1, 1}, anisotropy = 0.0f, rotation = 0.0f;   // a Metallic shader's
    float toon[4] = {0, 0, 0, 0};   // a Toon shader's (MaterialInfo::toon)
    float hair[12] = {0};           // a Hair shader's (MaterialInfo::hair)
};

// the parts of a mix which are not painted: their shares are worked out from a plain factor (a painted one counts as half)
void MixLayers(Leaf& leaf, const Leaf& a, const Leaf& b, float t, bool add) {
    const float wa = add ? 1.0f : 1.0f - t, wb = add ? 1.0f : t;
    leaf.front = add ? (std::max)(a.front, b.front) : a.front * wa + b.front * wb;
    const float ta = a.through * wa, tb = b.through * wb, sa = a.sheen * wa, sb = b.sheen * wb;
    leaf.through = (std::min)(ta + tb, 1.0f);
    leaf.sheen = (std::min)(sa + sb, 1.0f);
    leaf.microfiber = (sa <= 0 || a.microfiber) && (sb <= 0 || b.microfiber);
    for (int k = 0; k < 3; ++k) {
        if (ta + tb > 0) leaf.throughColour[k] = (a.throughColour[k] * ta + b.throughColour[k] * tb) / (ta + tb);
        if (sa + sb > 0) leaf.sheenColour[k] = (a.sheenColour[k] * sa + b.sheenColour[k] * sb) / (sa + sb);
    }
    leaf.throughPicture = (ta > 0 && a.throughPicture) || (tb > 0 && b.throughPicture);
    if (sa + sb > 0) leaf.sheenRoughness = (a.sheenRoughness * sa + b.sheenRoughness * sb) / (sa + sb);
    const float ma = a.solid ? a.metallic.value.x * wa : 0.0f, mb = b.solid ? b.metallic.value.x * wb : 0.0f;
    const Leaf& metal = ma >= mb ? a : b;
    for (int k = 0; k < 3; ++k) leaf.edge[k] = metal.edge[k];
    leaf.anisotropy = metal.anisotropy; leaf.rotation = metal.rotation;
    const float shareA = a.toon[0] > 0 ? a.toon[3] * wa : 0.0f, shareB = b.toon[0] > 0 ? b.toon[3] * wb : 0.0f;
    const Leaf& toon = shareA > 0 || shareB <= 0 ? a : b;   // one toon shader's shape for the whole surface
    for (int k = 0; k < 3; ++k) leaf.toon[k] = toon.toon[k];
    leaf.toon[3] = (std::min)(shareA + shareB, 1.0f);
    if (shareA + shareB <= 0) leaf.toon[0] = 0.0f;
    const float hairA = a.hair[0] > 0 ? a.hair[1] * wa : 0.0f, hairB = b.hair[0] > 0 ? b.hair[1] * wb : 0.0f;
    const Leaf& hair = hairA > 0 || hairB <= 0 ? a : b;   // one hair shader's shape for the whole surface
    for (int k = 0; k < 12; ++k) leaf.hair[k] = hair.hair[k];
    leaf.hair[1] = (std::min)(hairA + hairB, 1.0f);
    if (hairA + hairB <= 0) leaf.hair[0] = 0.0f;
}

// A conductor's reflectance from its index of refraction and extinction, at the given cosine
float Conductor(float n, float k, float c) {
    const float s = 1.0f - c * c, t = n * n - k * k - s, ab = std::sqrt(t * t + 4.0f * n * n * k * k), a = std::sqrt((std::max)((ab + t) * 0.5f, 0.0f));
    const float senkrecht = (ab + c * c - 2.0f * a * c) / (ab + c * c + 2.0f * a * c);
    const float parallel = senkrecht * (c * c * ab + s * s - 2.0f * a * c * s) / (c * c * ab + s * s + 2.0f * a * c * s);
    return (senkrecht + parallel) * 0.5f;
}

volgraph::Input Fixed(float x, float y, float z) { volgraph::Input in; in.value = {x, y, z}; return in; }
volgraph::Input Fixed(float v) { return Fixed(v, v, v); }

// a*(1-f) + b*f, or a + b*f (`add`), worked out now when all of them are plain values
volgraph::Input Blend(volgraph::Graph& graph, const volgraph::Input& f, const volgraph::Input& a, const volgraph::Input& b, bool add, std::string& key) {
    if (!add && a.node < 0 && b.node < 0 && a.value.x == b.value.x && a.value.y == b.value.y && a.value.z == b.value.z) return a;
    if (f.node < 0 && a.node < 0 && b.node < 0) {
        const float t = f.value.x;
        return add ? Fixed(a.value.x + b.value.x * t, a.value.y + b.value.y * t, a.value.z + b.value.z * t)
                   : Fixed(a.value.x + (b.value.x - a.value.x) * t, a.value.y + (b.value.y - a.value.y) * t, a.value.z + (b.value.z - a.value.z) * t);
    }
    volgraph::Node n;
    n.kind = volgraph::MixColor;
    n.p[0] = add ? 1.0f : 0.0f;   // Add, Mix
    n.p[1] = 1.0f;
    n.in[0] = f; n.in[1] = a; n.in[2] = b;
    graph.nodes.push_back(n);
    volgraph::Input made;
    made.node = int(graph.nodes.size()) - 1;
    made.output = "result";
    key += add ? "+" : "*";
    return made;
}

bool ReadLeaf(const Shader& shader, VolumeReader& reader, Leaf& leaf, int depth) {
    if (!shader.IsValid() || depth > 8) return false;
    const std::string program = shader.GetProgID().GetAsciiString();
    auto has = [&](const char* part) { return program.find(part) != std::string::npos; };
    reader.key += "[" + program;
    auto number = [&](const wchar_t* name, float without) {
        const Parameter p = shader.GetParameter(name);
        if (p.IsValid() && p.GetSource().IsValid()) return reader.Read(p, without);
        const float v = NumberOf(p, without);
        reader.key += std::to_string(v) + ",";
        return Fixed(v);
    };
    auto colour = [&](const wchar_t* name) { volgraph::Input in = Fixed(0.8f); reader.Colour(shader, name, in); return in; };
    if (has("CyclesMixClosure") || has("CyclesAddClosure")) {
        const bool add = has("CyclesAddClosure");
        Leaf a, b;
        const Parameter first = shader.GetParameter(L"Closure1"), second = shader.GetParameter(L"Closure2");
        const bool one = first.IsValid() && ReadLeaf(ShaderBehind(first.GetSource()), reader, a, depth + 1);
        const bool two = second.IsValid() && ReadLeaf(ShaderBehind(second.GetSource()), reader, b, depth + 1);
        if (!one && !two) return false;
        if (!one || !two) { leaf = one ? a : b; return true; }   // an empty side gives nothing: the other stands for both
        const volgraph::Input f = add ? Fixed(0.5f) : number(L"Fac", 0.5f);
        volgraph::Graph& g = reader.graph;
        leaf.solid = a.solid || b.solid;
        leaf.colour = a.solid && b.solid ? Blend(g, f, a.colour, b.colour, false, reader.key) : a.solid ? a.colour : b.colour;
        const float wa = a.specular * (f.node < 0 ? 1.0f - f.value.x : 0.5f), wb = b.specular * (f.node < 0 ? f.value.x : 0.5f);
        leaf.roughness = a.specular > 0 && b.specular > 0 ? Blend(g, f, a.roughness, b.roughness, false, reader.key)
                       : wa > wb ? a.roughness : wb > 0 ? b.roughness : a.solid ? a.roughness : b.roughness;
        leaf.specular = (std::max)(a.specular, b.specular);
        leaf.metallic = a.solid && b.solid ? Blend(g, f, a.metallic, b.metallic, false, reader.key) : a.solid ? a.metallic : b.metallic;
        leaf.ior = a.solid && (a.transmission > 0 || !b.solid) ? a.ior : b.ior;
        leaf.transmission = a.solid && b.solid ? (a.transmission + b.transmission) * 0.5f : a.solid ? a.transmission : b.transmission;
        leaf.alpha = add ? (a.solid ? a.alpha : b.alpha) : Blend(g, f, a.alpha, b.alpha, false, reader.key);
        // (mixed with Transparent, the other side's light is that of the part that is there: the alpha takes the share once)
        leaf.emission = add ? Blend(g, Fixed(1.0f), a.emission, b.emission, true, reader.key)
                      : a.clear ? b.emission : b.clear ? a.emission : Blend(g, f, a.emission, b.emission, false, reader.key);
        leaf.clear = a.clear && b.clear;
        leaf.normal = a.normal.IsValid() ? a.normal : b.normal;
        MixLayers(leaf, a, b, f.node < 0 ? f.value.x : 0.5f, add);
        return true;
    }
    leaf.colour = Fixed(0.8f); leaf.roughness = Fixed(0.5f); leaf.metallic = Fixed(0.0f); leaf.alpha = Fixed(1.0f); leaf.emission = Fixed(0.0f);
    const Parameter normal = shader.GetParameter(L"Normal");
    if (normal.IsValid() && normal.GetSource().IsValid()) leaf.normal = normal;
    auto times = [&](const volgraph::Input& c, float s) {
        if (c.node < 0) return Fixed(c.value.x * s, c.value.y * s, c.value.z * s);
        if (s == 0.0f) return Fixed(0.0f);
        const volgraph::Input scaled = Blend(reader.graph, Fixed(s), Fixed(0.0f), c, true, reader.key);
        reader.graph.nodes.back().p[1] = 0.0f;   // a strength goes past 1: this factor is not clamped
        return scaled;
    };
    if (has("CyclesPrincipledBSDF")) {
        leaf.colour = colour(L"BaseColor"); leaf.roughness = number(L"Roughness", 0.5f); leaf.metallic = number(L"Metallic", 0.0f); leaf.alpha = number(L"Alpha", 1.0f);
        leaf.specular = 1.0f; leaf.ior = NumberOf(shader.GetParameter(L"IOR"), 1.45f);
        leaf.transmission = NumberOf(shader.GetParameter(shader.GetParameter(L"TransmissionWeight").IsValid() ? L"TransmissionWeight" : L"Transmission"), 0.0f);
        const float strength = NumberOf(shader.GetParameter(L"EmissionStrength"), 1.0f);
        const wchar_t* emitted = shader.GetParameter(L"EmissionColor").IsValid() ? L"EmissionColor" : L"Emission";
        if (shader.GetParameter(emitted).IsValid()) { volgraph::Input c = Fixed(0.0f); reader.Colour(shader, emitted, c); leaf.emission = times(c, strength); }
    } else if (has("CyclesDiffuseBSDF")) { leaf.colour = colour(L"Color"); leaf.roughness = Fixed(1.0f); }
    else if (has("CyclesGlossyBSDF")) { leaf.colour = colour(L"Color"); leaf.roughness = number(L"Roughness", 0.5f); leaf.metallic = Fixed(1.0f); leaf.specular = 1.0f; }
    else if (has("CyclesGlassBSDF") || has("CyclesRefractionBSDF")) {
        leaf.colour = colour(L"Color"); leaf.roughness = number(L"Roughness", 0.0f); leaf.specular = 1.0f; leaf.transmission = 1.0f; leaf.ior = NumberOf(shader.GetParameter(L"IOR"), 1.45f);
    } else if (has("CyclesEmission")) {
        leaf.solid = false; leaf.colour = Fixed(0.0f); leaf.roughness = Fixed(1.0f);
        leaf.emission = times(colour(L"Color"), NumberOf(shader.GetParameter(L"Strength"), 1.0f));
    } else if (has("CyclesRayPortalBSDF")) {
        // A portal sends the ray on from its Position along its Direction (a ray tracing trick a viewport cannot follow): drawn as
        // a see-through surface, which is where the ray goes on when Position is the point hit and Direction is left alone.
        reader.Once("Ray Portal BSDF: drawn see-through; the position and direction it sends the ray on from are not followed");
        leaf.clear = true; leaf.solid = false; leaf.colour = Fixed(0.0f); leaf.alpha = Fixed(0.0f); leaf.roughness = Fixed(1.0f);
    } else if (has("CyclesTransparentBSDF")) { leaf.clear = true; leaf.solid = false; leaf.colour = Fixed(0.0f); leaf.alpha = Fixed(0.0f); leaf.roughness = Fixed(1.0f); }
    else if (has("CyclesMetallicBSDF")) {
        leaf.roughness = number(L"Roughness", 0.5f); leaf.metallic = Fixed(1.0f); leaf.specular = 1.0f;
        leaf.anisotropy = (std::min)((std::max)(NumberOf(shader.GetParameter(L"Anisotropy"), 0.0f), 0.0f), 1.0f);
        leaf.rotation = NumberOf(shader.GetParameter(L"Rotation"), 0.0f);
        if (TextOf(shader.GetParameter(L"fresnel_type"), "f82_tint") == "physical_conductor") {
            const wchar_t* index[3] = {L"ior_x", L"ior_y", L"ior_z"};
            const wchar_t* extinction[3] = {L"extinction_x", L"extinction_y", L"extinction_z"};
            float f0[3];
            for (int k = 0; k < 3; ++k) {
                const float n = NumberOf(shader.GetParameter(index[k]), 1.5f), x = NumberOf(shader.GetParameter(extinction[k]), 3.0f);
                f0[k] = Conductor(n, x, 1.0f);
                const float at = 1.0f / 7.0f, schlick = f0[k] + (1.0f - f0[k]) * std::pow(1.0f - at, 5.0f);
                leaf.edge[k] = Conductor(n, x, at) / schlick;
                reader.key += std::to_string(n) + "," + std::to_string(x) + ",";
            }
            leaf.colour = Fixed(f0[0], f0[1], f0[2]);
        } else {
            leaf.colour = colour(L"BaseColor");
            volgraph::Input tint = Fixed(1.0f); reader.Colour(shader, L"EdgeTint", tint);
            if (tint.node < 0) { leaf.edge[0] = tint.value.x; leaf.edge[1] = tint.value.y; leaf.edge[2] = tint.value.z; }
        }
    } else if (has("CyclesTranslucentBSDF")) {
        const volgraph::Input c = colour(L"Color");
        leaf.front = 0.0f; leaf.through = 1.0f; leaf.roughness = Fixed(1.0f);
        leaf.throughPicture = c.node >= 0;
        leaf.solid = leaf.throughPicture;   // a plain colour stays out of a mix's front colour
        leaf.colour = leaf.throughPicture ? c : Fixed(0.0f);
        if (!leaf.throughPicture) { leaf.throughColour[0] = c.value.x; leaf.throughColour[1] = c.value.y; leaf.throughColour[2] = c.value.z; }
    } else if (has("CyclesSheenBSDF")) {
        const Parameter c = shader.GetParameter(L"Color");
        volgraph::Input in = colour(L"Color");
        if (in.node >= 0) { in = Fixed(0.8f); reader.key += "(a picture as sheen colour is not shown)"; }
        leaf.solid = false; leaf.colour = Fixed(0.0f); leaf.roughness = Fixed(1.0f);
        leaf.front = 0.0f; leaf.microfiber = TextOf(shader.GetParameter(L"distribution"), "microfiber") != "ashikhmin";
        leaf.sheen = 1.0f; leaf.sheenColour[0] = in.value.x; leaf.sheenColour[1] = in.value.y; leaf.sheenColour[2] = in.value.z;
        leaf.sheenRoughness = NumberOf(shader.GetParameter(L"Roughness"), 0.5f);
        reader.key += std::to_string(leaf.sheenRoughness) + ",";
    } else if (has("CyclesToonBSDF")) {
        const bool glossy = TextOf(shader.GetParameter(L"Component"), "Diffuse") == "Glossy";
        leaf.colour = colour(L"Color"); leaf.roughness = Fixed(1.0f);
        if (glossy) { leaf.metallic = Fixed(1.0f); leaf.specular = 1.0f; leaf.front = 0.0f; }   // its light is the lobe's (mesh.frag skips the GGX highlight); the surroundings mirror as a metal's
        const float size = (std::min)((std::max)(NumberOf(shader.GetParameter(L"Size"), 0.5f), 1e-5f), 1.0f), smooth = (std::min)((std::max)(NumberOf(shader.GetParameter(L"Smooth"), 0.5f), 0.0f), 1.0f);
        leaf.toon[0] = glossy ? 2.0f : 1.0f; leaf.toon[1] = size * 1.5707964f; leaf.toon[2] = smooth * 1.5707964f; leaf.toon[3] = 1.0f;
        if (glossy) leaf.roughness = Fixed((std::min)((std::max)(size + smooth, 0.1f), 1.0f));   // the cone's width, for the surroundings' mirror image
        reader.key += std::to_string(size) + "," + std::to_string(smooth) + (glossy ? "g," : "d,");
    } else if (has("CyclesHairBSDF")) {
        // along a hair's strand (the tube's v direction); lit by the lights only, its surroundings light it as a diffuse surface
        const bool transmission = TextOf(shader.GetParameter(L"Component"), "Reflection") == "Transmission";
        leaf.colour = colour(L"Color"); leaf.roughness = Fixed(1.0f);
        const auto unit = [](float v) { return (std::min)((std::max)(v, 0.001f), 1.0f); };
        const float offset = NumberOf(shader.GetParameter(L"Offset"), 0.0f), u = unit(NumberOf(shader.GetParameter(L"RoughnessU"), 0.1f)), v = unit(NumberOf(shader.GetParameter(L"RoughnessV"), 1.0f));
        leaf.hair[0] = transmission ? 2.0f : 1.0f; leaf.hair[1] = 1.0f; leaf.hair[2] = -offset; leaf.hair[4] = u; leaf.hair[5] = v;
        reader.key += "hair" + std::to_string(leaf.hair[0]) + "," + std::to_string(offset) + "," + std::to_string(u) + "," + std::to_string(v) + ",";
    } else if (has("CyclesPrincipledHairBSDF")) {
        // Chiang's model (bsdf_principled_hair_chiang.h); the Huang model is drawn as that one
        const auto number = [&](const wchar_t* name, float fallback) { return NumberOf(shader.GetParameter(name), fallback); };
        const auto rgb = [&](const wchar_t* name, float out[3], float fallback) {
            volgraph::Input in = Fixed(fallback);
            reader.Colour(shader, name, in);
            if (in.node >= 0) { reader.Once("Principled Hair BSDF: a picture on a colour is not shown; its value is used"); out[0] = out[1] = out[2] = fallback; }
            else { out[0] = in.value.x; out[1] = in.value.y; out[2] = in.value.z; }
        };
        const std::string how = TextOf(shader.GetParameter(L"Parametrization"), "direct_coloring");
        const float roughness = (std::min)((std::max)(number(L"Roughness", 0.3f), 0.0f), 1.0f), radial = (std::min)((std::max)(number(L"RadialRoughness", 0.3f), 0.0f), 1.0f);
        const auto scale = [](float x) { return (((((0.245f * x) + 5.574f) * x - 10.73f) * x + 2.532f) * x - 0.215f) * x + 5.969f; };
        const auto fromReflectance = [&](const float c[3], float sigma[3]) {
            for (int k = 0; k < 3; ++k) { const float s = std::log((std::max)(c[k], 0.0f)) / scale(radial); sigma[k] = s * s; }
        };
        float sigma[3] = {0, 0, 0};
        if (how == "absorption_coefficient") {
            sigma[0] = number(L"AbsorptionCoefficientX", 0.245531f); sigma[1] = number(L"AbsorptionCoefficientY", 0.52f); sigma[2] = number(L"AbsorptionCoefficientZ", 1.365f);
        } else if (how == "melanin_concentration") {
            float melanin = (std::min)((std::max)(number(L"Melanin", 0.8f), 0.0f), 1.0f);
            const float redness = number(L"MelaninRedness", 1.0f);
            melanin = -std::log((std::max)(1.0f - melanin, 0.0001f));
            const float eu = melanin * (1.0f - redness), pheo = melanin * redness;
            const float euColour[3] = {0.506f, 0.841f, 1.653f}, pheoColour[3] = {0.343f, 0.733f, 1.924f};
            float tint[3], tinted[3];
            rgb(L"Tint", tint, 1.0f);
            fromReflectance(tint, tinted);
            for (int k = 0; k < 3; ++k) sigma[k] = eu * euColour[k] + pheo * pheoColour[k] + tinted[k];
        } else {
            float c[3];
            rgb(L"Color", c, 0.0f);
            fromReflectance(c, sigma);
        }
        const float coat = (std::min)((std::max)(number(L"Coat", 0.0f), 0.0f), 1.0f);
        const float eta = (std::max)(number(L"IOR", 1.55f), 1.0001f), alpha = number(L"Offset", 2.0f) * 0.017453292f;
        // the setup of ChiangHairBSDF
        float v = (std::min)((std::max)(roughness, 0.001f), 1.0f), s = (std::min)((std::max)(radial, 0.001f), 1.0f);
        float m0 = (std::min)((std::max)((1.0f - coat) * v, 0.001f), 1.0f);
        v = std::pow(0.726f * v + 0.812f * v * v + 3.700f * std::pow(v, 20.0f), 2.0f);
        s = (0.265f * s + 1.194f * s * s + 5.372f * std::pow(s, 22.0f)) * 0.62665707f;
        m0 = std::pow(0.726f * m0 + 0.812f * m0 * m0 + 3.700f * std::pow(m0, 20.0f), 2.0f);
        leaf.hair[0] = 3.0f; leaf.hair[1] = 1.0f; leaf.hair[2] = -alpha; leaf.hair[3] = eta;
        leaf.hair[4] = v; leaf.hair[5] = s; leaf.hair[6] = m0;
        for (int k = 0; k < 3; ++k) leaf.hair[8 + k] = sigma[k];
        // what the surroundings see: Cycles' own albedo estimate
        const float lit = scale(v);
        leaf.colour = Fixed(std::exp(-std::sqrt(sigma[0]) * lit), std::exp(-std::sqrt(sigma[1]) * lit), std::exp(-std::sqrt(sigma[2]) * lit));
        leaf.roughness = Fixed(1.0f);
        reader.key += "phair" + std::to_string(v) + "," + std::to_string(s) + "," + std::to_string(m0) + "," + std::to_string(alpha) + "," + std::to_string(eta) + "," + std::to_string(sigma[0]) + "," + std::to_string(sigma[1]) + "," + std::to_string(sigma[2]) + ",";
    } else if (has("CyclesHoldout")) { leaf.front = 0.0f; leaf.solid = false; leaf.colour = Fixed(0.0f); leaf.roughness = Fixed(1.0f); }
    else return false;
    return true;
}

// A Mix or Add shader, or a Diffuse, Glossy, Emission or Transparent shader on its own: one surface of the mixed values.
bool ClosureOf(const Shader& surface, MaterialInfo& info, std::string& text) {
    const std::string program = surface.GetProgID().GetAsciiString();
    bool ours = false;
    for (const char* part : {"CyclesMixClosure", "CyclesAddClosure", "CyclesDiffuseBSDF", "CyclesGlossyBSDF", "CyclesEmission", "CyclesTransparentBSDF",
                             "CyclesMetallicBSDF", "CyclesTranslucentBSDF", "CyclesSheenBSDF", "CyclesToonBSDF", "CyclesRayPortalBSDF", "CyclesHairBSDF", "CyclesPrincipledHairBSDF", "CyclesHoldout"})
        ours = ours || program.find(part) != std::string::npos;
    if (!ours) return false;
    auto paint = std::make_shared<SurfacePaint>();
    VolumeReader reader{paint->graph, {}, {}, 0};
    Leaf leaf;
    if (!ReadLeaf(surface, reader, leaf, 0)) { Warn(text, "the shaders mixed here are not read"); return false; }
    info.pbr = true;
    info.ior = leaf.ior;
    info.transmission = leaf.transmission;
    const float at = ((std::max)(info.ior, 1.0f) - 1.0f) / ((std::max)(info.ior, 1.0f) + 1.0f);
    info.specularBias = leaf.specular > 0.0f ? at * at / 0.04f - 1.0f : -1.0f;
    const auto unit = [](float v) { return (std::min)((std::max)(v, 0.0f), 1.0f); };
    info.diffuseShare = unit(leaf.front);
    for (int k = 0; k < 3; ++k) {
        info.edgeTint[k] = unit(leaf.edge[k]);
        info.translucent[k] = leaf.throughPicture ? 0.0f : unit(leaf.throughColour[k]) * leaf.through;
        info.sheenTint[k] = unit(leaf.sheenColour[k]);
    }
    info.translucent[3] = leaf.throughPicture ? leaf.through : 0.0f;
    info.sheen = leaf.sheen; info.sheenRoughness = leaf.sheenRoughness;
    info.sheenKind = leaf.microfiber ? 2 : 0;
    std::memcpy(info.toon, leaf.toon, sizeof info.toon);
    std::memcpy(info.hair, leaf.hair, sizeof info.hair);
    info.anisotropy = leaf.anisotropy; info.anisotropyRotation = leaf.rotation;
    const auto plain = [](const volgraph::Input& in) { return in.node < 0; };
    for (int k = 0; k < 3; ++k) info.color[k] = 1.0f;
    if (plain(leaf.colour)) { const float c[3] = {leaf.colour.value.x, leaf.colour.value.y, leaf.colour.value.z}; for (int k = 0; k < 3; ++k) info.color[k] = Screen((std::max)(c[k], 0.0f)); }
    else { paint->input[PaintColour] = leaf.colour; paint->use[PaintColour] = true; }
    if (plain(leaf.roughness)) info.roughness = leaf.roughness.value.x; else { paint->input[PaintRoughness] = leaf.roughness; paint->use[PaintRoughness] = true; }
    if (plain(leaf.metallic)) info.metallic = leaf.metallic.value.x; else { paint->input[PaintMetallic] = leaf.metallic; paint->use[PaintMetallic] = true; }
    if (plain(leaf.alpha)) { info.alpha = (std::min)((std::max)(leaf.alpha.value.x, 0.0f), 1.0f); if (info.alpha < 0.999f) info.alphaMode = 2; }
    else { paint->input[PaintAlpha] = leaf.alpha; paint->use[PaintAlpha] = true; }
    if (plain(leaf.emission)) { info.emission[0] = leaf.emission.value.x; info.emission[1] = leaf.emission.value.y; info.emission[2] = leaf.emission.value.z; }
    else { info.emission[0] = info.emission[1] = info.emission[2] = 1.0f; paint->input[PaintEmission] = leaf.emission; paint->use[PaintEmission] = true; }
    if (leaf.normal.IsValid()) {
        CRef clip;
        std::string loaded;
        if (FindNormalClip(leaf.normal.GetSource(), false, 0, clip)) { ImageClip2 picture(clip); info.normalMap = LoadClip(picture, true, loaded); }
        if (info.normalMap) { float amount = 1.0f; if (NormalStrength(leaf.normal.GetSource(), 0, amount)) info.normalScale = amount; }
    }
    if (leaf.normal.IsValid() && NormalNodeOn(leaf.normal).IsValid()) paint->use[PaintNormal] = NormalReader(reader, leaf.normal, paint->input[PaintNormal]);
    if (leaf.normal.IsValid() && BumpNodeOn(leaf.normal).IsValid()) {
        paint->input[PaintBump] = BumpReader(reader, leaf.normal, 0);
        paint->use[PaintBump] = paint->input[PaintBump].node >= 0;
    }
    paint->key = reader.key;
    text += "; Cycles shaders shown as one surface";
    WearPaint(surface.GetFullName().GetWideString(), paint, info, text);
    return true;
}

// The pictures of the parts of a mesh whose material is painted on each object: every texel of the UVs gets the place of
// the object it lies on. `data`: the mesh's vertices (position, normal, UV), `indices`: its triangles.
float LinearOf(float v) { return v <= 0.04045f ? (std::max)(v, 0.0f) / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

// A mesh's colour set by name as the render takes it: linear rgb and alpha for each node. False (and black) without one.
bool ColourSet(const CRefArray& sets, const std::string& name, long nodes, std::vector<float>& rgba) {
    rgba.assign(size_t(nodes) * 4, 0.0f);
    for (LONG s = 0; s < sets.GetCount(); ++s) {
        const ClusterProperty property(sets[s]);
        if (name != property.GetName().GetAsciiString()) continue;
        CFloatArray values;
        CBitArray set;
        property.GetValues(values, set);
        const LONG width = property.GetValueSize();
        if (width < 3 || values.GetCount() < nodes * width) return false;
        for (long n = 0; n < nodes; ++n)
            for (int k = 0; k < 4; ++k) {
                const float v = k < width ? values[LONG(n * width + k)] : 1.0f;
                rgba[size_t(n) * 4 + k] = k < 3 ? LinearOf(v) : v;
            }
        return true;
    }
    return false;
}

// Sycles' random number of an object is a hash of its full name and of how many Cycles objects there are once it is added:
// the number of renderable things up to it, in the order Softimage lists the scene's objects (cyc_scene.cpp, cyc_geometry.cpp).
std::map<uint32_t, int> g_exportNumbers;
bool g_exportNumbered = false;
int ExportNumber(const X3DObject& object) {
    if (!g_exportNumbered) {
        g_exportNumbered = true;
        g_exportNumbers.clear();
        const CRefArray all = Application().FindObjects(siX3DObjectID);
        int count = 0;
        for (LONG i = 0; i < all.GetCount(); ++i) {
            const CRef ref(all[i]);
            if (ref.GetClassID() != siX3DObjectID && ref.GetClassID() != siLightID) continue;
            const X3DObject o(ref);
            const Property visibility(o.GetProperties().GetItem(L"visibility"));
            if (visibility.IsValid() && (!bool(visibility.GetParameterValue(L"rendvis")) || bool(visibility.GetParameterValue(L"hidemaster")))) continue;
            const std::string type = o.GetType().GetAsciiString();
            auto has = [&](const wchar_t* property) { return o.GetProperties().GetItem(property).IsValid(); };
            const bool exported = ref.GetClassID() == siLightID || type == "polymsh" || type == "hair" || type == "pointcloud" || type == "VDBPrimitive" || type.compare(0, 6, "cycles") == 0
                                  || (type == "crvlist" && has(L"CyclesCurve")) || (type == "surfmsh" && has(L"CyclesSurface"));
            if (exported) g_exportNumbers[uint32_t(o.GetObjectID())] = ++count;
        }
    }
    const auto found = g_exportNumbers.find(uint32_t(object.GetObjectID()));
    return found == g_exportNumbers.end() ? 0 : found->second;
}

float ObjectRandom(const X3DObject& object) {
    const std::string name = std::string(object.GetFullName().GetAsciiString()) + "_" + std::to_string(ExportNumber(object));
    uint32_t hashed = 0;
    for (const char c : name) hashed = hashed * 37u + uint32_t(int(c));   // Cycles' hash_string
    return volgraph::Hash2ToFloat(hashed, 0);
}

// Sycles hands Cycles the wireframe colour as the object's colour (linear)
void ObjectColour(const X3DObject& object, float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    const Property display(object.GetProperties().GetItem(L"Display"));
    if (!display.IsValid()) return;
    const wchar_t* parts[3] = {L"wirecolorr", L"wirecolorg", L"wirecolorb"};
    for (int k = 0; k < 3; ++k) out[k] = LinearOf(float(double(display.GetParameterValue(parts[k]))));
}

// which of an object's values a painted material reads: what has to be watched for changes (bits: 1 place, 2 number, 4 colour)
int PlaceUse(const volgraph::Graph& graph) {
    int use = 0;
    for (const std::string& name : graph.attributes) {
        if (!OwnName(name)) continue;
        const std::string what = name.substr(1);
        use |= what == "random" ? 2 : what == "color" ? 4 : what == "passid" || what == "pointiness" || what == "island" ? 0 : 1;
    }
    return use;
}

unsigned long long PlaceKey(const X3DObject& object, int use) {
    unsigned long long key = 1469598103934665603ull;
    auto add = [&](float v) { uint32_t bits; memcpy(&bits, &v, 4); key = (key ^ bits) * 1099511628211ull; };
    if (use & 1) {
        const MATH::CMatrix4 m = object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
        for (short r = 0; r < 4; ++r) for (short c = 0; c < 4; ++c) add(float(m.GetValue(r, c)));
    }
    if (use & 2) add(ObjectRandom(object));
    if (use & 4) { float c[3]; ObjectColour(object, c); for (float v : c) add(v); }
    return key;
}

// How pointed a mesh is at each node, as Sycles works it out (from Blender): points at one place count as one; the angle
// between the normal there and the mean direction of its edges, as a share of a half turn, then averaged with the neighbours'.
std::vector<float> Pointiness(const std::vector<float>& data, const CGeometryAccessor& acc) {
    const size_t nodes = data.size() / 8;
    std::vector<uint32_t> one(nodes);
    std::map<std::array<float, 3>, uint32_t> places;
    for (size_t n = 0; n < nodes; ++n) one[n] = places.emplace(std::array<float, 3>{data[n * 8], data[n * 8 + 1], data[n * 8 + 2]}, uint32_t(n)).first->second;
    std::vector<float> normal(nodes * 3, 0.0f), along(nodes * 3, 0.0f), raw(nodes, 0.0f), out(nodes, 0.0f);
    std::vector<int> count(nodes, 0);
    for (size_t n = 0; n < nodes; ++n) for (int k = 0; k < 3; ++k) normal[size_t(one[n]) * 3 + k] += data[n * 8 + 3 + k];
    CLongArray sizes, order;
    acc.GetPolygonVerticesCount(sizes);
    acc.GetNodeIndices(order);
    std::set<std::pair<uint32_t, uint32_t>> edges;
    LONG at = 0;
    for (LONG p = 0; p < sizes.GetCount(); ++p) {
        const LONG size = sizes[p];
        for (LONG c = 0; c < size && at + c < order.GetCount(); ++c) {
            const LONG a = order[at + c], b = order[at + (c + 1) % size];
            if (a < 0 || b < 0 || size_t(a) >= nodes || size_t(b) >= nodes || one[size_t(a)] == one[size_t(b)]) continue;
            edges.insert(std::minmax(one[size_t(a)], one[size_t(b)]));
        }
        at += size;
    }
    for (const auto& edge : edges) {
        float d[3], length = 0.0f;
        for (int k = 0; k < 3; ++k) { d[k] = data[size_t(edge.second) * 8 + k] - data[size_t(edge.first) * 8 + k]; length += d[k] * d[k]; }
        length = std::sqrt(length);
        for (int k = 0; k < 3; ++k) { along[size_t(edge.first) * 3 + k] += d[k] / length; along[size_t(edge.second) * 3 + k] -= d[k] / length; }
        ++count[edge.first]; ++count[edge.second];
    }
    for (size_t n = 0; n < nodes; ++n) {
        if (one[n] != n || !count[n]) continue;
        float length = 0.0f, dot = 0.0f;
        for (int k = 0; k < 3; ++k) length += normal[n * 3 + k] * normal[n * 3 + k];
        length = std::sqrt(length);
        for (int k = 0; k < 3; ++k) dot += length > 0.0f ? normal[n * 3 + k] / length * along[n * 3 + k] / float(count[n]) : 0.0f;
        raw[n] = std::acos((std::min)((std::max)(dot, -1.0f), 1.0f)) / 3.14159265358979f;
    }
    std::vector<float> sum = raw;
    for (const auto& edge : edges) { sum[edge.first] += raw[edge.second]; sum[edge.second] += raw[edge.first]; }
    for (size_t n = 0; n < nodes; ++n) out[n] = sum[one[n]] / float(count[one[n]] + 1);
    return out;
}

// Each node's random number of the piece of mesh it belongs to: a hash of the node the piece's nodes are gathered under
// (Cycles' DisjointSet, joined edge by edge as Sycles does). A subdivided mesh: gathered by its triangles instead.
std::vector<float> Islands(const Entry& e, size_t nodes, const std::vector<uint32_t>& indices) {
    std::vector<size_t> parent(nodes), rank(nodes, 0);
    for (size_t n = 0; n < nodes; ++n) parent[n] = n;
    auto find = [&](size_t x) {
        size_t root = x;
        while (parent[root] != root) root = parent[root];
        while (parent[x] != root) { const size_t up = parent[x]; parent[x] = root; x = up; }
        return root;
    };
    auto join = [&](size_t x, size_t y) {
        if (x >= nodes || y >= nodes) return;
        size_t a = find(x), b = find(y);
        if (a == b) return;
        if (rank[a] < rank[b]) std::swap(a, b);
        parent[b] = a;
        if (rank[a] == rank[b]) ++rank[a];
    };
    if (e.subdivision) {
        for (size_t i = 0; i + 2 < indices.size(); i += 3) { join(indices[i], indices[i + 1]); join(indices[i], indices[i + 2]); }
    } else {
        const PolygonMesh mesh(e.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
        const CEdgeRefArray edges = mesh.GetEdges();
        for (LONG i = 0; i < edges.GetCount(); ++i) {
            const CPolygonNodeRefArray of = Edge(edges[i]).GetNodes();
            for (LONG k = 1; k < of.GetCount(); ++k) join(size_t(PolygonNode(of[0]).GetIndex()), size_t(PolygonNode(of[k]).GetIndex()));
        }
    }
    std::vector<float> out(nodes);
    for (size_t n = 0; n < nodes; ++n) out[n] = volgraph::HashToFloat(uint32_t(find(n)));
    return out;
}

// How much of the sky above each corner is open within a distance, as Cycles' Ambient Occlusion node gives it: rays over the
// hemisphere (evenly spread, cosine weighted) against this mesh alone; the name is "ao:<distance>:<inside>"
std::vector<float> Occlusion(const Entry& e, const std::string& what, const std::vector<float>& data, const std::vector<uint32_t>& indices) {
    const size_t nodes = data.size() / 8;
    float distance = 1.0f;
    bool inside = false;
    { const size_t at = what.find(':', 3); distance = float(atof(what.c_str() + 3)); inside = at != std::string::npos && what[at + 1] == '1'; }
    const MATH::CMatrix4 placed = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
    double size = 1.0;
    for (short r = 0; r < 3; ++r) size *= std::sqrt(placed.GetValue(r, 0) * placed.GetValue(r, 0) + placed.GetValue(r, 1) * placed.GetValue(r, 1) + placed.GetValue(r, 2) * placed.GetValue(r, 2));
    const float reach = distance / (std::cbrt(size) > 1e-9 ? float(std::cbrt(size)) : 1.0f);
    MeshRays rays;
    rays.Build(data, indices);
    constexpr int kRays = 64;
    float directions[kRays][3];   // around +Z
    for (int i = 0; i < kRays; ++i) {
        float bits = 0.0f, f = 0.5f;
        for (unsigned x = unsigned(i); x; x >>= 1, f *= 0.5f) if (x & 1u) bits += f;
        const float u = (float(i) + 0.5f) / float(kRays), phi = 6.28318531f * bits, r = std::sqrt(u);
        directions[i][0] = r * std::cos(phi); directions[i][1] = r * std::sin(phi); directions[i][2] = std::sqrt((std::max)(0.0f, 1.0f - u));
    }
    std::vector<float> out(nodes, 1.0f);
    float extent = 0.0f;
    for (int k = 0; k < 3; ++k) extent = (std::max)(extent, e.high[k] - e.low[k]);
    const float lift = (std::max)(extent, 1e-3f) * 1e-4f;
    auto rows = [&](size_t from, size_t to) {
        for (size_t n = from; n < to; ++n) {
            float N[3] = {data[n * 8 + 3], data[n * 8 + 4], data[n * 8 + 5]};
            const float length = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
            if (length < 1e-9f) continue;
            for (float& c : N) c = c / length * (inside ? -1.0f : 1.0f);
            const float helper[3] = {std::fabs(N[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(N[0]) < 0.9f ? 0.0f : 1.0f, 0.0f};
            float T[3] = {helper[1] * N[2] - helper[2] * N[1], helper[2] * N[0] - helper[0] * N[2], helper[0] * N[1] - helper[1] * N[0]};
            const float tl = std::sqrt(T[0] * T[0] + T[1] * T[1] + T[2] * T[2]);
            for (float& c : T) c /= tl;
            const float B[3] = {N[1] * T[2] - N[2] * T[1], N[2] * T[0] - N[0] * T[2], N[0] * T[1] - N[1] * T[0]};
            const float o[3] = {data[n * 8] + N[0] * lift, data[n * 8 + 1] + N[1] * lift, data[n * 8 + 2] + N[2] * lift};
            int blocked = 0;
            for (int i = 0; i < kRays; ++i) {
                float d[3];
                for (int k = 0; k < 3; ++k) d[k] = T[k] * directions[i][0] + B[k] * directions[i][1] + N[k] * directions[i][2];
                if (rays.Hit(o, d, reach)) ++blocked;
            }
            out[n] = 1.0f - float(blocked) / float(kRays);
        }
    };
    const size_t threads = (std::min)((std::max)(size_t(std::thread::hardware_concurrency()), size_t(1)), size_t(16));
    std::vector<std::thread> pool;
    for (size_t t = 0; t < threads; ++t) pool.emplace_back(rows, nodes * t / threads, nodes * (t + 1) / threads);
    for (std::thread& t : pool) t.join();
    return out;
}

// What a Raycast node asks of an object: rays against its own mesh, the ray and the answer in the world
struct ObjectRays : volgraph::RayCaster {
    MeshRays rays;
    double place[4][3] = {}, back[4][3] = {};   // object to world, and the way back (points as rows: x * m + translation)
    float lift = 0.0f;                          // hits this close to the start are the surface the point is on
    ObjectRays(const Entry& e, const std::vector<float>& data, const std::vector<uint32_t>& indices) {
        rays.Build(data, indices);
        MATH::CMatrix4 m = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4(), inverse = m;
        const bool inverted = inverse.InvertInPlace();
        for (short r = 0; r < 4; ++r) for (short k = 0; k < 3; ++k) { place[r][k] = m.GetValue(r, k); back[r][k] = inverted ? inverse.GetValue(r, k) : (r == k ? 1.0 : 0.0); }
        float extent = 0.0f;
        for (int k = 0; k < 3; ++k) extent = (std::max)(extent, e.high[k] - e.low[k]);
        lift = (std::max)(extent, 1e-3f) * 1e-4f;
    }
    bool Cast(const float position[3], const float direction[3], float length, float& distance, float hit[3], float normal[3]) const override {
        float o[3], d[3];
        for (int k = 0; k < 3; ++k) {
            o[k] = float(position[0] * back[0][k] + position[1] * back[1][k] + position[2] * back[2][k] + back[3][k]);
            d[k] = float(direction[0] * back[0][k] + direction[1] * back[1][k] + direction[2] * back[2][k]);
        }
        const float dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (!(dd > 0.0f)) return false;
        float best = length, smooth[3] = {0, 0, 0};
        bool found = false;
        const float start = lift / std::sqrt(dd);
        rays.Each(o, d, length, [&](const MeshRays::Strike& s) {
            const float t = ((s.p[0] - o[0]) * d[0] + (s.p[1] - o[1]) * d[1] + (s.p[2] - o[2]) * d[2]) / dd;
            if (t < start || t >= best) return;
            best = t; found = true;
            for (int k = 0; k < 3; ++k) smooth[k] = s.n[k];
        });
        if (!found) return false;
        distance = best;
        float w[3], longest = 0.0f;
        for (int k = 0; k < 3; ++k) {
            hit[k] = position[k] + direction[k] * best;
            w[k] = float(smooth[0] * back[k][0] + smooth[1] * back[k][1] + smooth[2] * back[k][2]);   // (the inverse transposed)
            longest += w[k] * w[k];
        }
        longest = std::sqrt(longest);
        const float way = (w[0] * direction[0] + w[1] * direction[1] + w[2] * direction[2]) > 0.0f ? -1.0f : 1.0f;   // facing the ray
        for (int k = 0; k < 3; ++k) normal[k] = longest > 0.0f ? w[k] / longest * way : 0.0f;
        return true;
    }
};

// The values at each node of one of the names an object or its mesh stands behind (r, g, b, a)
void OwnValues(const Entry& e, const std::string& what, const std::vector<float>& data, const std::vector<uint32_t>& indices, const CGeometryAccessor& acc, std::vector<float>& out) {
    const size_t nodes = data.size() / 8;
    out.assign(nodes * 4, 1.0f);
    auto all = [&](float r, float g, float b) { for (size_t n = 0; n < nodes; ++n) { out[n * 4] = r; out[n * 4 + 1] = g; out[n * 4 + 2] = b; } };
    auto each = [&](const std::vector<float>& values) { for (size_t n = 0; n < nodes; ++n) out[n * 4] = out[n * 4 + 1] = out[n * 4 + 2] = values[n]; };
    if (what == "random") { const float v = ObjectRandom(e.object); all(v, v, v); return; }
    if (what == "color") { float c[3]; ObjectColour(e.object, c); all(c[0], c[1], c[2]); return; }
    if (what == "passid") {
        const Property own(e.object.GetProperties().GetItem(L"CyclesMesh"));
        const float v = own.IsValid() ? float(double(own.GetParameterValue(L"pass_id"))) : 0.0f;
        all(v, v, v);
        return;
    }
    if (what == "pointiness" || what.compare(0, 3, "ao:") == 0) {
        unsigned long long key = 1469598103934665603ull;
        for (float v : data) { uint32_t bits; memcpy(&bits, &v, 4); key = (key ^ bits) * 1099511628211ull; }
        for (uint32_t i : indices) key = (key ^ i) * 1099511628211ull;
        if (what[0] == 'a') {   // the object's size changes how far a distance in the scene reaches in its own units
            const MATH::CMatrix4 placed = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
            double size = 1.0;
            for (short r = 0; r < 3; ++r) size *= std::sqrt(placed.GetValue(r, 0) * placed.GetValue(r, 0) + placed.GetValue(r, 1) * placed.GetValue(r, 1) + placed.GetValue(r, 2) * placed.GetValue(r, 2));
            uint32_t bits; const float s = float(std::cbrt(size)); memcpy(&bits, &s, 4);
            if (what[0] == 'a') key = (key ^ bits) * 1099511628211ull;
        }
        auto& kept = e.meshValues[what];
        if (kept.first != key || kept.second.size() != nodes) {
            kept.first = key;
            kept.second = what[0] == 'p' ? Pointiness(data, acc) : Occlusion(e, what, data, indices);
        }
        each(kept.second);
        return;
    }
    if (what == "island") { each(Islands(e, nodes, indices)); return; }
    if (what.compare(0, 3, "uv:") == 0) {   // a UV Map node's own UV set (u, v, 0), in node order like the colour sets
        std::fill(out.begin(), out.end(), 0.0f);
        const std::string name = what.substr(3);
        const CRefArray sets = acc.GetUVs();
        for (LONG s = 0; s < sets.GetCount(); ++s) {
            const ClusterProperty set(sets[s]);
            if (name != set.GetName().GetAsciiString()) continue;
            CFloatArray values;
            CBitArray flags;
            set.GetValues(values, flags);
            const LONG width = set.GetValueSize();
            if (width < 2 || values.GetCount() < LONG(nodes) * width) break;
            for (size_t n = 0; n < nodes; ++n) { out[n * 4] = values[LONG(n * width)]; out[n * 4 + 1] = values[LONG(n * width + 1)]; }
            return;
        }
        ReportOnce(std::string(e.object.GetName().GetAsciiString()) + " has no UV set named " + name + ": a UV Map node reads 0");
        return;
    }
    MATH::CMatrix4 m = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
    if (what.size() == 2 && (what[0] == 'm' || what[0] == 'i') && what[1] >= '0' && what[1] <= '3') {   // a row of the object's matrix (or its inverse)
        MATH::CMatrix4 turn = m;
        if (what[0] == 'i' && !turn.InvertInPlace()) turn.SetIdentity();
        const short row = short(what[1] - '0');
        all(float(turn.GetValue(row, 0)), float(turn.GetValue(row, 1)), float(turn.GetValue(row, 2)));
        return;
    }
    if (what == "location") { all(float(m.GetValue(3, 0)), float(m.GetValue(3, 1)), float(m.GetValue(3, 2))); return; }
    if (what == "position") {
        for (size_t n = 0; n < nodes; ++n)
            for (short k = 0; k < 3; ++k)
                out[n * 4 + k] = float(data[n * 8] * m.GetValue(0, k) + data[n * 8 + 1] * m.GetValue(1, k) + data[n * 8 + 2] * m.GetValue(2, k) + m.GetValue(3, k));
        return;
    }
    // normals: by the inverse transposed; the tangent's place is worked out texel by texel from them
    if (!m.InvertInPlace()) return;
    for (size_t n = 0; n < nodes; ++n) {
        double to[3], length = 0.0;
        for (short k = 0; k < 3; ++k) { to[k] = data[n * 8 + 3] * m.GetValue(k, 0) + data[n * 8 + 4] * m.GetValue(k, 1) + data[n * 8 + 5] * m.GetValue(k, 2); length += to[k] * to[k]; }
        length = length > 0.0 ? std::sqrt(length) : 1.0;
        for (int k = 0; k < 3; ++k) out[n * 4 + k] = float(to[k] / length);
    }
}

void PaintParts(Entry& e, const std::vector<float>& data, const std::vector<uint32_t>& indices, unsigned long long uvs, const CRefArray& colourSets, const CGeometryAccessor& acc) {
    e.placeUse = 0;
    e.painted.resize(e.parts.size());
    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
    for (size_t n = 0; n < data.size() / 8; ++n)
        for (int k = 0; k < 3; ++k) { low[k] = (std::min)(low[k], data[n * 8 + k]); high[k] = (std::max)(high[k], data[n * 8 + k]); }
    for (size_t p = 0; p < e.parts.size(); ++p) {
        const Part& part = e.parts[p];
        PartPaint& made = e.painted[p];
        if (!part.source.IsValid()) continue;
        const Material material(part.source);
        if (!material.IsValid()) continue;
        const MaterialInfo& info = MaterialOf(material);
        if (!info.paint || !info.paint->deep) continue;
        const SurfacePaint& paint = *info.paint;
        const size_t named = paint.graph.attributes.size();
        e.placeUse |= PlaceUse(paint.graph);
        std::vector<std::vector<float>> sets(named);
        unsigned long long values = 1469598103934665603ull;
        int normals = -1, tangents = -1, trueNormals = -1;   // the names whose values are finished texel by texel
        std::vector<int> bevels;   // (Bevel nodes: worked out against the mesh at each texel)
        bool byPlace = false;   // whether any value differs from texel to texel
        std::vector<char> whole(named, 0), island(named, 0);   // the same all over the object, or over each piece: not blended (to the last bit)
        for (size_t a = 0; a < named; ++a) {
            const std::string& name = paint.graph.attributes[a];
            if (OwnName(name)) {
                const std::string what = name.substr(1);
                OwnValues(e, what, data, indices, acc, sets[a]);
                if (what == "normal") normals = int(a);
                if (what.compare(0, 6, "bevel:") == 0) bevels.push_back(int(a));
                if (what == "tangent") tangents = int(a);
                if (what == "truenormal") trueNormals = int(a);
                whole[a] = what == "random" || what == "color" || what == "passid" || what == "location" || (what.size() == 2 && (what[0] == 'm' || what[0] == 'i'));
                island[a] = what == "island";
                byPlace = byPlace || !whole[a];
            } else {
                byPlace = true;
                if (!ColourSet(colourSets, name, long(data.size() / 8), sets[a]) && !name.empty())
                    ReportOnce(std::string(e.object.GetName().GetAsciiString()) + " has no vertex colours named " + name + ": black, as in the render");
            }
            for (float v : sets[a]) { uint32_t bits; memcpy(&bits, &v, 4); values = (values ^ bits) * 1099511628211ull; }
        }
        if (PlaceUse(paint.graph) & 1) values ^= PlaceKey(e.object, 1);
        bool rayed = false;
        for (const volgraph::Node& n : paint.graph.nodes) rayed = rayed || n.kind == volgraph::Raycast;
        if (!bevels.empty() || rayed) { for (float v : data) { uint32_t bits; memcpy(&bits, &v, 4); values = (values ^ bits) * 1099511628211ull; } for (uint32_t i : indices) values = (values ^ i) * 1099511628211ull; }
        const std::string key = PaintKey(paint) + " " + std::to_string(uvs) + " " + std::to_string(values) + " " + std::to_string(part.first) + " " + std::to_string(part.count) + " " + std::to_string(data.size());
        if (made.made == key) continue;
        const int side = PaintSide(paint);
        std::vector<float> at(size_t(side) * side * 3, 0.0f);
        std::vector<float> with(size_t(side) * side * named * 4, 0.0f);   // the colour sets' values at each texel
        std::vector<uint8_t> covered(size_t(side) * side, 0);
        std::vector<float> faceAt(bevels.empty() ? 0 : size_t(side) * side * 3, 0.0f), normalAt(faceAt.size(), 0.0f);   // the triangle's and the interpolated normal, object space
        bool any = false;
        for (uint32_t i = part.first; i + 2 < part.first + part.count && i + 2 < indices.size(); i += 3) {
            const float* v[3];
            bool fine = true;
            for (int c = 0; c < 3; ++c) { fine = fine && size_t(indices[i + c]) * 8 + 8 <= data.size(); if (fine) v[c] = &data[size_t(indices[i + c]) * 8]; }
            if (!fine) continue;
            float x[3], y[3];
            for (int c = 0; c < 3; ++c) { x[c] = v[c][6] * side - 0.5f; y[c] = v[c][7] * side - 0.5f; }
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            if (std::fabs(area) < 1e-6f) continue;
            any = true;
            float face[3] = {0, 0, 0};   // the triangle's own normal, the mean of its corners' side of it
            if (trueNormals >= 0) {
                float a[3], b[3], length = 0.0f, side3 = 0.0f;
                for (int k = 0; k < 3; ++k) { a[k] = v[1][k] - v[0][k]; b[k] = v[2][k] - v[0][k]; }
                face[0] = a[1] * b[2] - a[2] * b[1]; face[1] = a[2] * b[0] - a[0] * b[2]; face[2] = a[0] * b[1] - a[1] * b[0];
                for (int k = 0; k < 3; ++k) side3 += face[k] * (v[0][3 + k] + v[1][3 + k] + v[2][3 + k]);
                MATH::CMatrix4 m = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
                const float way = side3 < 0.0f ? -1.0f : 1.0f;
                if (m.InvertInPlace()) {
                    float to[3];
                    for (short k = 0; k < 3; ++k) to[k] = float(face[0] * m.GetValue(k, 0) + face[1] * m.GetValue(k, 1) + face[2] * m.GetValue(k, 2)) * way;
                    for (int k = 0; k < 3; ++k) { face[k] = to[k]; length += to[k] * to[k]; }
                    for (float& c : face) c /= length > 0.0f ? std::sqrt(length) : 1.0f;
                }
            }
            float flat[3] = {0, 0, 0};
            if (!bevels.empty()) {
                float a[3], b[3], side3 = 0.0f;
                for (int k = 0; k < 3; ++k) { a[k] = v[1][k] - v[0][k]; b[k] = v[2][k] - v[0][k]; }
                flat[0] = a[1] * b[2] - a[2] * b[1]; flat[1] = a[2] * b[0] - a[0] * b[2]; flat[2] = a[0] * b[1] - a[1] * b[0];
                for (int k = 0; k < 3; ++k) side3 += flat[k] * (v[0][3 + k] + v[1][3 + k] + v[2][3 + k]);
                const float length = std::sqrt(flat[0] * flat[0] + flat[1] * flat[1] + flat[2] * flat[2]);
                for (float& c : flat) c = length > 0.0f ? c / length * (side3 < 0.0f ? -1.0f : 1.0f) : c;
            }
            const int left = int(std::floor((std::min)({x[0], x[1], x[2]}))), right = (std::min)(int(std::ceil((std::max)({x[0], x[1], x[2]}))), left + side);
            const int bottom = int(std::floor((std::min)({y[0], y[1], y[2]}))), top = (std::min)(int(std::ceil((std::max)({y[0], y[1], y[2]}))), bottom + side);
            for (int py = bottom; py <= top; ++py)
                for (int px = left; px <= right; ++px) {
                    const float w1 = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) / area;
                    const float w2 = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) / area;
                    const float w0 = 1.0f - w1 - w2;
                    if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                    const size_t texel = size_t(((py % side) + side) % side) * side + size_t(((px % side) + side) % side);
                    for (int k = 0; k < 3; ++k) at[texel * 3 + k] = w0 * v[0][k] + w1 * v[1][k] + w2 * v[2][k];
                    for (size_t a = 0; a < named; ++a)
                        for (int k = 0; k < 4; ++k)
                            with[(texel * named + a) * 4 + k] = w0 * sets[a][size_t(indices[i]) * 4 + k] + w1 * sets[a][size_t(indices[i + 1]) * 4 + k] + w2 * sets[a][size_t(indices[i + 2]) * 4 + k];
                    if (trueNormals >= 0) for (int k = 0; k < 3; ++k) with[(texel * named + size_t(trueNormals)) * 4 + k] = face[k];
                    if (!bevels.empty()) for (int k = 0; k < 3; ++k) { faceAt[texel * 3 + k] = flat[k]; normalAt[texel * 3 + k] = w0 * v[0][3 + k] + w1 * v[1][3 + k] + w2 * v[2][3 + k]; }
                    for (size_t a = 0; a < named; ++a)
                        if (whole[a] || island[a]) for (int k = 0; k < 4; ++k) with[(texel * named + a) * 4 + k] = sets[a][size_t(indices[i]) * 4 + k];
                    covered[texel] = 1;
                }
        }
        if (!any) {   // no UVs: what is the same all over the object can still be shown
            if (byPlace) {   // the material's own pictures stay
                ReportOnce(std::string(e.object.GetName().GetAsciiString()) + " has no UVs: what texture nodes read from its surface cannot be shown on it");
                continue;
            }
            for (size_t t = 0; t < size_t(side) * side; ++t) {
                for (size_t a = 0; a < named; ++a) for (int k = 0; k < 4; ++k) with[(t * named + a) * 4 + k] = sets[a].empty() ? 0.0f : sets[a][k];
                covered[t] = 1;
            }
        }
        for (int pass = 0; pass < 4; ++pass) {   // a few texels past the edges, for the filtering at seams
            std::vector<uint8_t> next = covered;
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x) {
                    const size_t here = size_t(y) * side + x;
                    if (covered[here]) continue;
                    const size_t around[4] = {size_t(y) * side + (x + 1) % side, size_t(y) * side + (x + side - 1) % side, size_t((y + 1) % side) * side + x, size_t((y + side - 1) % side) * side + x};
                    for (size_t from : around)
                        if (covered[from]) {
                            for (int k = 0; k < 3; ++k) at[here * 3 + k] = at[from * 3 + k];
                            for (size_t k = 0; k < faceAt.size() / size_t(side * side) && !faceAt.empty(); ++k) { faceAt[here * 3 + k] = faceAt[from * 3 + k]; normalAt[here * 3 + k] = normalAt[from * 3 + k]; }
                            for (size_t k = 0; k < named * 4; ++k) with[here * named * 4 + k] = with[from * named * 4 + k];
                            next[here] = 1;
                            break;
                        }
                }
            covered.swap(next);
        }
        if (!bevels.empty()) {   // each Bevel node's normal, from rays against the whole mesh around the texel (object space), then into the world
            MeshRays rays;
            rays.Build(data, indices);
            MATH::CMatrix4 placed = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
            double size = 1.0;
            for (short r = 0; r < 3; ++r) size *= std::sqrt(placed.GetValue(r, 0) * placed.GetValue(r, 0) + placed.GetValue(r, 1) * placed.GetValue(r, 1) + placed.GetValue(r, 2) * placed.GetValue(r, 2));
            const float scale = std::cbrt(size) > 1e-9 ? float(std::cbrt(size)) : 1.0f;
            const bool back = placed.InvertInPlace();
            auto unitOf = [](float x[3]) { const float l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]); if (l > 0.0f) for (int k = 0; k < 3; ++k) x[k] /= l; };
            for (int a : bevels) {
                const std::string& name = paint.graph.attributes[size_t(a)];
                const char* args = name.c_str() + 7;   // "\x01bevel:<radius>:<samples>"
                const float radius = float(atof(args)) / scale;
                const char* colon = std::strchr(args, ':');
                const int samples = colon ? (std::max)(atoi(colon + 1), 1) * 8 : 32;   // (the render adds up many; a few more rays each here)
                auto rows = [&](size_t from, size_t to) {
                    for (size_t t = from; t < to; ++t) {
                        if (!covered[t]) continue;
                        float N[3] = {normalAt[t * 3], normalAt[t * 3 + 1], normalAt[t * 3 + 2]}, Ng[3] = {faceAt[t * 3], faceAt[t * 3 + 1], faceAt[t * 3 + 2]}, got[3];
                        unitOf(N); unitOf(Ng);
                        if (Ng[0] == 0.0f && Ng[1] == 0.0f && Ng[2] == 0.0f) continue;
                        bevel::Normal(rays, &at[t * 3], Ng, N, radius, samples, got);
                        float* to = &with[(t * named + size_t(a)) * 4];
                        if (back) {
                            float w[3];
                            for (short k = 0; k < 3; ++k) w[k] = float(got[0] * placed.GetValue(k, 0) + got[1] * placed.GetValue(k, 1) + got[2] * placed.GetValue(k, 2));
                            unitOf(w);
                            for (int k = 0; k < 3; ++k) to[k] = w[k];
                        }
                    }
                };
                const size_t threads = (std::min)((std::max)(size_t(std::thread::hardware_concurrency()), size_t(1)), size_t(16)), all = size_t(side) * side;
                std::vector<std::thread> pool;
                for (size_t t = 0; t < threads; ++t) pool.emplace_back(rows, all * t / threads, all * (t + 1) / threads);
                for (std::thread& t : pool) t.join();
            }
        }
        if (normals >= 0 || tangents >= 0) {
            MATH::CMatrix4 m = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
            const bool placed = m.InvertInPlace();
            auto unit = [](float x[3]) { const float l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]); if (l > 0.0f) for (int k = 0; k < 3; ++k) x[k] /= l; };
            for (size_t t = 0; t < size_t(side) * side; ++t) {
                if (normals >= 0) unit(&with[(t * named + size_t(normals)) * 4]);
                if (tangents < 0 || !placed) continue;
                // Cycles' tangent without one wired: around the object's z axis through 0.5, 0.5 (of its own coordinates)
                float* value = &with[(t * named + size_t(tangents)) * 4];
                float n[3] = {value[0], value[1], value[2]};
                const float around[3] = {-(at[t * 3 + 1] - 0.5f), at[t * 3] - 0.5f, 0.0f};
                float d[3];
                for (short k = 0; k < 3; ++k) d[k] = float(around[0] * m.GetValue(k, 0) + around[1] * m.GetValue(k, 1) + around[2] * m.GetValue(k, 2));
                unit(n); unit(d);
                float side2[3] = {d[1] * n[2] - d[2] * n[1], d[2] * n[0] - d[0] * n[2], d[0] * n[1] - d[1] * n[0]};
                unit(side2);
                value[0] = n[1] * side2[2] - n[2] * side2[1]; value[1] = n[2] * side2[0] - n[0] * side2[2]; value[2] = n[0] * side2[1] - n[1] * side2[0];
            }
        }
        std::string text;
        std::unique_ptr<ObjectRays> caster;
        if (rayed) caster.reset(new ObjectRays(e, data, indices));
        auto here = [&](int x, int y, const float*) {
            volgraph::SetRayCaster(caster.get());   // (this runs on the painting threads)
            Place place{};
            for (int k = 0; k < 3; ++k) { place.o[k] = at[(size_t(y) * side + x) * 3 + k]; place.g[k] = high[k] > low[k] ? (place.o[k] - low[k]) / (high[k] - low[k]) : 0.5f; }
            place.attributes = named ? &with[(size_t(y) * side + x) * named * 4] : nullptr;
            return place;
        };
        float angle[8];
        const float peak = PaintAngles(paint, here, made.angleMap, angle, text);
        for (int slot = 0; slot < kPaintSlots; ++slot) {
            if (!paint.use[slot]) continue;
            const float strength = PaintPicture(paint, slot, here, made.texture[slot], text, peak);
            if (slot == PaintEmission) made.strength = strength;
            if (slot == PaintBump) made.steepest = strength;
        }
        made.made = key;
    }
}

const MaterialInfo& MaterialOfBase(const Material& material);
const MaterialInfo& MaterialOf(const Material& material) {
    const MaterialInfo& found = MaterialOfBase(material);
    if (!found.volumeRead) {
        MaterialInfo& info = const_cast<MaterialInfo&>(found);   // (cached in g_materials, which is not const)
        info.volumeRead = true;
        info.volume = ReadVolume(material);
    }
    return found;
}

// The UV sets the Cycles UV Map nodes behind a shader name (an empty name is the material's own UVs).
void UvMapNames(const CRef& source, int depth, std::set<std::wstring>& names, std::set<ULONG>& seen) {
    const Shader shader = ShaderBehind(source);
    if (!shader.IsValid() || depth > 24 || !seen.insert(ULONG(shader.GetObjectID())).second) return;
    if (IsProgram(shader, "CyclesUVMap")) {
        const Parameter set = shader.GetParameter(L"Attribute");
        names.insert(set.IsValid() ? std::wstring(CString(set.GetValue()).GetWideString()) : std::wstring());
        return;
    }
    CParameterRefArray& params = shader.GetParameters();
    for (LONG i = 0; i < params.GetCount(); ++i) {
        const CRef from = Parameter(params[i]).GetSource();
        if (from.IsValid()) UvMapNames(from, depth + 1, names, seen);
    }
}

// The UVs a material's pictures lie on: its current UV set, or the one set all its UV Map nodes name. (Painted per object,
// each UV Map node reads its own set while painting, on the material's UVs.)
void TakeUvSet(const Material& material, const Shader& surface, MaterialInfo& info) {
    const ClusterProperty set = material.GetCurrentUV();
    if (set.IsValid()) info.uvName = set.GetName().GetWideString();
    if (info.paint && info.paint->deep) return;
    std::set<std::wstring> names;
    std::set<ULONG> seen;
    UvMapNames(surface.GetRef(), 0, names, seen);
    if (names.size() == 1 && !names.begin()->empty()) info.uvName = *names.begin();
}

const MaterialInfo& MaterialOfBase(const Material& material) {
    const uint32_t id = uint32_t(material.GetObjectID());
    const auto known = g_materials.find(id);
    if (known != g_materials.end()) return known->second;
    MaterialInfo info;
    std::string image;
    g_warnings.clear();
    DisplacementOf(material, info, image);
    const Shader surface = SurfaceShader(material);
    const std::string program = surface.IsValid() ? surface.GetProgID().GetAsciiString() : "";
    const CyclesKind kind = CyclesKindOf(program);
    if (surface.IsValid() && ClosureOf(surface, info, image)) {
        TakeUvSet(material, surface, info);
        if (g_reportedMaterials.size() < 40 && g_reportedMaterials.insert(id).second) Report(std::string("material ") + material.GetName().GetAsciiString() + image + "\n", true);
        SayWarnings(material);
        return g_materials[id] = info;
    }
    if (kind != CyclesNone) {
        CyclesOf(surface, kind, info, image);
        TakeUvSet(material, surface, info);
        if (g_reportedMaterials.size() < 40 && g_reportedMaterials.insert(id).second) {
            char values[360];
            snprintf(values, sizeof values, ": Cycles %s colour %.2f %.2f %.2f roughness %.2f metallic %.2f ior %.2f transmission %.2f subsurface %.3f radius %.3f %.3f %.3f emission %.2f %.2f %.2f", kCyclesNames[kind],
                     info.color[0], info.color[1], info.color[2], info.roughness, info.metallic, info.ior, info.transmission, info.subsurface, info.subsurfaceRadius[0], info.subsurfaceRadius[1], info.subsurfaceRadius[2],
                     info.emission[0], info.emission[1], info.emission[2]);
            Report(std::string("material ") + material.GetName().GetAsciiString() + values + image + "\n", true);
        }
        SayWarnings(material);
        return g_materials[id] = info;
    }
    if (surface.IsValid() && std::string(surface.GetProgID().GetAsciiString()).find("XsiVkPBR") != std::string::npos) {
        PbrOf(material, surface, info, image);
        TakeUvSet(material, surface, info);
        if (g_reportedMaterials.size() < 40 && g_reportedMaterials.insert(id).second) {
            char values[320];
            snprintf(values, sizeof values, ": PBR albedo %.2f %.2f %.2f roughness %.2f metallic %.2f depth %.3f emission %.3f %.3f %.3f ior %.2f specular bias %.2f transmission %.2f", info.color[0], info.color[1], info.color[2], info.roughness, info.metallic, info.heightScale,
                     info.emission[0], info.emission[1], info.emission[2], info.ior, info.specularBias, info.transmission);
            Report(std::string("material ") + material.GetName().GetAsciiString() + values + image + "\n", true);
        }
        SayWarnings(material);
        return g_materials[id] = info;
    }
    if (program.find("rh_renderer") != std::string::npos) {
        // the Hair Renderer: Sycles renders it as Cycles' hair reflection (glossy only, tinted by the hair colour), so a
        // tinted metal here; the colours themselves are the hairs' vertex colours (UploadHair)
        info.pbr = true; info.metallic = 1.0f; info.roughness = 0.45f;
        info.color[0] = info.color[1] = info.color[2] = 1.0f;
        if (g_reportedMaterials.size() < 40 && g_reportedMaterials.insert(id).second) Report(std::string("material ") + material.GetName().GetAsciiString() + ": Hair Renderer, as Cycles hair reflection\n", true);
        return g_materials[id] = info;
    }
    const OGLMaterial ogl = material.GetOGLMaterial();
    if (ogl.IsValid()) {
        CColor c = ogl.GetDiffuse();
        if (ogl.GetShadingModel() == siShadingModelConstant) {
            info.color[3] = 0.0f;
            if (c.r + c.g + c.b <= 0.0f) c = ogl.GetAmbient();
        }
        info.color[0] = float(c.r); info.color[1] = float(c.g); info.color[2] = float(c.b);
    }
    // the Constant shader (sib_matte) takes no light; XSI's OpenGL translation does not say so
    if (program.find("sib_matte") != std::string::npos) { info.color[3] = 0.0f; PlainColour(surface, L"color", info.color); }
    std::string gloss;
    if (ogl.IsValid()) SpecularOf(material, ogl, info, gloss);
    std::set<std::wstring> notColour;
    CParameterRefArray& ports = material.GetParameters();
    for (LONG i = 0; i < ports.GetCount(); ++i) {
        const Parameter port(ports[i]);
        CRef found;
        if (std::string(port.GetScriptName().GetAsciiString()) == "normal" && FindNormalClip(port.GetSource(), false, 0, found))
            notColour.insert(ImageClip2(found).GetFileName().GetWideString());
    }
    std::string bumps;
    bool added = false;
    info.normalMap = NormalMapOf(material, bumps, &added);
    if (info.normalMap && added) info.bumpSlope = -3.0f;
    std::string extra;
    if (!info.normalMap && info.color[3] > 0.5f) BumpOf(material, info, notColour, extra);
    ColourNormalOf(material, info, notColour, extra);
    if (info.color[3] > 0.5f) BumpedColoursOf(material, info);
    info.ior = 1.0f;   // (XSI's materials do not bend what is seen through them unless their index says so)
    if (info.color[3] > 0.5f) TransparencyOf(material, info, notColour, extra);
    if (info.color[3] > 0.5f) ReflectionOf(material, info, notColour, extra);
    info.texture = ColourTextureOf(material, notColour, image);
    if (info.texture) info.color[0] = info.color[1] = info.color[2] = 1.0f;
    XsiColourOf(material, info, image);
    if (!extra.empty()) Report(std::string("material ") + material.GetName().GetAsciiString() + ": " + extra + "\n", true);
    const ClusterProperty uv = material.GetCurrentUV();
    if (uv.IsValid()) info.uvName = uv.GetName().GetWideString();
    if (g_reportedMaterials.size() < 40 && g_reportedMaterials.insert(id).second) {
        char colour[200];
        snprintf(colour, sizeof colour, "colour %.2f %.2f %.2f%s, specular %.2f %.2f %.2f exponent %.1f", info.color[0], info.color[1], info.color[2], info.color[3] > 0.5f ? "" : " constant",
                 info.specular[0], info.specular[1], info.specular[2], info.shininess);
        Report(std::string("material ") + material.GetName().GetAsciiString() + ": " + colour + (image.empty() ? ", no image" : ", " + image) + (bumps.empty() ? "" : "; normal map " + bumps) + (gloss.empty() ? "" : "; specular map " + gloss) + "\n", true);
    }
    return g_materials[id] = info;
}

Parameter VisibilityOf(const X3DObject& o) {
    const Property vis(o.GetProperties().GetItem(L"Visibility"));
    return vis.IsValid() ? Parameter(vis.GetParameters().GetItem(L"viewvis")) : Parameter();
}

bool IsVisible(const Parameter& p) {
    if (!p.IsValid()) return true;
    const CValue v = p.GetValue();
    return v.IsEmpty() || bool(v);
}

Parameter HideMasterOf(const X3DObject& o) {
    const Property vis(o.GetProperties().GetItem(L"Visibility"));
    return vis.IsValid() ? Parameter(vis.GetParameters().GetItem(L"hidemaster")) : Parameter();
}

// Whether the object itself is drawn: its view visibility, and not hidden as part of a model that is instanced.
bool SelfVisible(uint32_t id, const Entry& e) {
    if (!IsVisible(e.visibility)) return false;
    return !(g_inModels.count(id) && e.hideMaster.IsValid() && bool(e.hideMaster.GetValue()));
}

Other OtherOf(const X3DObject& o) {
    Other other{o, VisibilityOf(o), false};
    other.visible = IsVisible(other.visibility);
    other.background = o.GetType() == L"cyclesBackground";
    const Property vis(o.GetProperties().GetItem(L"Visibility"));
    if (vis.IsValid()) other.renderVisibility = Parameter(vis.GetParameters().GetItem(L"rendvis"));
    return other;
}

// Goes through everything an instance shows. An object is shown when it is visible itself and the instance is.
// `place` is null when only the list of meshes is wanted. `lamp` gets the model's lights: whether one shines
// depends on its own settings as for any light, so only the instance's visibility is looked at here.
struct NoLamp { void operator()(const Other&, const Placed*) const {} };
template <class Visit, class Lamp = NoLamp>
void WalkInstance(const Instance& instance, const Placed* place, int depth, const Visit& visit, const Lamp& lamp = Lamp()) {
    const auto found = g_models.find(instance.model);
    if (depth > 8 || found == g_models.end() || !found->second.object.IsValid()) return;
    const Model_& model = found->second;
    MATH::CTransformation origin;
    if (place) origin = model.object.GetKinematics().GetGlobal().GetTransform();
    auto within = [&](const X3DObject& object, uint32_t id) {
        const auto setting = model.scaling.find(id);
        const bool softimage = setting == model.scaling.end() || setting->second.softimage;
        return PlacedWithin(object.GetKinematics().GetGlobal().GetTransform(), softimage, origin, *place);
    };
    for (uint32_t id : model.meshes) {
        const auto entry = g_meshes.find(id);
        if (entry == g_meshes.end() || !entry->second.object.IsValid() || !entry->second.viewVisible) continue;
        if (place) { const Placed at = within(entry->second.object, id); visit(id, &at); }
        else visit(id, nullptr);
    }
    for (const auto& member : model.instances) {
        const auto inner = g_instances.find(member.first);
        if (inner == g_instances.end() || !member.second.IsValid() || !inner->second.visible) continue;
        if (place) { const Placed at = within(member.second, member.first); WalkInstance(inner->second, &at, depth + 1, visit, lamp); }
        else WalkInstance(inner->second, nullptr, depth + 1, visit, lamp);
    }
    if (!place) return;
    for (const auto& member : model.lights) {
        if (!member.second.object.IsValid()) continue;
        const Placed at = within(member.second.object, member.first);
        lamp(member.second, &at);
    }
}

// Which meshes are to be kept current although they may not be drawn themselves.
void MarkInstanced() {
    for (auto& m : g_meshes) { m.second.instanced = false; m.second.viewVisible = IsVisible(m.second.visibility); }
    for (const auto& m : g_meshes) {   // what ICE instances show is kept current too, a hidden object included (as Sycles renders it)
        if (m.second.copies.empty() || !IsVisible(m.second.visibility)) continue;
        for (const auto& master : m.second.masters)
            for (uint32_t id : master.second.members) { const auto found = g_meshes.find(id); if (found != g_meshes.end()) found->second.instanced = true; }
    }
    for (auto& i : g_instances) i.second.visible = IsVisible(i.second.visibility);
    for (auto& m : g_models)
        for (auto& s : m.second.scaling) s.second.softimage = !s.second.parameter.IsValid() || bool(s.second.parameter.GetValue());
    for (const auto& i : g_instances) {
        if (!i.second.object.IsValid() || !i.second.visible) continue;
        WalkInstance(i.second, nullptr, 0, [](uint32_t id, const Placed*) { g_meshes[id].instanced = true; });
    }
}

// The instances among the scene's objects, and what their models hold.
void ListInstances(const CRefArray& all) {
    g_models.clear(); g_instances.clear(); g_inModels.clear();
    for (LONG i = 0; i < all.GetCount(); ++i) {
        const X3DObject o(all[i]);
        if (!o.IsValid() || o.GetType() != L"#model") continue;
        const Model model(o.GetRef());
        if (model.GetModelKind() != siModelKind_Instance) continue;
        const Model master = model.GetInstanceMaster();
        if (!master.IsValid()) continue;
        Instance instance;
        instance.object = o;
        instance.visibility = VisibilityOf(o);
        instance.model = uint32_t(master.GetObjectID());
        g_instances[uint32_t(o.GetObjectID())] = instance;
        g_models[instance.model].object = X3DObject(master.GetRef());
    }
    for (auto& m : g_models) {
        const CRefArray members = m.second.object.FindChildren2(L"", L"", CStringArray(), true);
        g_inModels.insert(m.first);
        for (LONG i = 0; i < members.GetCount(); ++i) {
            const X3DObject o(members[i]);
            if (!o.IsValid()) continue;
            const uint32_t id = uint32_t(o.GetObjectID());
            g_inModels.insert(id);
            const bool mesh = IsMeshObject(o), instance = g_instances.count(id) != 0;
            const bool lamp = !mesh && !instance && (Light(o.GetRef()).IsValid() || std::wstring(o.GetType().GetWideString()).rfind(L"cycles", 0) == 0);
            if (!mesh && !instance && !lamp) continue;
            m.second.scaling[id].parameter = Parameter(o.GetKinematics().GetLocal().GetParameters().GetItem(L"siscaling"));
            if (mesh) m.second.meshes.push_back(id);
            else if (instance) m.second.instances.push_back({id, o});
            else m.second.lights.push_back({id, OtherOf(o)});
        }
    }
}

std::set<uint32_t> g_lastObjects;   // the objects last selected as whole objects: component tools work on these

// A selected point, edge or polygon comes as a plain reference named like "model.cube.pnt[6]", with no parent to
// follow: the object is the mirrored one whose full name the text starts with (the longest, if several do).
bool ObjectOfComponent(const CString& text, X3DObject& found, uint32_t& id) {
    const std::wstring name(text.GetWideString());
    size_t best = 0;
    auto consider = [&](const X3DObject& o) {
        if (!o.IsValid()) return;
        const std::wstring prefix = std::wstring(o.GetFullName().GetWideString()) + L".";
        if (prefix.size() > best && name.compare(0, prefix.size(), prefix) == 0) { best = prefix.size(); found = o; id = uint32_t(o.GetObjectID()); }
    };
    for (const auto& m : g_meshes) consider(m.second.object);
    for (const Other& o : g_others) consider(o.object);
    return best != 0;
}

// The 3D objects being worked on: those behind the current selection (a selected point or cluster counts for its
// object) and, under a component filter, the objects last selected, which stay in edit with nothing selected.
std::set<uint32_t> SelectedObjects(CRefArray* refs) {
    std::set<uint32_t> out, whole;
    auto add = [&](const X3DObject& o, uint32_t id) { if (out.insert(id).second && refs) refs->Add(o.GetRef()); };
    Selection sel = Application().GetSelection();
    for (LONG i = 0; i < sel.GetCount(); ++i) {
        CRef r = sel[i];
        bool resolved = false;
        for (int up = 0; up < 4 && r.IsValid() && !resolved; ++up) {
            const X3DObject o(r);
            if (o.IsValid()) {
                add(o, uint32_t(o.GetObjectID()));
                if (up == 0) whole.insert(uint32_t(o.GetObjectID()));
                resolved = true;
            } else {
                r = SIObject(r).GetParent();
            }
        }
        if (!resolved) {
            X3DObject o;
            uint32_t id = 0;
            if (ObjectOfComponent(sel[i].GetAsText(), o, id)) add(o, id);
        }
    }
    std::wstring filter(sel.GetFilter().GetName().GetWideString());
    for (wchar_t& c : filter) c = wchar_t(towlower(c));
    if (filter.find(L"object") != std::wstring::npos) {
        if (!whole.empty()) g_lastObjects = whole;
        else if (sel.GetCount() == 0) g_lastObjects.clear();
    } else {
        for (uint32_t id : g_lastObjects) {
            const auto m = g_meshes.find(id);
            if (m != g_meshes.end() && m->second.object.IsValid()) add(m->second.object, id);
        }
    }
    return out;
}

unsigned long long Hash(const CDoubleArray& values) {
    unsigned long long h = 1469598103934665603ull;
    for (LONG i = 0; i < values.GetCount(); ++i) { const double v = values[i]; unsigned long long bits; std::memcpy(&bits, &v, 8); h = (h ^ bits) * 1099511628211ull; }
    return h;
}

const unsigned long long kUvSeed = 1469598103934665603ull;
void Mix(unsigned long long& h, const CFloatArray& values) {
    for (LONG i = 0; i < values.GetCount(); ++i) { const float v = values[i]; uint32_t bits; std::memcpy(&bits, &v, 4); h = (h ^ bits) * 1099511628211ull; }
}

unsigned long long HashFloats(const CFloatArray& values) {
    unsigned long long h = kUvSeed;
    Mix(h, values);
    return h;
}

// The level the viewports show (Geometry Approximation, which may be inherited; numpad + and - change it).
long SubdivisionOf(const X3DObject& o) {
    CRef found;
    found.Set(o.GetFullName() + L".geomapprox");
    const Property approximation(found);
    if (!approximation.IsValid()) return 0;
    const CValue level = approximation.GetParameterValue(L"gapproxmosl");
    return level.IsEmpty() ? 0 : (std::min)((std::max)(long(LONG(level)), 0l), 6l);
}

// How often to split a mesh that Cycles displaces: as often as Cycles splits each of the mesh's own edges (what its
// CyclesMesh property says, else the render subdivision level), less the viewport's subdivision, which the mesh here
// already has. Without either Cycles moves the mesh's own points only, and so does the viewport.
int CyclesSplits(const X3DObject& o, long shown) {
    long levels = 0;
    CRef found;
    found.Set(o.GetFullName() + L".geomapprox");
    const Property approximation(found);
    if (approximation.IsValid()) {
        const CValue level = approximation.GetParameterValue(L"gapproxmordrsl");
        if (!level.IsEmpty()) levels = LONG(level);
    }
    const Property mesh(o.GetProperties().GetItem(L"CyclesMesh"));
    if (mesh.IsValid()) {
        const CValue type = mesh.GetParameterValue(L"subdiv_type"), level = mesh.GetParameterValue(L"subdiv_max_level");
        if (!type.IsEmpty() && LONG(type) != 0 && !level.IsEmpty()) levels = LONG(level);
    }
    return int((std::min)((std::max)(levels - shown, 0l), 8l));
}

// A duplicated mesh with user normals (imported FBX files have them) gives wrong normals, many pointing straight up,
// until something has asked for the stored values: XSI does not load them by itself. Asking puts it right.
bool WakeUserNormals(const CGeometryAccessor& acc) {
    const CRefArray stored = acc.GetUserNormals();
    for (LONG k = 0; k < stored.GetCount(); ++k) {
        const ClusterProperty normals(stored[k]);
        if (!normals.IsValid()) continue;
        const CDoubleArray unused = normals.GetElements().GetArray();
        (void)unused;
    }
    return stored.GetCount() > 0;
}

// A NURBS surface: XSI's own tessellation (triangles over tessellated points), smooth normals made here, UVs when XSI gives them.
// It is read whole whenever a point has moved: the tessellation can change with the shape.
bool UploadSurface(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved) {
    const Geometry geom(e.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
    if (!geom.IsValid()) return true;
    const CTriangleRefArray tris(geom.GetTriangles());
    const CLongArray idx = tris.GetIndexArray();
    const MATH::CVector3Array pos = tris.GetPositionArray();
    const LONG corners = idx.GetCount() / 3 * 3;
    if (corners < 3) return true;
    // XSI gives a position for every triangle corner, and a vertex number per corner (shared between triangles).
    const bool perCorner = pos.GetCount() == corners;
    LONG maxVertex = 0;
    for (LONG i = 0; i < corners; ++i) if (idx[i] > maxVertex) maxVertex = idx[i];
    if (!perCorner && pos.GetCount() <= maxVertex) return true;
    CDoubleArray flat;
    flat.Resize(corners * 3);
    for (LONG i = 0; i < corners; ++i) {
        const MATH::CVector3& v = pos[perCorner ? i : idx[i]];
        flat[i * 3] = v.GetX(); flat[i * 3 + 1] = v.GetY(); flat[i * 3 + 2] = v.GetZ();
    }
    const unsigned long long hash = Hash(flat);
    if (onlyIfMoved && !topology && e.uploaded && hash == e.positionsHash && corners == e.nodeCount) return true;

    std::vector<float> data(size_t(corners) * 8, 0.0f);
    for (LONG i = 0; i < corners; ++i) for (int k = 0; k < 3; ++k) data[size_t(i) * 8 + k] = float(flat[i * 3 + k]);
    // Smooth normals are shared by every corner at one position (not only by one vertex number): an open surface, such as
    // a full revolution, has a seam whose two edges hold the same points under different numbers.
    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
    for (LONG i = 0; i < corners; ++i) for (int k = 0; k < 3; ++k) { const float v = data[size_t(i) * 8 + k]; if (v < low[k]) low[k] = v; if (v > high[k]) high[k] = v; }
    const float extent = std::sqrt((high[0] - low[0]) * (high[0] - low[0]) + (high[1] - low[1]) * (high[1] - low[1]) + (high[2] - low[2]) * (high[2] - low[2]));
    double cell = double(extent) * 1e-5;
    if (cell < 1e-9) cell = 1e-9;
    struct Cell { long long x, y, z; bool operator<(const Cell& o) const { return x != o.x ? x < o.x : y != o.y ? y < o.y : z < o.z; } };
    std::map<Cell, int> welded;
    std::vector<int> group(static_cast<size_t>(corners));
    for (LONG i = 0; i < corners; ++i) {
        const Cell c{std::llround(data[size_t(i) * 8] / cell), std::llround(data[size_t(i) * 8 + 1] / cell), std::llround(data[size_t(i) * 8 + 2] / cell)};
        group[size_t(i)] = welded.emplace(c, int(welded.size())).first->second;
    }
    std::vector<float> smooth(welded.size() * 3, 0.0f);   // area-weighted
    for (LONG t = 0; t + 2 < corners; t += 3) {
        const float* a = &data[size_t(t) * 8];
        const float* b = &data[size_t(t + 1) * 8];
        const float* c = &data[size_t(t + 2) * 8];
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        for (int k = 0; k < 3; ++k) for (int j = 0; j < 3; ++j) smooth[size_t(group[size_t(t + k)]) * 3 + j] += n[j];
    }
    for (LONG i = 0; i < corners; ++i) {
        const float* n = &smooth[size_t(group[size_t(i)]) * 3];
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        float* d = &data[size_t(i) * 8 + 3];
        if (len > 1e-20f) { d[0] = n[0] / len; d[1] = n[1] / len; d[2] = n[2] / len; } else { d[0] = 0; d[1] = 1; d[2] = 0; }
    }
    const CUVArray uvs = tris.GetUVArray();
    if (uvs.GetCount() == corners)
        for (LONG i = 0; i < corners; ++i) { data[size_t(i) * 8 + 6] = float(uvs[i].u); data[size_t(i) * 8 + 7] = float(uvs[i].v); }
    std::vector<uint32_t> indices(static_cast<size_t>(corners));
    for (LONG i = 0; i < corners; ++i) indices[size_t(i)] = uint32_t(i);

    e.parts.clear();
    Part part;
    part.first = 0;
    part.count = uint32_t(indices.size());
    const Material material(e.object.GetMaterial());
    if (material.IsValid()) {
        part.material = uint32_t(material.GetObjectID());
        part.source = material.GetRef();
        part.uvName = MaterialOf(material).uvName;
    }
    e.parts.push_back(part);
    e.split.reset();
    e.input.reset();
    e.nodeVertex.assign(size_t(corners), 0);
    e.nodeUvSet.assign(size_t(corners), 0);
    if (!InteropSetMesh(id, data.data(), uint32_t(corners), indices.data(), uint32_t(indices.size()), err)) { e.uploaded = false; return false; }
    e.vertexCount = corners; e.triangleCount = long(corners / 3); e.nodeCount = corners; e.positionsHash = hash; e.uploaded = true;
    return true;
}

// column-major matrices: a times b
void Multiply(const float a[16], const float b[16], float out[16]) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

void Columns(const MATH::CMatrix4& x, float m[16]);

// Splits and moves a displaced mesh (e.input) and gives it to the renderer: on the graphics card where that can be
// done, else on the processor. `topology`: the mesh's triangles may be other ones than last time.
bool SplitMesh(uint32_t id, Entry& e, bool topology, std::string& err) {
    const DisplaceInput& in = *e.input;
    // instances show the mesh in other places than its own: those are split evenly
    DisplaceView view;
    if (g_camera.valid && !e.instanced) {
        float model[16], eye[16];
        Columns(e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4(), model);
        Multiply(g_camera.view, model, eye);
        Multiply(g_camera.projection, eye, view.clip);
        view.height = float(g_camera.height);
        view.on = true;
    }
    const auto began = std::chrono::steady_clock::now();
    auto told = [&](size_t triangles, const char* where) {
        static int lines = 0;
        if (lines >= 40) return;
        ++lines;
        Report(std::string("displaced ") + e.object.GetName().GetAsciiString() + ": " + std::to_string(triangles) + " triangles" + (view.on ? " around the camera" : "") + " on " + where + " in "
               + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()) + " ms\n", true);
    };
    std::string why;
    bool vectors = false;   // (colours of vectors are for the processor only)
    for (const DisplaceRange& r : in.ranges) vectors = vectors || (r.how.on && r.how.vector);
    if (!g_cardFailed && !vectors && InteropCanDisplace(why)) {
        GpuDisplaced done;
        if (InteropDisplaceMesh(id, in.data.data(), uint32_t(in.data.size() / 8), e.baseIndices.data(), uint32_t(e.baseIndices.size()), e.nodeVertex.data(), in.vertices,
                                in.ranges, view, uint32_t(g_displace.budget), in.most, done, why, in.stamp)) {
            e.split = std::make_shared<Subdivision>();
            for (const auto& r : done.ranges) e.split->ranges.push_back({r.first, r.second});
            e.split->nearest = done.nearest;
            e.splitKey.clear();
            e.splitCamera = g_camera.version;
            told(done.triangles, "the graphics card");
            return true;
        }
        g_cardFailed = true;
        e.split.reset();
        Report("displacement on the graphics card failed (" + why + "): the processor does it from now on\n", true);
    }
    std::string key = std::to_string(view.on) + " " + std::to_string(g_displace.budget) + " " + std::to_string(in.most) + " " + std::to_string(in.data.size());
    for (const DisplaceRange& r : in.ranges)
        key += " " + std::to_string(r.first) + "," + std::to_string(r.count) + "," + std::to_string(r.how.on && r.how.scale != 0.0f) + "," + std::to_string(reinterpret_cast<uintptr_t>(r.how.map.get()))
               + "," + std::to_string(reinterpret_cast<uintptr_t>(r.how.mapB.get())) + "," + std::to_string(reinterpret_cast<uintptr_t>(r.how.mask.get()))
               + "," + std::to_string(r.how.tile[0]) + "," + std::to_string(r.how.tile[1]) + "," + std::to_string(r.how.tileB[0]) + "," + std::to_string(r.how.tileB[1]) + (r.how.vector ? ",v" + std::to_string(r.how.space) + "," + std::to_string(r.how.scale) + "," + std::to_string(r.how.midlevel) : std::string());
    bool newTriangles = topology;
    const bool splitting = !e.split || e.splitKey != key || (view.on && e.splitCamera != g_camera.version);
    if (splitting) {
        e.split = std::make_shared<Subdivision>();
        Subdivide(in.data, e.baseIndices, e.nodeVertex, in.vertices, in.ranges, view, g_displace.budget, in.most, *e.split);
        e.splitKey = key;
        newTriangles = true;
    } else if (topology) newTriangles = false;   // the same triangles as are there already
    e.splitCamera = g_camera.version;
    std::vector<float> moved;
    Displace(*e.split, in.data, in.ranges, moved);
    static const uint32_t none = 0;
    const uint32_t* tri = newTriangles || !e.uploaded ? (e.split->indices.empty() ? &none : e.split->indices.data()) : nullptr;
    if (!InteropSetMesh(id, moved.data(), uint32_t(moved.size() / 8), tri, uint32_t(e.split->indices.size()), err)) { e.uploaded = false; e.split.reset(); return false; }
    if (splitting) told(e.split->indices.size() / 3, "the processor");
    return true;
}

// Reads the fully deformed mesh. Triangles are read when `topology` is set or the element counts changed;
// otherwise only positions, normals and UVs are. With `onlyIfMoved` nothing more is done when no point has moved,
// nor, with `watchUvs`, any UV.
bool UploadStrands(uint32_t id, Entry& e, strands::Input& in, unsigned long long hash, bool topology, bool onlyIfMoved, bool colours, const std::string& what, std::string& err,
                   const std::vector<float>* flowing = nullptr);
bool Upload(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved, bool watchUvs);
bool ForgetLater(uint32_t id, Entry& e, std::string& err);
bool MotionAhead(double& frames, double& seconds, double& frame);

// Strands and particles whose points are the same as at the last read: whether their motion blur still holds (else they are built
// again). With motion blur off their later points go now, and nothing is kept for it.
bool KeepsLater(uint32_t id, Entry& e, std::string& err, bool& keeps) {
    keeps = true;
    double ahead = 0.0, seconds = 0.0, frame = 0.0;
    if (!MotionAhead(ahead, seconds, frame)) { e.motion = particles::Motion(); e.laterAhead = e.laterSeconds = 0.0; return ForgetLater(id, e, err); }
    if (ahead != e.laterAhead || seconds != e.laterSeconds) { keeps = false; return true; }   // other motion blur settings
    if (!e.motion.hasLast || e.motion.lastFrame == frame) return true;
    e.motion.Stood(frame);   // another frame and the same points: they stand still now
    return ForgetLater(id, e, err);
}

// Hands the later places of built strands or particles' vertices to the renderer; without them, the renderer's go.
bool SendLater(uint32_t id, Entry& e, const particles::Built& built, double ahead, double seconds, std::string& err) {
    e.laterAhead = ahead; e.laterSeconds = seconds;
    if (built.later.empty() || built.later.size() / 3 != built.vertices.size() / 8) return ForgetLater(id, e, err);
    e.hasLater = true;
    return InteropSetMeshLater(id, built.later.data(), uint32_t(built.later.size() / 3), err);
}

// The particles of a point cloud: each one's place, size, turn, colour and shape from the ICE attributes, made into one mesh.
bool UploadCloud(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved) {
    e.strands = false;
    const Geometry geom(e.object.GetActivePrimitive().GetGeometry());
    if (!geom.IsValid()) { e.cloudNote = "no geometry"; return true; }
    const ICEAttribute positions = geom.GetICEAttributeFromName(L"PointPosition");
    CICEAttributeDataArrayVector3f where;
    if (!positions.IsValid() || !positions.IsDefined() || positions.GetDataArray(where) != CStatus::OK) { e.cloudNote = "no PointPosition"; return true; }
    const ULONG count = where.GetCount();
    auto attribute = [&](const wchar_t* name) { const ICEAttribute a = geom.GetICEAttributeFromName(name); return a.IsValid() && a.IsDefined() ? a : ICEAttribute(); };
    const ICEAttribute sizeAttr = attribute(L"Size"), scaleAttr = attribute(L"Scale"), turnAttr = attribute(L"Orientation"), colourAttr = attribute(L"Color"), shapeAttr = attribute(L"Shape");
    CICEAttributeDataArrayFloat sizes; CICEAttributeDataArrayVector3f scales; CICEAttributeDataArrayRotationf turns; CICEAttributeDataArrayColor4f colours; CICEAttributeDataArrayShape shapes;
    const bool hasSize = sizeAttr.IsValid() && sizeAttr.GetDataArray(sizes) == CStatus::OK, hasScale = scaleAttr.IsValid() && scaleAttr.GetDataArray(scales) == CStatus::OK,
               hasTurn = turnAttr.IsValid() && turnAttr.GetDataArray(turns) == CStatus::OK, hasColour = colourAttr.IsValid() && colourAttr.GetDataArray(colours) == CStatus::OK,
               hasShape = shapeAttr.IsValid() && shapeAttr.GetDataArray(shapes) == CStatus::OK;
    // motion blur: where the particles will be a little later, by their PointVelocity (per second) when they have one
    double ahead = 0.0, seconds = 0.0, frame = 0.0;
    const bool blur = MotionAhead(ahead, seconds, frame);
    const ICEAttribute velocityAttr = blur ? attribute(L"PointVelocity") : ICEAttribute();
    CICEAttributeDataArrayVector3f velocities;
    const bool hasVelocity = velocityAttr.IsValid() && velocityAttr.GetDataArray(velocities) == CStatus::OK && velocities.GetCount() == count;
    bool moving = false;   // ... and some velocity is not 0
    // strands: each particle's strand starts at its position and goes through its StrandPosition array, as thick as its
    // StrandSize there (else its Size); the particle's own shape is then not drawn
    const ICEAttribute strandAttr = attribute(L"StrandPosition");
    CICEAttributeDataArray2DVector3f strandPoints;
    if (strandAttr.IsValid() && strandAttr.GetDataArray2D(strandPoints) == CStatus::OK && strandPoints.GetCount() == count) {
        const ICEAttribute strandSizeAttr = attribute(L"StrandSize");
        CICEAttributeDataArray2DFloat strandSizes;
        const bool hasStrandSize = strandSizeAttr.IsValid() && strandSizeAttr.GetDataArray2D(strandSizes) == CStatus::OK && strandSizes.GetCount() == count;
        strands::Input in;
        std::vector<float> flowing;   // each point a little later, carried by its particle's velocity
        unsigned long long hash = 1469598103934665603ull;
        for (ULONG i = 0; i < count; ++i) {
            float step[3] = {0, 0, 0};
            if (hasVelocity) {
                const MATH::CVector3f& v = velocities[i];
                step[0] = float(v.GetX() * seconds); step[1] = float(v.GetY() * seconds); step[2] = float(v.GetZ() * seconds);
                moving = moving || step[0] != 0.0f || step[1] != 0.0f || step[2] != 0.0f;
            }
            CICEAttributeDataArrayVector3f along;
            CICEAttributeDataArrayFloat thick;
            strandPoints.GetSubArray(i, along);
            const bool sized = hasStrandSize && strandSizes.GetSubArray(i, thick) == CStatus::OK;
            const float size = hasSize ? sizes[i] : 0.1f;
            uint8_t colour[4] = {255, 255, 255, 255};
            if (hasColour) {
                MATH::CColor4f c = colours[i];
                auto byte = [](float v) { return uint8_t((std::min)((std::max)(v, 0.0f), 1.0f) * 255.0f + 0.5f); };
                colour[0] = byte(c.GetR()); colour[1] = byte(c.GetG()); colour[2] = byte(c.GetB()); colour[3] = byte(c.GetA());
            }
            auto add = [&](const MATH::CVector3f& p, float r) {
                in.points.insert(in.points.end(), {p.GetX(), p.GetY(), p.GetZ()});
                in.radius.push_back(r);
                in.colours.insert(in.colours.end(), {colour[0], colour[1], colour[2], colour[3]});
                if (hasVelocity) flowing.insert(flowing.end(), {p.GetX() + step[0], p.GetY() + step[1], p.GetZ() + step[2]});
            };
            add(where[i], sized && thick.GetCount() ? thick[0] : size);
            for (ULONG j = 0; j < along.GetCount(); ++j) add(along[j], sized && j < thick.GetCount() ? thick[j] : size);
            in.starts.push_back(uint32_t(in.points.size() / 3));
        }
        auto mix = [&](const void* data, size_t bytes) {
            const unsigned char* b = static_cast<const unsigned char*>(data);
            for (size_t k = 0; k < bytes; ++k) { hash ^= b[k]; hash *= 1099511628211ull; }
        };
        mix(in.points.data(), in.points.size() * 4); mix(in.radius.data(), in.radius.size() * 4); mix(in.colours.data(), in.colours.size()); mix(in.starts.data(), in.starts.size() * 4);
        return UploadStrands(id, e, in, hash, topology, onlyIfMoved, g_vertexColours && hasColour, "strands", err, moving ? &flowing : nullptr);
    }
    std::vector<particles::Particle> list(count);
    unsigned long long hash = 1469598103934665603ull;
    auto mix = [&](const void* data, size_t bytes) {
        const unsigned char* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) { hash ^= b[i]; hash *= 1099511628211ull; }
    };
    std::vector<ParticleCopy> copies;
    std::map<uint32_t, ParticleMaster> masters;
    size_t kept = 0;
    // without a velocity, motion blur goes by how the particles moved since the frame before, matched by their IDs when they have them
    const ICEAttribute idAttr = blur && !hasVelocity ? attribute(L"ID") : ICEAttribute();
    CICEAttributeDataArrayLong ids;
    const bool hasId = idAttr.IsValid() && idAttr.GetDataArray(ids) == CStatus::OK && ids.GetCount() == count;
    std::vector<float> later;      // (3 floats a particle drawn)
    std::vector<uint32_t> keys;
    std::vector<float> copyAt;     // ... and the same for the instances, which move on their own
    std::vector<uint32_t> copyKeys;
    std::vector<MATH::CTransformation> copyPlaces;
    for (ULONG i = 0; i < count; ++i) {
        MATH::CShape shape = hasShape ? MATH::CShape(shapes[i]) : MATH::CShape();
        if (shape.GetType() == siICEShapeReference) {
            // an instance of an object: placed as Sycles places it, scaled by Size times Scale (1: the object's own size),
            // turned by Orientation, at PointPosition, in the cloud's space
            const ULONG master = shape.GetReferenceID();
            const bool branch = shape.IsBranchSelected();
            if (!masters.count(master)) {
                ParticleMaster& m = masters[master];
                const auto known = e.masters.find(master);
                if (known != e.masters.end() && !topology) m = known->second;
                else {
                    m.root = X3DObject(Application().GetObjectFromID(master));
                    if (m.root.IsValid()) {
                        if (g_meshes.count(master) && master != id) m.members.push_back(master);
                        if (branch) {
                            const CRefArray below = m.root.FindChildren2(L"", L"", CStringArray(), true);
                            for (LONG k = 0; k < below.GetCount(); ++k) {
                                const uint32_t child = uint32_t(ProjectItem(below[k]).GetObjectID());
                                if (child != id && child != master && g_meshes.count(child)) m.members.push_back(child);
                            }
                        }
                    }
                }
            }
            // (without a Size attribute Sycles renders none of them: nor does the view)
            const float size = hasSize ? sizes[i] : 0.0f;
            if (size == 0.0f) { mix(&size, sizeof size); continue; }
            MATH::CVector3f scale(1.0f, 1.0f, 1.0f);
            if (hasScale) scale = scales[i];
            MATH::CQuaternionf turn;
            if (hasTurn) turn = MATH::CRotationf(turns[i]).GetQuaternion();
            const MATH::CVector3f& at = where[i];
            MATH::CTransformation place;
            place.SetScalingFromValues(size * scale.GetX(), size * scale.GetY(), size * scale.GetZ());
            place.SetRotationFromQuaternion(MATH::CQuaternion(turn.GetW(), turn.GetX(), turn.GetY(), turn.GetZ()));
            place.SetTranslationFromValues(at.GetX(), at.GetY(), at.GetZ());
            ParticleCopy copy;
            copy.master = master;
            copy.local = copy.later = place.GetMatrix4();
            if (hasVelocity) {   // carried by its velocity (turned as it is now)
                const MATH::CVector3f& v = velocities[i];
                const float step[3] = {float(v.GetX() * seconds), float(v.GetY() * seconds), float(v.GetZ() * seconds)};
                if (step[0] != 0.0f || step[1] != 0.0f || step[2] != 0.0f) {
                    MATH::CTransformation moved = place;
                    moved.SetTranslationFromValues(at.GetX() + step[0], at.GetY() + step[1], at.GetZ() + step[2]);
                    copy.later = moved.GetMatrix4();
                    copy.moves = true;
                }
            } else if (blur) {
                copyAt.insert(copyAt.end(), {at.GetX(), at.GetY(), at.GetZ()});
                if (hasId) copyKeys.push_back(uint32_t(ids[i]));
                copyPlaces.push_back(place);
            }
            copies.push_back(copy);
            const float key[11] = {float(master), float(branch), at.GetX(), at.GetY(), at.GetZ(), size * scale.GetX(), size * scale.GetY(), size * scale.GetZ(), turn.GetX(), turn.GetY(), turn.GetZ()};
            mix(key, sizeof key);
            continue;
        }
        particles::Particle& q = list[kept++];
        const MATH::CVector3f& at = where[i];
        q.position[0] = at.GetX(); q.position[1] = at.GetY(); q.position[2] = at.GetZ();
        const float size = hasSize ? sizes[i] : 0.1f;
        q.size[0] = q.size[1] = q.size[2] = size;
        if (hasScale) { const MATH::CVector3f sc = scales[i]; q.size[0] *= sc.GetX(); q.size[1] *= sc.GetY(); q.size[2] *= sc.GetZ(); }
        if (hasTurn) { const MATH::CQuaternionf r = MATH::CRotationf(turns[i]).GetQuaternion(); q.rotation[0] = r.GetW(); q.rotation[1] = r.GetX(); q.rotation[2] = r.GetY(); q.rotation[3] = r.GetZ(); }
        if (hasColour) {
            MATH::CColor4f c = colours[i];
            auto byte = [](float v) { return uint8_t((std::min)((std::max)(v, 0.0f), 1.0f) * 255.0f + 0.5f); };
            q.colour[0] = byte(c.GetR()); q.colour[1] = byte(c.GetG()); q.colour[2] = byte(c.GetB()); q.colour[3] = byte(c.GetA());
        }
        q.shape = hasShape ? int(shape.GetType()) : int(particles::kPoint);
        if (q.shape >= 128) q.shape = particles::kSphere;   // an instance without an object (siICEShapeInstance): a sphere
        mix(&q, sizeof q);
        if (hasVelocity) {
            const MATH::CVector3f& v = velocities[i];
            const float step[3] = {float(v.GetX() * seconds), float(v.GetY() * seconds), float(v.GetZ() * seconds)};
            later.insert(later.end(), {q.position[0] + step[0], q.position[1] + step[1], q.position[2] + step[2]});
            moving = moving || step[0] != 0.0f || step[1] != 0.0f || step[2] != 0.0f;
            mix(step, sizeof step);
        }
        if (hasId) keys.push_back(uint32_t(ids[i]));
    }
    list.resize(kept);
    // instances without a velocity: by how they moved since the frame before, as the particles below
    if (!copyPlaces.empty()) {
        std::vector<float> copyLater;
        e.copyMotion.Later(copyAt, copyKeys, true, frame, ahead, copyLater);
        if (copyLater.size() == copyAt.size())
            for (size_t n = 0; n < copies.size(); ++n) {
                const float* to = &copyLater[n * 3];
                if (to[0] == copyAt[n * 3] && to[1] == copyAt[n * 3 + 1] && to[2] == copyAt[n * 3 + 2]) continue;
                copyPlaces[n].SetTranslationFromValues(to[0], to[1], to[2]);
                copies[n].later = copyPlaces[n].GetMatrix4();
                copies[n].moves = true;
            }
    } else e.copyMotion = particles::Motion();
    e.copies = std::move(copies);
    e.masters = std::move(masters);
    // the instanced meshes are read now if they were not (a hidden one is not otherwise)
    for (const auto& m : e.masters)
        for (uint32_t member : m.second.members) {
            Entry& shown = g_meshes[member];
            if (shown.uploaded || !shown.object.IsValid()) continue;
            shown.instanced = true;
            if (!Upload(member, shown, true, err, false, false)) return false;
        }
    if (onlyIfMoved && !topology && e.uploaded && hash == e.positionsHash && long(count) == e.vertexCount) {
        bool keeps = true;
        if (!KeepsLater(id, e, err, keeps)) return false;
        if (keeps) return true;
    }
    if (!blur || hasVelocity) e.motion = particles::Motion();
    if (!moving) later.clear();
    if (blur && !hasVelocity) {
        std::vector<float> at(list.size() * 3);
        for (size_t n = 0; n < list.size(); ++n) for (int k = 0; k < 3; ++k) at[n * 3 + k] = list[n].position[k];
        e.motion.Later(at, keys, true, frame, ahead, later);
    }

    particles::Built built;
    particles::Build(list, 3000000u, built, later.empty() ? nullptr : &later);
    e.parts.clear();
    e.cloudNote = std::to_string(count) + " particles, " + std::to_string(built.used) + " drawn" +
                  (e.copies.empty() ? "" : ", " + std::to_string(e.copies.size()) + " instances of " + std::to_string(e.masters.size()) + " objects");
    if (built.used == 0) {
        if (e.uploaded) InteropRemoveMesh(id);
        e.uploaded = false; e.hasLater = false; e.positionsHash = hash; e.vertexCount = long(count);
        return true;
    }
    Part part;
    part.count = uint32_t(built.indices.size());
    const Material material(e.object.GetMaterial());
    if (material.IsValid()) {
        part.material = uint32_t(material.GetObjectID());
        part.source = material.GetRef();
        part.uvName = MaterialOf(material).uvName;
    }
    e.parts.push_back(part);
    e.split.reset(); e.input.reset();
    const uint32_t nodes = uint32_t(built.vertices.size() / 8);
    if (!InteropSetMesh(id, built.vertices.data(), nodes, built.indices.data(), uint32_t(built.indices.size()), err)) { e.uploaded = false; return false; }
    if (!InteropSetMeshColours(id, g_vertexColours && hasColour ? built.colours.data() : nullptr, nodes, err)) { e.uploaded = false; return false; }
    if (!SendLater(id, e, built, blur ? ahead : 0.0, blur ? seconds : 0.0, err)) { e.uploaded = false; return false; }
    if (built.dropped) Report("particles: " + std::to_string(built.dropped) + " of " + std::to_string(count) + " left out to stay within the vertex budget\n", true);
    e.nodeVertex.assign(nodes, 0); e.nodeUvSet.assign(nodes, 0);
    e.vertexCount = long(count); e.triangleCount = long(built.indices.size() / 3); e.nodeCount = long(nodes); e.positionsHash = hash; e.uploaded = true;
    return true;
}

double Number(const Primitive& primitive, const wchar_t* name, double fallback);
// Hands strands (hair or ICE) to the renderer as tubes, with the object's material and, if `colours`, the strands' own colours.
// Motion blur: where the points will be a little later, from how they moved since the frame before, else from `flowing` (each point
// carried by its particle's velocity: ICE strands).
bool UploadStrands(uint32_t id, Entry& e, strands::Input& in, unsigned long long hash, bool topology, bool onlyIfMoved, bool colours, const std::string& what, std::string& err,
                   const std::vector<float>* flowing) {
    e.strands = true;
    const uint32_t count = uint32_t(in.starts.size() - 1);
    if (onlyIfMoved && !topology && e.uploaded && hash == e.positionsHash && long(count) == e.vertexCount) {
        bool keeps = true;
        if (!KeepsLater(id, e, err, keeps)) return false;
        if (keeps) return true;
    }
    std::vector<float> later;
    double ahead = 0.0, seconds = 0.0, frame = 0.0;
    const bool blur = MotionAhead(ahead, seconds, frame);
    if (!blur) e.motion = particles::Motion();
    else if (!e.motion.Later(in.points, in.starts, false, frame, ahead, later) && flowing && flowing->size() == in.points.size()) later = *flowing;
    particles::Built built;
    strands::Build(in, 3000000u, built, later.empty() ? nullptr : &later);
    e.parts.clear();
    e.cloudNote = std::to_string(count) + " " + what + ", " + std::to_string(built.used) + " drawn";
    if (in.points.size() >= 3) {
        char first[96];
        snprintf(first, sizeof first, "; first point %.3f %.3f %.3f", in.points[0], in.points[1], in.points[2]);
        e.cloudNote += first;
    }
    if (built.used == 0) {
        if (e.uploaded) InteropRemoveMesh(id);
        e.uploaded = false; e.hasLater = false; e.positionsHash = hash; e.vertexCount = long(count);
        return true;
    }
    Part part;
    part.count = uint32_t(built.indices.size());
    const Material material(e.object.GetMaterial());
    if (material.IsValid()) { part.material = uint32_t(material.GetObjectID()); part.source = material.GetRef(); part.uvName = MaterialOf(material).uvName; }
    e.parts.push_back(part);
    e.split.reset(); e.input.reset();
    const uint32_t nodes = uint32_t(built.vertices.size() / 8);
    if (!InteropSetMesh(id, built.vertices.data(), nodes, built.indices.data(), uint32_t(built.indices.size()), err)) { e.uploaded = false; return false; }
    if (!InteropSetMeshColours(id, colours ? built.colours.data() : nullptr, nodes, err)) { e.uploaded = false; return false; }
    if (!SendLater(id, e, built, blur ? ahead : 0.0, blur ? seconds : 0.0, err)) { e.uploaded = false; return false; }
    if (built.dropped) Report(what + ": " + std::to_string(built.dropped) + " of " + std::to_string(count) + " left out to stay within the vertex budget\n", true);
    e.nodeVertex.assign(nodes, 0); e.nodeUvSet.assign(nodes, 0);
    e.vertexCount = long(count); e.triangleCount = long(built.indices.size() / 3); e.nodeCount = long(nodes); e.positionsHash = hash; e.uploaded = true;
    return true;
}

bool ShapeFollowsTime(const X3DObject& o);
// A hair object: the hairs Cycles renders (Total Hairs), as tubes as thick as the hair's
// radius, coloured from root to tip like its Hair Renderer shader (the tip colours A and B spread by Tip Balance).
bool UploadHair(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved) {
    const HairPrimitive hair(e.object.GetActivePrimitive());
    if (!hair.IsValid()) { e.cloudNote = "no hair primitive"; return true; }
    // as many as Sycles renders: Total Hairs times Strand Multiplicity
    const LONG wanted = LONG(Number(hair, L"TotalHairs", 0.0) + 0.5) * (std::max)(LONG(Number(hair, L"StrandMult", 1.0) + 0.5), LONG(1));
    strands::Input in;
    unsigned long long hash = 1469598103934665603ull;
    auto mix = [&](const void* data, size_t bytes) {
        const unsigned char* b = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) { hash ^= b[i]; hash *= 1099511628211ull; }
    };
    // the shader's colours (none: white hair, the material colour then shows)
    float root[3] = {1, 1, 1}, tipA[3] = {1, 1, 1}, tipB[3] = {1, 1, 1}, balance = 0.5f, centre = 0.5f, range = 1.0f;
    bool coloured = false;
    const Material material(e.object.GetMaterial());
    const Shader surface = material.IsValid() ? SurfaceShader(material) : Shader();
    if (surface.IsValid() && std::string(surface.GetProgID().GetAsciiString()).find("rh_renderer") != std::string::npos) {
        coloured = true;
        ColourOf(surface.GetParameter(L"DiffuseRoot"), root);
        ColourOf(surface.GetParameter(L"DiffuseTipA"), tipA);
        ColourOf(surface.GetParameter(L"DiffuseTipB"), tipB);
        balance = NumberOf(surface.GetParameter(L"TipBalance"), 0.5f);
        centre = NumberOf(surface.GetParameter(L"DiffuseCrossoverCenter"), 0.5f);
        range = NumberOf(surface.GetParameter(L"DiffuseCrossoverRange"), 1.0f);
        mix(root, sizeof root); mix(tipA, sizeof tipA); mix(tipB, sizeof tipB); mix(&balance, 4); mix(&centre, 4); mix(&range, 4);
    }
    if (wanted > 0) {
        CRenderHairAccessor hairs = hair.GetRenderHairAccessor(wanted, (std::min)(wanted, LONG(10000)));
        uint32_t index = 0;
        while (hairs.IsValid() && hairs.Next()) {
            CLongArray counts; CFloatArray positions, radii;
            hairs.GetVerticesCount(counts);
            hairs.GetVertexPositions(positions);
            hairs.GetVertexRadiusValues(radii);
            LONG at = 0;
            for (LONG h = 0; h < counts.GetCount(); ++h, ++index) {
                const LONG n = counts[h];
                if (n < 0 || (at + n) * 3 > positions.GetCount()) break;
                // Sycles' graph for the shader: the tip colour is A..B by 1 - random^(balance / (1 - balance)) (a fixed random a
                // hair, so that it keeps its colour), and root..tip by the intercept I along the hair:
                // clamp(I / W - (C - C W) / W, 0, 1), and 0 before C - C W (C the crossover centre, W its range)
                uint32_t r = index * 2654435761u; r ^= r >> 15; r *= 2246822519u; r ^= r >> 13;
                const float random = (std::min)((std::max)(float(r & 0xffff) / 65535.0f, 0.0001f), 0.9999f);
                const float b = (std::min)((std::max)(balance, 0.0001f), 0.9999f), c = (std::min)((std::max)(centre, 0.0f), 1.0f), w = (std::min)((std::max)(range, 0.0001f), 0.9999f);
                const float toB = 1.0f - std::pow(random, b / (1.0f - b)), start = c - c * w;
                float tip[3];
                for (int k = 0; k < 3; ++k) tip[k] = tipA[k] + (tipB[k] - tipA[k]) * toB;
                for (LONG j = 0; j < n; ++j, ++at) {
                    in.points.insert(in.points.end(), {positions[at * 3], positions[at * 3 + 1], positions[at * 3 + 2]});
                    in.radius.push_back(at < radii.GetCount() ? radii[at] : 0.001f);
                    const float t = n > 1 ? float(j) / float(n - 1) : 0.0f;
                    const float f = t > start ? (std::min)((std::max)(t / w - start / w, 0.0f), 1.0f) : 0.0f;
                    for (int k = 0; k < 3; ++k) in.colours.push_back(uint8_t((std::min)((std::max)(root[k] + (tip[k] - root[k]) * f, 0.0f), 1.0f) * 255.0f + 0.5f));
                    in.colours.push_back(255);
                }
                in.starts.push_back(uint32_t(in.points.size() / 3));
            }
        }
    }
    mix(in.points.data(), in.points.size() * 4);
    mix(in.radius.data(), in.radius.size() * 4);
    // whether a frame change can change the hairs (as for meshes: else they are read at a frame change only now and then)
    if (e.classify || !e.uploaded) { e.classify = false; e.timeFixed = !ShapeFollowsTime(e.object); }
    else if (onlyIfMoved && e.timeFixed && hash != e.positionsHash) {
        e.timeFixed = false;
        Report(std::string("hair ") + e.object.GetName().GetAsciiString() + " changes with time though nothing seemed to animate it: it is read at every frame now\n", true);
    }
    return UploadStrands(id, e, in, hash, topology, onlyIfMoved, coloured, "hairs", err);
}

// Motion blur of a deforming mesh: where its points will be at the shutter time the camera and objects are read at (MirrorSync).
// --- whether a mesh's shape can change with time alone ---
// The C++ ConstructionHistory class is not implemented: the operators are listed through the object model, with plain
// COM calls (each reference released here).
struct Dispatch {
    IDispatch* p = nullptr;
    Dispatch() = default;
    explicit Dispatch(IDispatch* q) : p(q) {}
    Dispatch(const Dispatch&) = delete;
    Dispatch& operator=(const Dispatch&) = delete;
    ~Dispatch() { if (p) p->Release(); }
    // a property or a method with at most one argument; false if it failed
    bool Get(const wchar_t* name, VARIANT& out, const VARIANT* argument = nullptr) const {
        VariantInit(&out);
        if (!p) return false;
        DISPID id = 0;
        LPOLESTR n = const_cast<LPOLESTR>(name);
        if (FAILED(p->GetIDsOfNames(IID_NULL, &n, 1, LOCALE_USER_DEFAULT, &id))) return false;
        VARIANT arg;
        if (argument) arg = *argument;
        DISPPARAMS params{argument ? &arg : nullptr, nullptr, argument ? 1u : 0u, 0};
        return SUCCEEDED(p->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET | DISPATCH_METHOD, &params, &out, nullptr, nullptr));
    }
    Dispatch* Object(const wchar_t* name, const VARIANT* argument = nullptr) const {   // (new, owned by the caller; null if none)
        VARIANT v;
        if (!Get(name, v, argument)) return nullptr;
        IDispatch* d = nullptr;
        if (v.vt == VT_DISPATCH && v.pdispVal) { d = v.pdispVal; d->AddRef(); }
        VariantClear(&v);
        return d ? new Dispatch(d) : nullptr;
    }
    std::wstring Text(const wchar_t* name) const {
        VARIANT v;
        std::wstring s;
        if (Get(name, v) && SUCCEEDED(VariantChangeType(&v, &v, 0, VT_BSTR)) && v.bstrVal) s = v.bstrVal;
        VariantClear(&v);
        return s;
    }
    long Number(const wchar_t* name, long fallback) const {
        VARIANT v;
        long n = fallback;
        if (Get(name, v) && SUCCEEDED(VariantChangeType(&v, &v, 0, VT_I4))) n = v.lVal;
        VariantClear(&v);
        return n;
    }
};

// One operator of the stack: whether its result can change with time when nothing of it is animated. Markers and the
// primitive's own generator cannot; an ICE tree can (it may read the time), and so can any operator reading something
// that is not part of the mesh: a deformer, a bone (an envelope), a simulation, the object's own transform (bend, twist...).
bool ShapeFollowsTime(const X3DObject& o);
bool OperatorFollowsTime(const Dispatch& op, const std::wstring& own) {
    const std::wstring type = op.Text(L"Type");
    if (type == L"geom" || (type.size() > 6 && type.compare(type.size() - 6, 6, L"marker") == 0)) return false;
    if (type.empty() || type == L"ICETree") return true;
    const bool hair = type == L"hairGenOp";
    std::unique_ptr<Dispatch> ports(op.Object(L"InputPorts"));
    if (!ports) return true;
    const long count = ports->Number(L"Count", -1);
    if (count < 0) return true;
    for (long i = 0; i < count; ++i) {
        VARIANT index; VariantInit(&index); index.vt = VT_I4; index.lVal = i;
        std::unique_ptr<Dispatch> port(ports->Object(L"Item", &index));
        if (!port) return true;
        std::unique_ptr<Dispatch> target(port->Object(L"Target2"));
        if (!target) { if (hair) continue; return true; }   // (the hair generator has a port connected to nothing)
        const std::wstring name = target->Text(L"FullName");
        if (hair) {
            // the hair generator reads its emitter's shape and the transforms of both; the hair is the emitter's child, so its
            // hairs (in its own space) change only with the emitter's shape
            if (name.compare(0, own.size(), own) == 0 || name.find(L".kine.") != std::wstring::npos) continue;
            const size_t dot = name.rfind(L'.');
            CRef emitter;
            if (dot == std::wstring::npos || emitter.Set(CString(name.substr(0, dot).c_str())) != CStatus::OK) return true;
            const X3DObject from(emitter);
            if (!from.IsValid() || ShapeFollowsTime(from)) return true;
            continue;
        }
        if (name.compare(0, own.size(), own) != 0 || name.find(L".kine.") != std::wstring::npos) return true;
    }
    return false;
}

bool ShapeFollowsTime(const X3DObject& o) {
    const Primitive prim = o.GetActivePrimitive();
    if (!prim.IsValid() || prim.IsAnimated(siAnySource, false)) return true;   // (its operators' parameters count too)
    const CComAPIHandler primCom(prim.GetRef());
    const CComAPIHandler history(primCom.GetProperty(L"ConstructionHistory"));
    const Dispatch stack((IDispatch*)(CValue::siPtrType)history.GetRef());   // (the pointer given is counted: released here)
    if (!stack.p) return true;
    VARIANT result;
    if (!stack.Get(L"_NewEnum", result)) {   // (the enumerator has no name in some type libraries: its number then)
        VariantInit(&result);
        DISPPARAMS none{};
        if (FAILED(stack.p->Invoke(DISPID_NEWENUM, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET | DISPATCH_METHOD, &none, &result, nullptr, nullptr))) return true;
    }
    IEnumVARIANT* items = nullptr;
    const bool enumerable = (result.vt == VT_UNKNOWN || result.vt == VT_DISPATCH) && result.punkVal && SUCCEEDED(result.punkVal->QueryInterface(IID_IEnumVARIANT, (void**)&items));
    VariantClear(&result);
    if (!enumerable || !items) return true;
    const std::wstring own = std::wstring(o.GetFullName().GetWideString()) + L".";
    bool follows = false;
    for (int guard = 0; !follows && guard < 1000; ++guard) {
        VARIANT item; VariantInit(&item);
        ULONG got = 0;
        if (items->Next(1, &item, &got) != S_OK || got != 1) break;
        if (item.vt == VT_DISPATCH && item.pdispVal) { item.pdispVal->AddRef(); follows = OperatorFollowsTime(Dispatch(item.pdispVal), own); }
        else follows = true;
        VariantClear(&item);
    }
    items->Release();
    return follows;
}

bool MotionLaterTime(double& when);
bool ReadLater(uint32_t id, Entry& e, long vertices, long nodes, std::string& err) {
    double when = 0.0;
    if (!MotionLaterTime(when) || e.nodeVertex.size() != size_t(nodes)) return true;
    const PolygonMesh later(e.object.GetActivePrimitive().GetGeometry(when, siConstructionModeSecondaryShape));
    if (!later.IsValid()) return true;
    const CGeometryAccessor acc = later.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, LONG(e.subdivision));
    CDoubleArray points;
    acc.GetVertexPositions(points);
    if (acc.GetVertexCount() != vertices || points.GetCount() < vertices * 3) return true;   // another shape then: no blur from it
    std::vector<float> at(size_t(nodes) * 3);
    for (long n = 0; n < nodes; ++n) {
        const LONG v = LONG(e.nodeVertex[size_t(n)]);
        for (int k = 0; k < 3; ++k) at[size_t(n) * 3 + k] = float(points[v * 3 + k]);
    }
    if (!InteropSetMeshLater(id, at.data(), uint32_t(nodes), err)) return false;
    e.hasLater = true;
    return true;
}

bool ForgetLater(uint32_t id, Entry& e, std::string& err) {
    if (!e.hasLater) return true;
    e.hasLater = false;
    return InteropSetMeshLater(id, nullptr, 0, err);
}

bool Upload(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved = false, bool watchUvs = false) {
    if (IsCloud(e.object)) return UploadCloud(id, e, topology, err, onlyIfMoved);
    if (IsHair(e.object)) return UploadHair(id, e, topology, err, onlyIfMoved);
    if (IsSurface(e.object)) return UploadSurface(id, e, topology, err, onlyIfMoved);
    if (g_phases.on) ++g_phases.meshesRead;
    PhaseTimer timer(kGeometry);
    const PolygonMesh mesh(e.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
    if (!mesh.IsValid()) return true;
    if (topology || !e.uploaded) e.subdivision = SubdivisionOf(e.object);   // a change of the level arrives as a value change
    if (topology || !e.uploaded) WakeUserNormals(mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, 0));
    const CGeometryAccessor acc = mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, LONG(e.subdivision));
    const long vertices = acc.GetVertexCount(), triangles = acc.GetTriangleCount(), nodes = acc.GetNodeCount();
    if (!e.uploaded || vertices != e.vertexCount || triangles != e.triangleCount || nodes != e.nodeCount) topology = true;

    timer.Lap(kPositions);
    CDoubleArray positions;
    acc.GetVertexPositions(positions);
    const unsigned long long hash = Hash(positions);
    if (positions.GetCount() >= 3) {
        for (int k = 0; k < 3; ++k) e.low[k] = e.high[k] = float(positions[k]);
        for (LONG i = 3; i + 2 < positions.GetCount(); i += 3)
            for (int k = 0; k < 3; ++k) { const float v = float(positions[i + k]); e.low[k] = (std::min)(e.low[k], v); e.high[k] = (std::max)(e.high[k], v); }
    }
    timer.Lap(kMeshRest);
    CRefArray uvSets = acc.GetUVs();
    const bool pointsMoved = e.uploaded && !topology && hash != e.positionsHash;
    if (e.classify || !e.uploaded) { e.classify = false; e.timeFixed = !ShapeFollowsTime(e.object); }
    else if (pointsMoved && onlyIfMoved && e.timeFixed) {   // one of the checks in turn: something moves it after all
        e.timeFixed = false;
        static int told = 0;
        if (told < 10) { ++told; Report(std::string("mesh ") + e.object.GetName().GetAsciiString() + " changes shape with time though nothing seemed to animate it: it is read at every frame now\n", true); }
    }
    if (onlyIfMoved && !topology && hash == e.positionsHash) {
        if (e.deforming) { e.deforming = false; if (!ForgetLater(id, e, err)) return false; }   // it stands still now
        if (!watchUvs) return true;
        unsigned long long uvs = kUvSeed;
        for (LONG k = 0; k < uvSets.GetCount(); ++k) {
            if (std::find(e.nodeUvSet.begin(), e.nodeUvSet.end(), int(k)) == e.nodeUvSet.end()) continue;
            CFloatArray values;
            CBitArray set;
            ClusterProperty(uvSets[k]).GetValues(values, set);
            Mix(uvs, values);
        }
        if (uvs == e.uvHash) return true;
    }

    std::vector<uint32_t> indices;
    if (topology) {
        CLongArray triVertices, triNodes, triPolygons, polygonMaterials;
        acc.GetTriangleVertexIndices(triVertices);
        acc.GetTriangleNodeIndices(triNodes);
        acc.GetPolygonTriangleIndices(triPolygons);
        acc.GetPolygonMaterialIndices(polygonMaterials);
        const CRefArray materials = acc.GetMaterials();
        if (triVertices.GetCount() != triNodes.GetCount()) return true;
        const LONG count = triNodes.GetCount() / 3;
        auto materialOf = [&](LONG t) {
            const LONG polygon = t < triPolygons.GetCount() ? triPolygons[t] : -1;
            const LONG m = polygon >= 0 && polygon < polygonMaterials.GetCount() ? polygonMaterials[polygon] : 0;
            return m >= 0 && m < materials.GetCount() ? m : 0;
        };
        std::vector<std::pair<LONG, LONG>> order;   // (material, triangle): triangles of one material end up together
        order.reserve(size_t(count));
        for (LONG t = 0; t < count; ++t) order.push_back({materialOf(t), t});
        std::stable_sort(order.begin(), order.end(), [](const std::pair<LONG, LONG>& a, const std::pair<LONG, LONG>& b) { return a.first < b.first; });
        e.nodeVertex.assign(size_t(nodes), 0);
        e.nodeUvSet.assign(size_t(nodes), 0);
        e.nodeChart.assign(size_t(nodes), 0);
        std::vector<int8_t> polygonChart(size_t((std::max)(LONG(0), triPolygons.GetCount())), -1);
        e.parts.clear();
        indices.reserve(size_t(count) * 3);
        LONG current = -1;
        int uvSet = 0;
        for (const auto& item : order) {
            if (item.first != current) {
                current = item.first;
                Part part;
                part.first = uint32_t(indices.size());
                uvSet = 0;
                if (current < materials.GetCount()) {
                    const Material material(materials[current]);
                    if (material.IsValid()) {
                        const MaterialInfo& info = MaterialOf(material);
                        part.material = uint32_t(material.GetObjectID());
                        part.source = material.GetRef();
                        part.uvName = info.uvName;
                        part.shift = ShiftOf(info);
                        for (LONG k = 0; k < uvSets.GetCount(); ++k)
                            if (info.uvName == ClusterProperty(uvSets[k]).GetName().GetWideString()) uvSet = int(k);
                    }
                }
                e.parts.push_back(part);
            }
            for (int corner = 0; corner < 3; ++corner) {
                const LONG i = item.second * 3 + corner, n = triNodes[i];
                if (n < 0 || n >= nodes) return true;
                indices.push_back(uint32_t(n));
                e.nodeVertex[size_t(n)] = uint32_t(triVertices[i]);
                e.nodeUvSet[size_t(n)] = uvSet;
                if (corner == 0) {   // a polygon lies on the side of the box its own normal points to most
                    const LONG polygon = item.second < triPolygons.GetCount() ? triPolygons[item.second] : -1;
                    int8_t chart = polygon >= 0 && polygon < LONG(polygonChart.size()) ? polygonChart[size_t(polygon)] : int8_t(-1);
                    if (chart < 0) {
                        double p[3][3];
                        for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) p[c][k] = positions[LONG(triVertices[item.second * 3 + c]) * 3 + k];
                        const double a[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, b[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
                        const double f[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
                        int axis = 0;
                        for (int k = 1; k < 3; ++k) if (std::fabs(f[k]) > std::fabs(f[axis])) axis = k;
                        chart = int8_t(axis * 2 + (f[axis] < 0.0 ? 1 : 0));
                        if (polygon >= 0 && polygon < LONG(polygonChart.size())) polygonChart[size_t(polygon)] = chart;
                    }
                    e.nodeChart[size_t(n)] = chart;
                }
            }
            for (int corner = 1; corner < 3; ++corner) e.nodeChart[size_t(triNodes[item.second * 3 + corner])] = e.nodeChart[size_t(triNodes[item.second * 3])];
            e.parts.back().count += 3;
        }
    }

    CFloatArray normals;
    acc.GetNodeNormals(normals);
    if (positions.GetCount() < vertices * 3 || normals.GetCount() < nodes * 3) return true;
    std::vector<float> data(size_t(nodes) * 8, 0.0f);
    for (long n = 0; n < nodes; ++n) {
        const uint32_t v = e.nodeVertex[size_t(n)];
        if (v >= uint32_t(vertices)) return true;
        float* d = &data[size_t(n) * 8];
        for (int k = 0; k < 3; ++k) { d[k] = float(positions[LONG(v * 3 + k)]); d[3 + k] = normals[LONG(n * 3 + k)]; }
    }
    // UVs: a cluster property's values come in node order, several numbers (u, v, w) each
    unsigned long long uvHash = kUvSeed;
    for (LONG k = 0; k < uvSets.GetCount(); ++k) {
        if (std::find(e.nodeUvSet.begin(), e.nodeUvSet.end(), int(k)) == e.nodeUvSet.end()) continue;
        const ClusterProperty uv(uvSets[k]);
        CFloatArray values;
        CBitArray set;
        uv.GetValues(values, set);
        Mix(uvHash, values);
        const LONG width = uv.GetValueSize();
        if (width < 2 || values.GetCount() < nodes * width) {
            static int told = 0;
            if (e.subdivision && told < 5) { ++told; Report(std::string("subdivided ") + e.object.GetName().GetAsciiString() + ": UVs have " + std::to_string(values.GetCount()) + " values for " + std::to_string(nodes) + " nodes, not used\n", true); }
            continue;
        }
        for (long n = 0; n < nodes; ++n) {
            if (e.nodeUvSet[size_t(n)] != int(k)) continue;
            data[size_t(n) * 8 + 6] = values[LONG(n * width)];
            data[size_t(n) * 8 + 7] = values[LONG(n * width + 1)];
        }
    }
    if (uvSets.GetCount() == 0 && e.nodeChart.size() == size_t(nodes)) {
        // Without UVs Cycles reads Generated and Object coordinates all the same: the pictures that carry what a material works
        // out from the object's own place need somewhere to lie, so each polygon is laid flat on one side of a box (3 by 2 cells)
        bool wanted = false;
        for (const Part& part : e.parts) {
            const Material material(part.source);
            if (!material.IsValid()) continue;
            const MaterialInfo& info = MaterialOf(material);
            wanted = wanted || (info.paint && info.paint->deep);
        }
        if (wanted) {
            for (long n = 0; n < nodes; ++n) {
                const int chart = e.nodeChart[size_t(n)], axis = chart / 2;
                const int ua = (axis + 1) % 3, va = (axis + 2) % 3;
                float* d = &data[size_t(n) * 8];
                const float su = e.high[ua] - e.low[ua], sv = e.high[va] - e.low[va];
                const float tu = su > 1e-9f ? (d[ua] - e.low[ua]) / su : 0.5f, tv = sv > 1e-9f ? (d[va] - e.low[va]) / sv : 0.5f;
                d[6] = (float(chart % 3) + 0.02f + 0.96f * tu) / 3.0f;
                d[7] = (float(chart / 3) + 0.02f + 0.96f * tv) / 2.0f;
            }
            uvHash = (uvHash ^ hash) * 1099511628211ull;
        }
    }
    if (topology) {
        if (indices != e.baseIndices || HashFloats(normals) != e.normalsHash) e.split.reset();
        e.baseIndices = indices;
    }
    PaintParts(e, data, e.baseIndices, uvHash, acc.GetVertexColors(), acc);
    if (e.placeUse) e.placeKey = PlaceKey(e.object, e.placeUse);
    // true displacement
    std::vector<DisplaceRange> ranges;
    bool displaced = false;
    int most = 0;
    for (const Part& part : e.parts) {
        DisplaceRange range;
        range.first = part.first;
        range.count = part.count;
        if (g_displace.on && part.source.IsValid()) {
            const Material material(part.source);
            if (material.IsValid()) {
                const MaterialInfo& info = MaterialOf(material);
                if (info.displacement.on && (!info.displaceCycles || g_displace.cycles)) {
                    range.how = info.displacement;
                    if (range.how.vector) {   // a world direction to the mesh's own space: the inverse of the object's placement (rows)
                        MATH::CMatrix4 back = e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
                        if (back.InvertInPlace()) for (short r = 0; r < 3; ++r) for (short k = 0; k < 3; ++k) range.how.world[r * 3 + k] = float(back.GetValue(r, k));
                    }
                    if (info.displaceWorld) {   // in scene units: the mesh here is in its own
                        const MATH::CVector3 size = e.object.GetKinematics().GetGlobal().GetTransform().GetScaling();
                        const double mean = (std::fabs(size.GetX()) + std::fabs(size.GetY()) + std::fabs(size.GetZ())) / 3.0;
                        if (mean > 1e-9) range.how.scale = float(range.how.scale / mean);
                    }
                    most = (std::max)(most, info.displaceCycles ? CyclesSplits(e.object, e.subdivision) : 8);
                    displaced = true;
                }
            }
        }
        ranges.push_back(range);
    }
    if (displaced) {
        static uint64_t stamps = 0;
        e.input = std::make_shared<DisplaceInput>(DisplaceInput{std::move(data), std::move(ranges), most, uint32_t(vertices), ++stamps});
        if (!SplitMesh(id, e, topology, err)) return false;
    } else {
        const bool newTriangles = topology || e.split || !e.uploaded;
        e.input.reset();
        e.split.reset();
        static const uint32_t none = 0;
        const uint32_t* tri = newTriangles ? (e.baseIndices.empty() ? &none : e.baseIndices.data()) : nullptr;
        if (!InteropSetMesh(id, data.data(), uint32_t(data.size() / 8), tri, uint32_t(e.baseIndices.size()), err)) { e.uploaded = false; return false; }
        if (topology || !e.coloursRead || newTriangles) {
            e.coloursRead = true;
            // Color At Vertices: the first colour property, four numbers (r, g, b, a) for each node
            std::vector<uint8_t> rgba;
            bool own = false;   // a material says for itself which colours its part takes
            for (const Part& part : e.parts) if (part.source.IsValid() && Material(part.source).IsValid() && MaterialOf(Material(part.source)).colourMode) own = true;
            CRefArray colours;
            if (g_vertexColours || own) {
                colours = acc.GetVertexColors();
                LONG first = 0;   // (tangents kept as colours are data for the normal map shaders, not paint)
                for (; first < colours.GetCount(); ++first) {
                    std::string name = ClusterProperty(colours[first]).GetName().GetAsciiString();
                    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return char(tolower(static_cast<unsigned char>(c))); });
                    if (name.find("tangent") == std::string::npos) break;
                }
                if (g_vertexColours && first < colours.GetCount()) {
                    const ClusterProperty property(colours[first]);
                    CFloatArray values;
                    CBitArray set;
                    property.GetValues(values, set);
                    const LONG width = property.GetValueSize();
                    if (width >= 3 && values.GetCount() >= nodes * width) {
                        rgba.resize(size_t(nodes) * 4);
                        for (long n = 0; n < nodes; ++n)
                            for (int k = 0; k < 4; ++k) {
                                const float v = k < width ? values[LONG(n * width + k)] : 1.0f;
                                rgba[size_t(n) * 4 + k] = uint8_t((std::min)((std::max)(v, 0.0f), 1.0f) * 255.0f + 0.5f);
                            }
                    }
                }
            }
            if (own) {
                const std::vector<uint8_t> painted = rgba;   // the first set, for the materials that take it
                rgba.assign(size_t(nodes) * 4, 255);
                for (const Part& part : e.parts) {
                    const Material material(part.source);
                    const MaterialInfo* info = material.IsValid() ? &MaterialOf(material) : nullptr;
                    const int mode = info ? info->colourMode : 0;
                    std::vector<float> set;
                    if (mode == 1 && !ColourSet(colours, info->colourSet, nodes, set) && !info->colourSet.empty())
                        ReportOnce(std::string(e.object.GetName().GetAsciiString()) + " has no vertex colours named " + info->colourSet + ": black, as in the render");
                    for (uint32_t i = part.first; i < part.first + part.count && i < e.baseIndices.size(); ++i) {
                        const size_t n = e.baseIndices[i];
                        for (int k = 0; k < 4; ++k) {
                            if (mode == 1) rgba[n * 4 + k] = uint8_t((std::min)((std::max)(set[n * 4 + k], 0.0f), 1.0f) * 255.0f + 0.5f);
                            else if (mode == 0 && !painted.empty()) rgba[n * 4 + k] = painted[n * 4 + k];
                        }
                    }
                }
            }
            if (!InteropSetMeshColours(id, rgba.empty() ? nullptr : rgba.data(), uint32_t(nodes), err)) { e.uploaded = false; return false; }
        }
        // motion blur: a mesh whose points moved at a frame change deforms, and its points a little later are read too
        if (onlyIfMoved) e.deforming = pointsMoved;
        if (topology) e.deforming = false;
        double when = 0.0;
        if (e.deforming && MotionLaterTime(when)) { if (!ReadLater(id, e, vertices, nodes, err)) return false; }
        else if (!ForgetLater(id, e, err)) return false;
    }
    static int levels = 0;
    if (topology && e.subdivision && levels < 10) {
        ++levels;
        Report(std::string("mesh ") + e.object.GetName().GetAsciiString() + " at subdivision level " + std::to_string(e.subdivision) + ": " + std::to_string(vertices) + " vertices, " + std::to_string(triangles) + " triangles\n", true);
    }
    e.vertexCount = vertices; e.triangleCount = triangles; e.nodeCount = nodes; e.positionsHash = hash; e.uvHash = uvHash; e.uploaded = true;
    e.normalsHash = HashFloats(normals);
    return true;
}

// XSI matrices use row vectors; its rows laid out one after another are the column-major matrix for column vectors.
void Columns(const MATH::CMatrix4& x, float m[16]) {
    for (short r = 0; r < 4; ++r) for (short c = 0; c < 4; ++c) m[r * 4 + c] = float(x.GetValue(r, c));
}
void GlobalMatrix(const X3DObject& o, float m[16]) { Columns(o.GetKinematics().GetGlobal().GetTransform().GetMatrix4(), m); }

// What is selected, what it resolves to, and whether any mesh has moved since the last redraw.
void Trace(bool full) {
    std::string line = std::string("trace: ") + (full ? "scene changed" : "no event") + ", mouse "
        + ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000 ? "down" : "up");
    Selection sel = Application().GetSelection();
    line += ", selected " + std::to_string(sel.GetCount());
    for (LONG i = 0; i < sel.GetCount() && i < 4; ++i) {
        CRef r = sel[i];
        line += "\n    item";
        for (int up = 0; up < 5 && r.IsValid(); ++up) {
            const SIObject so(r);
            line += std::string(up ? "  <-  " : " ") + "[" + r.GetClassIDName().GetAsciiString() + " | " + (so.IsValid() ? so.GetType().GetAsciiString() : "?")
                  + " | " + r.GetAsText().GetAsciiString() + "]";
            const X3DObject o(r);
            if (o.IsValid()) { line += g_meshes.count(uint32_t(o.GetObjectID())) ? " = mirrored mesh" : " = object, not a mirrored mesh"; break; }
            if (!so.IsValid()) break;
            r = so.GetParent();
        }
    }
    int moved = 0;
    for (auto& m : g_meshes) {
        if (!m.second.visible || !m.second.object.IsValid()) continue;
        const PolygonMesh mesh(m.second.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
        if (!mesh.IsValid()) continue;
        CDoubleArray positions;
        mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, LONG(m.second.subdivision)).GetVertexPositions(positions);
        const unsigned long long h = Hash(positions);
        const auto before = g_traceHashes.find(m.first);
        if (before != g_traceHashes.end() && before->second != h) { ++moved; line += std::string("\n    points moved: ") + m.second.object.GetFullName().GetAsciiString(); }
        g_traceHashes[m.first] = h;
    }
    if (line == g_traceLast && !moved) { ++g_traceSame; return; }
    g_traceLast = line;
    Report(line + (g_traceSame ? "   (after " + std::to_string(g_traceSame) + " identical redraws)" : std::string()) + "\n", true);
    g_traceSame = 0;
    if (++g_traceLines >= 150) { g_trace = false; Report("trace: stopped after 150 entries\n", true); }
}

// Some changes arrive without an "object added" event (undoing a deletion for one): the list is rebuilt when an object
// in it has gone, or when something is selected that is not in it. An object the list never contains (the scene root)
// asks only once.
bool ListIsStale() {
    for (const auto& m : g_meshes) if (!m.second.object.IsValid()) return true;
    bool stale = false;
    for (uint32_t id : SelectedObjects(nullptr)) {
        bool known = g_meshes.count(id) != 0;
        for (size_t i = 0; i < g_others.size() && !known; ++i) known = g_others[i].object.IsValid() && uint32_t(g_others[i].object.GetObjectID()) == id;
        if (known) g_unknown.erase(id);
        else if (g_unknown.insert(id).second) stale = true;
    }
    return stale;
}

// The list of objects, their visibility and the geometry of every visible mesh.
bool Rescan(std::string& err) {
    const CRefArray all = Application().GetActiveSceneRoot().FindChildren2(L"", L"", CStringArray(), true);
    std::set<uint32_t> present;
    g_others.clear();
    g_materials.clear();
    for (LONG i = 0; i < all.GetCount(); ++i) {
        const X3DObject o(all[i]);
        if (!o.IsValid()) continue;
        if (!IsMeshObject(o)) {
            g_others.push_back(OtherOf(o));
            continue;
        }
        const uint32_t id = uint32_t(o.GetObjectID());
        present.insert(id);
        Entry& e = g_meshes[id];
        e.object = o;
        e.visibility = VisibilityOf(o);
        e.hideMaster = HideMasterOf(o);
        e.name = std::wstring(o.GetFullName().GetWideString()) + L".";
        e.classify = true;   // (a new object may deform it: a bone for an envelope, say)
        e.global = KinematicState();   // (asked for again at the next draw)
    }
    for (auto it = g_meshes.begin(); it != g_meshes.end();) {
        if (present.count(it->first)) { ++it; continue; }
        InteropRemoveMesh(it->first);
        it = g_meshes.erase(it);
    }
    ListInstances(all);
    MarkInstanced();
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        e.visible = SelfVisible(m.first, e);
        if ((e.visible || e.instanced) && !Upload(m.first, e, true, err)) return false;
    }
    return true;
}

// Shader parameters changed: the materials are read again; a mesh whose material now uses other UVs is read again.
void RefreshMaterials() {
    g_materials.clear();
    for (auto& m : g_meshes)
        for (const Part& part : m.second.parts) {
            if (!part.source.IsValid()) continue;
            const Material material(part.source);
            if (!material.IsValid()) continue;
            const MaterialInfo& info = MaterialOf(material);
            if (info.uvName != part.uvName || ShiftOf(info) != part.shift) m.second.changed = true;
        }
}

// After a frame or parameter change: the known objects' visibility, then the visible meshes. A mesh is read in full
// when one of its own parameters changed (or after a change that may concern any of them); otherwise only if its points
// moved.
bool Update(int what, std::string& err) {
    for (Other& o : g_others) if (o.object.IsValid()) o.visible = IsVisible(o.visibility);
    const bool value = (what & kValueChanged) != 0;
    if (value) g_materials.clear();
    MarkInstanced();
    // a frame change reads a mesh whose shape nothing animates only once in kCheckEvery frames (each frame other ones)
    constexpr unsigned kCheckEvery = 16;
    static unsigned turn = 0;
    ++turn;
    unsigned index = 0;
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!e.object.IsValid()) continue;
        e.visible = SelfVisible(m.first, e);
        if (!e.visible && !e.instanced) continue;
        // a parameter change may have rewired triangles, UVs or materials; a frame change only moves points
        const bool everything = value || e.changed;
        if (e.changed) e.classify = true;   // (an operator may have come or gone, or its parameters been animated)
        e.changed = false;
        if (!everything && e.timeFixed && e.uploaded && (index++ + turn) % kCheckEvery != 0) continue;
        if (!Upload(m.first, e, everything, err, !everything)) return false;
    }
    return true;
}

// Whether the held mouse button belongs to something other than the view being drawn: a property page's slider, say.
bool DraggingElsewhere() {
    const HWND view = WindowFromDC(wglGetCurrentDC());
    if (const HWND captured = GetCapture()) return captured != view;
    POINT at{};
    return GetCursorPos(&at) && WindowFromPoint(at) != view;
}

// A redraw without any event while a mouse button is held: tools change things during a drag without telling anyone.
// The selection says where to look; meshes whose points moved are updated, and selected ones whose UVs did (the
// texture editor moves those).
bool UpdateDragged(std::string& err) {
    const std::set<uint32_t> selected = SelectedObjects(nullptr);
    bool otherSelected = false;   // a bone, control, lattice, curve...: it may be deforming any mesh
    for (uint32_t id : selected) otherSelected = otherSelected || (!g_meshes.count(id) && !g_instances.count(id));
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!(selected.count(m.first) || otherSelected) || !(e.visible || e.instanced) || !e.object.IsValid()) continue;
        if (!Upload(m.first, e, false, err, true, selected.count(m.first) != 0)) return false;
    }
    return true;
}

}  // namespace

namespace { bool g_released = false; }   // no view draws: changes are not followed, the next redraw reads everything again

void MirrorSceneChanged(MirrorChange what) { if (!g_released) g_pending |= what; }

void MirrorValueChanged(const std::string& name, bool shaderParameter) {
    if (g_released) return;
    // the frame has its own event
    if (name.compare(0, 12, "PlayControl.") == 0) return;
    if (shaderParameter) { g_materialsChanged = true; g_pending |= kTimeChanged; return; }
    // the viewport's own settings are read at every redraw
    if (name.compare(0, 16, "Scene_Root.XsiVk") == 0) { g_pending |= kTimeChanged; return; }
    // what is inherited from the scene root can concern every mesh; so can a change that cannot be told
    if (name.empty() || name.compare(0, 11, "Scene_Root.") == 0 || (name.find(".geomapprox") != std::string::npos)) { g_pending |= kValueChanged; return; }
    g_changedNames.insert(name);
    g_pending |= kTimeChanged;
}

namespace {

DisplaceSettings ReadDisplace();
Property RenderProperty(const wchar_t* name);

// Marks the meshes the changed parameters belong to. A mesh that is only moved or hidden keeps its shape: its points
// are still looked at, as for every mesh (a moved bone, curve or null may be deforming any of them).
void MarkChanged() {
    for (const std::string& changed : g_changedNames) {
        const std::wstring name(CString(changed.c_str()).GetWideString());
        for (auto& m : g_meshes) {
            const std::wstring& own = m.second.name;
            if (own.empty() || name.compare(0, own.size(), own) != 0) continue;
            const std::wstring rest = name.substr(own.size());
            if (rest == L"kine" || rest.compare(0, 5, L"kine.") == 0 || rest.compare(0, 11, L"visibility.") == 0) continue;
            m.second.changed = true;
        }
    }
    g_changedNames.clear();
}

}  // namespace

std::string MirrorStaleReport() {
    int checked = 0, stale = 0;
    std::string names;
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (IsCloud(e.object)) { names += " [" + std::string(e.object.GetName().GetAsciiString()) + ": " + (e.uploaded ? "uploaded, " : "not uploaded, ") + (e.visible ? "visible, " : "hidden, ") + (e.cloudNote.empty() ? "never read" : e.cloudNote) + "]"; continue; }
        if (!(e.visible || e.instanced) || !e.object.IsValid()) continue;
        const PolygonMesh mesh(e.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
        if (!mesh.IsValid()) continue;
        ++checked;
        const long level = SubdivisionOf(e.object);
        const CGeometryAccessor acc = mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, LONG(level));
        CDoubleArray positions;
        acc.GetVertexPositions(positions);
        CFloatArray normals;
        acc.GetNodeNormals(normals);
        if (e.uploaded && level == e.subdivision && Hash(positions) == e.positionsHash && HashFloats(normals) == e.normalsHash && acc.GetTriangleCount() == e.triangleCount) continue;
        if (++stale <= 5) names += std::string(" ") + e.object.GetFullName().GetAsciiString();
    }
    return std::to_string(stale) + " of " + std::to_string(checked) + " meshes out of date" + names;
}

void MirrorReset() { g_reset = true; g_pending |= kListChanged; g_summaries = 0; }

bool MirrorReleased() { return g_released; }

// No view has drawn for a while: the Vulkan copies of the meshes and pictures and the lists here are freed now, and the
// scene is not followed until a view draws again (which reads everything, as after MirrorReset).
void MirrorRelease() {
    InteropClearMeshes(); InteropClearTextures(); InteropClearEnvironment();
    g_placeIds.clear();
    g_meshes.clear(); g_others.clear(); g_models.clear(); g_instances.clear(); g_inModels.clear(); g_unknown.clear(); g_lastObjects.clear(); g_materials.clear(); g_textures.clear(); g_heights.clear(); g_pictures.clear(); g_baked.clear(); g_slopes.clear(); g_curves.clear(); g_reportedMaterials.clear(); g_warned.clear();
    g_environmentFile.clear();
    g_changedNames.clear();
    MirrorReset();
    g_released = true;
}

bool MirrorCamera(const float viewMatrix[16], const float projection[16], int height, uintptr_t view, bool navigating) {
    if (projection[11] == 0.0f || height < 1) {   // a parallel view has no near and far
        if (g_reset) g_camera.valid = false;
        return false;
    }
    auto take = [&]() {
        std::memcpy(g_camera.view, viewMatrix, sizeof g_camera.view);
        std::memcpy(g_camera.projection, projection, sizeof g_camera.projection);
        g_camera.height = height; g_camera.owner = view; g_camera.valid = true;
        ++g_camera.version;
    };
    if (!g_camera.valid || g_reset) { take(); return false; }   // before a new scene is read, so that it is split once
    if (view != g_camera.owner && !navigating) return false;
    g_camera.owner = view;
    float nearest = 1e30f;
    bool split = false;
    for (const auto& m : g_meshes)
        if (m.second.split) { split = true; nearest = (std::min)(nearest, m.second.split->nearest); }
    // has it moved, turned or zoomed enough to matter?
    auto eye = [](const float v[16], float at[3], float ahead[3]) {
        for (int k = 0; k < 3; ++k) {
            at[k] = -(v[k * 4] * v[12] + v[k * 4 + 1] * v[13] + v[k * 4 + 2] * v[14]);
            ahead[k] = -v[k * 4 + 2];
        }
    };
    float a[3], b[3], c[3], d[3];
    eye(g_camera.view, a, b);
    eye(viewMatrix, c, d);
    const float walked = std::sqrt((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2]));
    const float turned = b[0] * d[0] + b[1] * d[1] + b[2] * d[2];
    const float zoom = g_camera.projection[5] != 0.0f ? projection[5] / g_camera.projection[5] : 1.0f;
    const float size = float(height) / float((std::max)(g_camera.height, 1));
    const bool far_ = walked > (nearest < 1e29f ? 0.25f * nearest + 1e-4f : 1e-4f) || turned < 0.978f || zoom > 1.25f || zoom < 0.8f || size > 1.25f || size < 0.8f;
    if (!far_) return false;
    if (navigating || ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)) return split;
    take();
    return false;
}


// ---- volumes drawn this frame, and the density grids made for them ----
std::vector<VolumeItem> g_volumeItems;
std::map<uint32_t, std::string> g_volumeGrids;   // by object: what its grid was made from
std::set<uint32_t> g_volumesUsed;                // objects with a volume in the frame being built

void AddVolume(uint32_t id, const Entry& e, const MATH::CMatrix4& matrix, const VolumeSpec& spec) {
    if (!g_volumesOn) return;
    VolumeItem v{};
    Columns(matrix, v.model);
    for (int k = 0; k < 3; ++k) { v.low[k] = e.low[k]; v.high[k] = e.high[k]; v.colour[k] = spec.colour[k]; v.emission[k] = spec.emission[k]; }
    if (v.high[0] - v.low[0] < 1e-6f || v.high[1] - v.low[1] < 1e-6f || v.high[2] - v.low[2] < 1e-6f) return;   // a flat or empty mesh has no inside
    v.density = spec.graph ? 1.0f : spec.density;
    v.anisotropy = spec.anisotropy;
    v.emissionStrength = spec.emissionStrength;
    for (int k = 0; k < 3; ++k) { v.absorptionColour[k] = spec.absorption[k]; v.blackbody[k] = spec.blackbody[k]; v.absorbed[k] = spec.absorbed[k]; }
    const bool summed = spec.graph && !spec.graph->closures.empty();   // Volume Scatter / Absorption: the grids hold it all
    if (summed) { v.absorptionColour[0] = v.absorptionColour[1] = v.absorptionColour[2] = 1.0f; v.anisotropy = spec.anisotropy; }
    if (spec.graph) {
        // the grid: 64 cells along the longest side, in proportion on the others; made again when the nodes, their values or the box change
        float size[3], longest = 0.0f;
        for (int k = 0; k < 3; ++k) { size[k] = v.high[k] - v.low[k]; longest = (std::max)(longest, size[k]); }
        int dim[3];
        for (int k = 0; k < 3; ++k) dim[k] = (std::min)((std::max)(int(std::lround(float(g_volumeResolution) * size[k] / longest)), 4), g_volumeResolution);
        char box[200];
        snprintf(box, sizeof box, "%.6g %.6g %.6g %.6g %.6g %.6g %d %d %d", v.low[0], v.low[1], v.low[2], v.high[0], v.high[1], v.high[2], dim[0], dim[1], dim[2]);
        const std::string made = spec.key + "|" + box;
        auto known = g_volumeGrids.find(id);
        if (known == g_volumeGrids.end() || known->second != made) {
            std::vector<float> values, colours, emissions, absorbed;
            volgraph::Bake(*spec.graph, v.low, size, dim[0], dim[1], dim[2], values, summed || spec.graph->useColour ? &colours : nullptr,
                           summed || spec.graph->useEmission ? &emissions : nullptr, summed ? &absorbed : nullptr);
            std::string err;
            if (InteropSetVolumeGrid(id, dim[0], dim[1], dim[2], values.data(), err, colours.empty() ? nullptr : colours.data(), emissions.empty() ? nullptr : emissions.data(),
                                     absorbed.empty() ? nullptr : absorbed.data())) g_volumeGrids[id] = made;
            else { Report("volume grid failed: " + err + "\n", true); return; }
        }
        v.grid = id;
    }
    g_volumesUsed.insert(id);
    g_volumeItems.push_back(v);
}
int MirrorPaintRefineIn() {
    const double now = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    double waiting = 0.0;
    for (const auto& a : g_paintAges) if (a.second.coarse) waiting = (std::max)(waiting, kPaintSettle - (now - a.second.born));
    return waiting > 0.0 ? int(waiting) + 30 : 0;
}

bool MirrorShowsVolumes() { return !g_volumeItems.empty(); }

// the grids of objects that no longer show a volume
void ForgetOldGrids() {
    for (auto it = g_volumeGrids.begin(); it != g_volumeGrids.end();) {
        if (g_volumesUsed.count(it->first)) { ++it; continue; }
        InteropRemoveVolumeGrid(it->first);
        it = g_volumeGrids.erase(it);
    }
    g_volumesUsed.clear();
}

namespace {
// Motion blur settings (the XsiVkPostEffects property), read once for each sync: objects and the camera are asked for their place a little
// later (half the shutter), and the renderer blurs along the difference.
struct MotionRead {
    bool on = false;
    double frame = 1.0, later = 0.25;
    float strength = 1.0f, longest = 96.0f;
    int samples = 16;
    float position = 2.0f;
    bool strands = true;    // hair, ICE strands and particles blur by their own movement too (MotionAhead)
    double rate = 30.0;     // the scene's frames a second (ICE velocities are a second)
};
MotionRead g_motion;

MotionRead ReadMotion() {
    MotionRead m;
    const Property settings(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkPostEffects"));
    if (!settings.IsValid()) return m;
    auto number = [&](const wchar_t* name, double fallback) { const CValue v = settings.GetParameterValue(name); return v.IsEmpty() ? fallback : double(v); };
    const CValue wanted = settings.GetParameterValue(L"MotionBlur");
    if (wanted.IsEmpty() || !bool(wanted)) return m;
    double shutter = number(L"MotionShutter", 0.5);
    m.position = float(number(L"MotionPosition", 2.0));
    if (number(L"MotionMatchCycles", 1.0) != 0.0) {   // the Cycles film's shutter, when the scene has Cycles options
        const Property options = RenderProperty(L"Cycles Renderer Options");
        if (options.IsValid()) { const CValue v = options.GetParameterValue(L"film_motion_shutter"); if (!v.IsEmpty()) shutter = double(v); const CValue pos = options.GetParameterValue(L"film_motion_position"); if (!pos.IsEmpty()) m.position = float(double(pos)); }
    }
    if (shutter <= 0.0) return m;
    const Property pc(Application().GetActiveProject().GetProperties().GetItem(L"Play Control"));
    if (!pc.IsValid()) return m;
    const CValue now = pc.GetParameterValue(L"current");
    m.on = !now.IsEmpty();
    m.frame = m.on ? double(now) : 1.0;
    m.later = shutter / 2.0;   // blurred around the frame; the one-sided difference to here, doubled, is the whole shutter
    m.strength = float(number(L"MotionStrength", 1.0));
    m.longest = float(number(L"MotionLongest", 96.0));
    m.samples = int(number(L"MotionSamples", 16));
    m.strands = number(L"MotionStrands", 1.0) != 0.0;
    const CValue rate = pc.GetParameterValue(L"Rate");
    if (!rate.IsEmpty() && double(rate) > 0.0) m.rate = double(rate);
    return m;
}

bool MotionLaterTime(double& when) {
    if (!g_motion.on) return false;
    when = g_motion.frame + g_motion.later;
    return true;
}

// Hair, ICE strands and particles cannot be read at another time: their later points are worked out from their velocity or how
// they moved, `frames` (or `seconds`) after `frame`, the frame now. False when they are not blurred.
bool MotionAhead(double& frames, double& seconds, double& frame) {
    if (!g_motion.on || !g_motion.strands) return false;
    frames = g_motion.later; seconds = g_motion.later / g_motion.rate; frame = g_motion.frame;
    return true;
}

bool SameMatrix(const float a[16], const float b[16]) {
    for (int i = 0; i < 16; ++i) if (std::fabs(a[i] - b[i]) > 1e-5f * (1.0f + std::fabs(a[i]))) return false;
    return true;
}
}  // namespace

bool MirrorSync(std::vector<DrawItem>& items, std::string& err, const char** work, bool navigating, const MirrorFilter& leftOut) {
    if (g_phases.on) ++g_phases.syncs;
    PhaseTimer timer(kSettings);
    // the current frame: objects' places are asked for it (the parameter is kept: looking it up is slow)
    static Parameter current;
    if (!current.IsValid()) {
        const Property pc(Application().GetActiveProject().GetProperties().GetItem(L"Play Control"));
        if (pc.IsValid()) current = pc.GetParameters().GetItem(L"current");
    }
    const CValue nowValue = current.IsValid() ? current.GetValue() : CValue();
    const bool haveFrame = !nowValue.IsEmpty();
    const double frameNow = haveFrame ? double(nowValue) : 1.0;
    g_motion = ReadMotion();
    const auto t0 = std::chrono::steady_clock::now();
    g_released = false;
    if (g_reset) {
        InteropClearMeshes(); InteropClearTextures();
        g_placeIds.clear();
        g_meshes.clear(); g_others.clear(); g_models.clear(); g_instances.clear(); g_inModels.clear(); g_unknown.clear(); g_lastObjects.clear(); g_materials.clear(); g_textures.clear(); g_heights.clear(); g_pictures.clear(); g_baked.clear(); g_slopes.clear(); g_curves.clear(); g_reportedMaterials.clear(); g_warned.clear();
        InteropClearEnvironment(); g_environmentFile.clear();
        g_reset = false;
        g_cardFailed = false;
    }
    timer.Lap(kListCheck);
    if (!(g_pending & kListChanged) && ListIsStale()) g_pending |= kListChanged;
    timer.Lap(kSettings);
    {
        const DisplaceSettings now = ReadDisplace();
        bool colours = true;
        const Property effects(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEffects"));
        if (effects.IsValid()) { const CValue v = effects.GetParameterValue(L"VertexColours"); if (!v.IsEmpty()) colours = bool(v); }
        g_instancing = true;
        if (effects.IsValid()) { const CValue v = effects.GetParameterValue(L"Instancing"); if (!v.IsEmpty()) g_instancing = bool(v); }
        bool volumesOn = true;
        int volumeSteps = 40, volumeResolution = 64;
        if (effects.IsValid()) {
            const CValue on = effects.GetParameterValue(L"Volumes"), steps = effects.GetParameterValue(L"VolumeSteps"), res = effects.GetParameterValue(L"VolumeResolution");
            if (!on.IsEmpty()) volumesOn = bool(on);
            if (!steps.IsEmpty()) volumeSteps = int(LONG(steps));
            if (!res.IsEmpty()) volumeResolution = int(LONG(res));
        }
        volumeResolution = (std::min)((std::max)(volumeResolution, 16), 128);
        if (volumesOn != g_volumesOn || volumeSteps != g_volumeSteps || volumeResolution != g_volumeResolution) {
            g_volumesOn = volumesOn; g_volumeSteps = volumeSteps; g_volumeResolution = volumeResolution;
            g_pending |= kTimeChanged;
        }
        {
            int paintSide = 1024;
            if (effects.IsValid()) { const CValue v = effects.GetParameterValue(L"ProceduralResolution"); if (!v.IsEmpty()) paintSide = int(LONG(v)); }
            paintSide = (std::min)((std::max)(paintSide, 128), 4096);
            if (paintSide != g_paintSide) {   // every procedural picture is painted again at the new size
                g_paintSide = paintSide;
                g_materialsChanged = true;
                for (auto& m : g_meshes) m.second.changed = true;
                g_pending |= kTimeChanged;
            }
        }
        InteropSetVolumeSteps(g_volumeSteps);
        if (colours != g_vertexColours) {
            g_vertexColours = colours;
            for (auto& m : g_meshes) { m.second.coloursRead = false; m.second.changed = true; }
            g_pending |= kTimeChanged;
        }
        if (now.on != g_displace.on || now.cycles != g_displace.cycles || now.budget != g_displace.budget) {
            g_displace = now;
            for (auto& m : g_meshes) m.second.changed = true;
            g_pending |= kTimeChanged;
        }
    }
    {   // pictures painted small are painted again at full size once their nodes have stopped changing
        g_paintNow = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        bool due = false;
        for (auto it = g_paintAges.begin(); it != g_paintAges.end();) {
            const double left = kPaintSettle - (g_paintNow - it->second.born);
            if (it->second.coarse && left <= 0.0) { it->second.coarse = false; due = true; }
            if (!it->second.coarse && g_paintNow - it->second.born > 20000.0 && g_paintAges.size() > 256) it = g_paintAges.erase(it); else ++it;
        }
        if (due) {
            g_materialsChanged = true;
            for (auto& m : g_meshes) m.second.changed = true;
            g_pending |= kTimeChanged;
        }
    }
    if (g_usesSceneTime) {   // a Scene Time node: a new frame counts as a value change
        const Property pc(Application().GetActiveProject().GetProperties().GetItem(L"Play Control"));
        const CValue at = pc.IsValid() ? pc.GetParameterValue(L"current") : CValue();
        if (!at.IsEmpty() && double(at) != g_sceneTimeFrame) { g_pending |= kValueChanged; g_usesSceneTime = false; }
    }
    const int what = g_pending;
    g_pending = 0;
    if (what) g_exportNumbered = false;   // (objects added, removed, hidden: the numbers behind their random values)
    // whatever way this ends, the pictures asked for here are in place before anything is drawn or cleared
    struct Pictures { ~Pictures() { FinishPictures(); } } pictures;
    timer.Lap(kMaterials);
    if (CurvesChanged()) g_materialsChanged = true;
    if (g_materialsChanged && !(what & (kListChanged | kValueChanged))) RefreshMaterials();
    g_materialsChanged = false;
    MarkChanged();
    timer.Lap(kMeshes);
    const double meshesStart = g_phases.on ? PhaseNow() : 0.0;
    const bool full = (what & kListChanged) != 0;
    if (full) {
        *work = "rescan";
        if (!Rescan(err)) return false;
    } else if (what) {
        *work = (what & kValueChanged) ? "value" : "time";
        if (!Update(what, err)) return false;
    } else if (!navigating && ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)) {
        *work = "drag";
        // Softimage reports a scrubbed slider's value only when it is let go: until then the materials are read at
        // every redraw (a mesh whose material takes other UVs is read at the next one)
        if (DraggingElsewhere()) RefreshMaterials();
        if (!UpdateDragged(err)) return false;
    } else {
        *work = "idle";
    }
    // meshes split for an earlier camera
    if (g_camera.valid)
        for (auto& m : g_meshes) {
            Entry& e = m.second;
            if (!e.split || !e.input || e.instanced || !e.visible || e.splitCamera == g_camera.version || !e.object.IsValid()) continue;
            *work = "displace";
            if (!SplitMesh(m.first, e, false, err)) return false;
        }
    // objects whose pictures hold their place, number or colour: painted again when that has changed
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!e.placeUse || !e.uploaded || !e.visible || !e.object.IsValid() || PlaceKey(e.object, e.placeUse) == e.placeKey) continue;
        *work = "repaint";
        if (!Upload(m.first, e, false, err)) return false;
    }
    FinishPictures();
    // (the sub-phases inside were counted twice: "meshes" is the whole, the indented ones its parts)
    if (g_phases.on) { g_phases.ms[kMeshes] += PhaseNow() - meshesStart; timer.start = PhaseNow(); }
    timer.phase = kIsolation;
    if (g_trace) Trace(what != 0);
    g_leftOut.clear();
    if (leftOut) {
        IsolationCandidates candidates;
        for (const auto& m : g_meshes) if (m.second.visible && m.second.object.IsValid()) candidates.push_back({m.first, m.second.object.GetRef()});
        for (const auto& i : g_instances) if (i.second.visible && i.second.object.IsValid()) candidates.push_back({i.first, i.second.object.GetRef()});
        for (const Other& o : g_others) {
            if (!o.visible || !o.object.IsValid()) continue;
            const uint32_t id = uint32_t(o.object.GetObjectID());
            if (!g_instances.count(id)) candidates.push_back({id, o.object.GetRef()});
        }
        g_leftOut = leftOut(candidates);
    }
    timer.Lap(kDrawList);
    items.clear();
    g_volumeItems.clear();
    long vertices = 0, triangles = 0;
    size_t meshes = 0;
    auto add = [&](uint32_t id, const Entry& e, const MATH::CMatrix4& matrix, const KinematicState* mover = nullptr, uint32_t instances = 0) {
        DrawItem d{};
        d.mesh = id;
        d.instances = instances;
        Columns(matrix, d.model);
        if (g_motion.on && mover) {   // where the object will be a little later
            Columns(mover->GetTransform(CTime(g_motion.frame + g_motion.later)).GetMatrix4(), d.modelLater);
            d.moving = !SameMatrix(d.model, d.modelLater);
        }
        bool volumeKept = false;
        for (size_t p = 0; p < e.parts.size(); ++p) {
            const Part& part = e.parts[p];
            if (!part.count) continue;
            const auto found = g_materials.find(part.material);
            static const MaterialInfo plain;
            const MaterialInfo& info = found != g_materials.end() ? found->second : plain;
            if (info.volume) {   // a volume object: its box is marched through, and the mesh itself is not drawn unless it has a surface too
                if (!volumeKept) { volumeKept = true; AddVolume(id, e, matrix, *info.volume); }
                if (!info.volume->surfaceToo) continue;
            }
            std::memcpy(d.color, info.color, sizeof d.color);
            d.texture = info.texture; d.normalMap = info.normalMap; d.specularMap = info.specularMap; d.shininess = info.shininess;
            std::memcpy(d.specular, info.specular, sizeof d.specular);
            d.pbr = info.pbr ? 1 : 0; d.invertGreen = info.flipGreen ? 1 : 0;
            d.bakedNormals = info.bakedNormals; d.bumpSlope = info.bumpSlope;
            d.roughness = info.roughness; d.metallic = info.metallic; d.heightScale = info.heightScale;
            d.roughnessMap = info.roughnessMap; d.metallicMap = info.metallicMap; d.aoMap = info.aoMap; d.heightMap = info.heightMap;
            d.alphaMode = info.alphaMode; d.alphaMap = info.alphaMap; d.alphaGrey = info.alphaGrey; d.alpha = info.alpha; d.alphaCutoff = info.alphaCutoff; d.emissiveMap = info.emissiveMap; d.aoStrength = info.aoStrength; d.normalScale = info.normalScale; d.packedMaps = info.packedMaps;
            d.subsurface = info.subsurface; d.specularBias = info.specularBias;
            d.coat = info.coat; d.coatRoughness = info.coatRoughness; d.coatIor = info.coatIor; d.sheen = info.sheen; d.sheenRoughness = info.sheenRoughness;
            d.anisotropy = info.anisotropy; d.anisotropyRotation = info.anisotropyRotation;
            std::memcpy(d.coatTint, info.coatTint, sizeof d.coatTint); std::memcpy(d.sheenTint, info.sheenTint, sizeof d.sheenTint);
            std::memcpy(d.edgeTint, info.edgeTint, sizeof d.edgeTint); d.diffuseShare = info.diffuseShare; d.sheenKind = info.sheenKind; std::memcpy(d.toon, info.toon, sizeof d.toon); std::memcpy(d.hair, info.hair, 4 * sizeof(float)); std::memcpy(d.hairB, info.hair + 4, 4 * sizeof(float)); std::memcpy(d.hairC, info.hair + 8, 4 * sizeof(float)); d.hairC[3] = e.strands ? 1.0f : 0.0f; std::memcpy(d.translucent, info.translucent, sizeof d.translucent);
            std::memcpy(d.tile, info.tile, sizeof d.tile); std::memcpy(d.tileB, info.tileB, sizeof d.tileB); std::memcpy(d.tileMask, info.tileMask, sizeof d.tileMask);
            d.angleMap = info.angleMap; std::memcpy(d.angle, info.angle, sizeof d.angle);
            if (info.paint && info.paint->deep && p < e.painted.size()) {   // painted on this object
                const PartPaint& own = e.painted[p];
                if (own.texture[PaintColour]) d.texture = own.texture[PaintColour];
                if (own.texture[PaintRoughness]) d.roughnessMap = own.texture[PaintRoughness];
                if (own.texture[PaintMetallic]) d.metallicMap = own.texture[PaintMetallic];
                if (own.texture[PaintAlpha]) d.alphaMap = own.texture[PaintAlpha];
                if (own.texture[PaintEmission]) d.emissiveMap = own.texture[PaintEmission];
                if (own.angleMap) d.angleMap = own.angleMap;
            }
            const float slope = info.paint && info.paint->deep && p < e.painted.size() && info.paint->use[PaintBump] ? e.painted[p].steepest : 0.0f;
            d.mask = info.mask; d.textureB = info.textureB; d.normalB = info.normalB; d.roughnessB = info.roughnessB;
            if (slope > 0.0f) { d.normalB = e.painted[p].texture[PaintBump]; d.bumpSlope = slope; }   // this object's own heights
            if (info.paint && info.paint->deep && p < e.painted.size() && info.paint->use[PaintNormal] && e.painted[p].texture[PaintNormal]) { d.normalB = e.painted[p].texture[PaintNormal]; d.bumpSlope = -5.0f; }
            std::memcpy(d.subsurfaceColor, info.subsurfaceColor, sizeof d.subsurfaceColor);
            std::memcpy(d.subsurfaceRadius, info.subsurfaceRadius, sizeof d.subsurfaceRadius);
            std::memcpy(d.emission, info.emission, sizeof d.emission);
            if (info.paint && info.paint->deep && p < e.painted.size() && e.painted[p].texture[PaintEmission])   // this object's picture, at its own strength
                for (int k = 0; k < 3; ++k) d.emission[k] *= e.painted[p].strength / info.paintStrength;
            std::memcpy(d.mirror, info.mirror, sizeof d.mirror);
            std::memcpy(d.snow, info.snow, sizeof d.snow);
            d.transmission = info.transmission; d.ior = info.ior; std::memcpy(d.specularShade, info.specularShade, sizeof d.specularShade);
            if (e.split && p < e.split->ranges.size()) { d.firstIndex = e.split->ranges[p].first; d.indexCount = e.split->ranges[p].count; }
            else { d.firstIndex = part.first; d.indexCount = part.count; }
            items.push_back(d);
        }
        ++meshes;
        vertices += e.vertexCount; triangles += e.triangleCount;
    };
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!e.visible || !e.uploaded || !e.object.IsValid() || g_leftOut.count(m.first)) continue;
        MATH::CMatrix4 matrix;
        {
            PhaseTimer transform(kTransforms);   // (a part of "draw list")
            // A KinematicState kept from an earlier frame still gives the place of then, unless asked for a time; asked for
            // the current frame it gives what XSI shows (an animated object moved without a key too). Asking anew for
            // the state each frame is ten times slower.
            if (!e.global.IsValid()) e.global = e.object.GetKinematics().GetGlobal();
            matrix = haveFrame ? e.global.GetTransform(CTime(frameNow)).GetMatrix4() : e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
        }
        add(m.first, e, matrix, std::addressof(e.global));
    }
    // ICE instances: each instanced mesh where its particle puts it. A mesh keeps its place relative to the instanced
    // object (its root), and the root's place is replaced by the particle's in the cloud: member * root^-1 * particle * cloud.
    // With instancing a mesh's instances in a cloud are one item at the cloud's place, drawn at each of the places
    // member * root^-1 * particle in it, and blurred by how the cloud moves and how each particle does (UploadCloud).
    std::set<uint32_t> placesDrawn;
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (e.copies.empty() || !e.visible || !e.object.IsValid() || g_leftOut.count(m.first)) continue;
        if (!e.global.IsValid()) e.global = e.object.GetKinematics().GetGlobal();
        const MATH::CMatrix4 cloud = haveFrame ? e.global.GetTransform(CTime(frameNow)).GetMatrix4() : e.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
        std::map<uint32_t, std::vector<std::pair<uint32_t, MATH::CMatrix4>>> relative;   // by master: its meshes, placed relative to it
        for (const auto& master : e.masters) {
            if (!master.second.root.IsValid()) continue;
            MATH::CMatrix4 rootInverse = master.second.root.GetKinematics().GetGlobal().GetTransform().GetMatrix4();   // (asked anew: the current place)
            if (!rootInverse.InvertInPlace()) continue;
            auto& list = relative[master.first];
            for (uint32_t member : master.second.members) {
                Entry& shown = g_meshes[member];
                if (!shown.uploaded || !shown.object.IsValid()) continue;
                if (!shown.global.IsValid()) shown.global = shown.object.GetKinematics().GetGlobal();
                MATH::CMatrix4 at;
                at.Mul((haveFrame ? shown.global.GetTransform(CTime(frameNow)) : shown.object.GetKinematics().GetGlobal().GetTransform()).GetMatrix4(), rootInverse);
                list.push_back({member, at});
            }
        }
        if (g_instancing) {
            std::map<uint32_t, std::vector<const ParticleCopy*>> byMaster;
            for (const ParticleCopy& copy : e.copies) byMaster[copy.master].push_back(&copy);
            const bool blur = g_motion.on && g_motion.strands;
            std::vector<float> places, later;
            for (const auto& master : relative) {
                const auto found = byMaster.find(master.first);
                if (found == byMaster.end()) continue;
                const std::vector<const ParticleCopy*>& copies = found->second;
                bool moves = false;
                if (blur) for (const ParticleCopy* copy : copies) moves = moves || copy->moves;
                for (const auto& member : master.second) {
                    const Entry& shown = g_meshes[member.first];
                    bool volume = false;   // (a volume's box is placed on its own: such a mesh is not instanced)
                    for (const Part& part : shown.parts) {
                        const auto info = g_materials.find(part.material);
                        if (info != g_materials.end() && info->second.volume) volume = true;
                    }
                    if (volume) {
                        for (const ParticleCopy* copy : copies) {
                            MATH::CMatrix4 placed, matrix;
                            placed.Mul(copy->local, cloud);
                            matrix.Mul(member.second, placed);
                            add(member.first, shown, matrix);
                        }
                        continue;
                    }
                    places.resize(copies.size() * 16);
                    later.resize(moves ? copies.size() * 16 : 0);
                    for (size_t k = 0; k < copies.size(); ++k) {
                        MATH::CMatrix4 at;
                        at.Mul(member.second, copies[k]->local);
                        Columns(at, &places[k * 16]);
                        if (!moves) continue;
                        at.Mul(member.second, copies[k]->later);
                        Columns(at, &later[k * 16]);
                    }
                    uint32_t& place = g_placeIds[{m.first, member.first}];
                    if (!place) place = g_nextPlaceId++;
                    placesDrawn.insert(place);
                    InteropSetInstances(place, places.data(), moves ? later.data() : nullptr, uint32_t(copies.size()));
                    add(member.first, shown, cloud, std::addressof(e.global), place);
                    // (counted as the items they stand for)
                    const size_t more = copies.size() - 1;
                    meshes += more; vertices += long(more) * shown.vertexCount; triangles += long(more) * shown.triangleCount;
                }
            }
            continue;
        }
        for (const ParticleCopy& copy : e.copies) {
            const auto found = relative.find(copy.master);
            if (found == relative.end()) continue;
            MATH::CMatrix4 placed;
            placed.Mul(copy.local, cloud);
            for (const auto& member : found->second) {
                MATH::CMatrix4 matrix;
                matrix.Mul(member.second, placed);
                add(member.first, g_meshes[member.first], matrix);
            }
        }
    }
    for (auto p = g_placeIds.begin(); p != g_placeIds.end();) {   // clouds and meshes no longer drawn so
        if (placesDrawn.count(p->second)) { ++p; continue; }
        InteropRemoveInstances(p->second);
        p = g_placeIds.erase(p);
    }
    // what the instances show: the same meshes, each at the place its instance gives it
    for (const auto& i : g_instances) {
        if (!i.second.object.IsValid() || !i.second.visible || g_leftOut.count(i.first)) continue;
        const Placed place = PlacedAt(i.second.object.GetKinematics().GetGlobal().GetTransform());
        WalkInstance(i.second, &place, 0, [&](uint32_t id, const Placed* at) {
            const Entry& e = g_meshes[id];
            if (e.uploaded) add(id, e, at->matrix);
        });
    }
    InteropSetVolumes(g_volumeItems);
    ForgetOldGrids();
    if (full && !items.empty() && g_summaries < 5) {
        ++g_summaries;
        char line[200];
        snprintf(line, sizeof line, "mirror: %zu meshes drawn (%zu material parts), %ld vertices, %ld triangles, synced in %.1f ms\n", meshes, items.size(), vertices, triangles,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        Report(line, true);
    }
    return true;
}

void MirrorPhasesOn(bool on) { g_phases = PhaseTimes{}; g_phases.on = on; }

std::string MirrorPhaseText() {
    if (!g_phases.syncs) return std::string();
    size_t fixed = 0;
    for (const auto& m : g_meshes) fixed += m.second.timeFixed ? 1 : 0;
    std::string text = "reading the scene, average ms per redraw (" + std::to_string(g_phases.meshesRead / g_phases.syncs) + " meshes read each; " + std::to_string(fixed) + " of " +
                       std::to_string(g_meshes.size()) + " meshes do not change shape with time, and are read at a frame change only now and then):\n";
    for (int p = 0; p < kPhases; ++p) {
        char line[96];
        snprintf(line, sizeof line, "  %-14s %8.2f\n", kPhaseNames[p], g_phases.ms[p] / g_phases.syncs);
        text += line;
    }
    return text;
}

std::string MirrorInstanceReport() {
    const CRefArray all = Application().GetActiveSceneRoot().FindChildren2(L"", L"", CStringArray(), true);
    g_meshes.clear();
    for (LONG i = 0; i < all.GetCount(); ++i) {
        const X3DObject o(all[i]);
        if (!o.IsValid() || !IsMeshObject(o)) continue;
        Entry& e = g_meshes[uint32_t(o.GetObjectID())];
        e.object = o; e.visibility = VisibilityOf(o); e.hideMaster = HideMasterOf(o);
    }
    ListInstances(all);
    MarkInstanced();
    std::string out;
    auto line = [&](const char* kind, const X3DObject& shownBy, uint32_t id, const MATH::CMatrix4& m) {
        out += std::string(kind) + "|" + shownBy.GetFullName().GetAsciiString() + "|" + g_meshes[id].object.GetFullName().GetAsciiString() + "|";
        for (short r = 0; r < 4; ++r) for (short c = 0; c < 4; ++c) { char n[32]; snprintf(n, sizeof n, "%.9g ", m.GetValue(r, c)); out += n; }
        out += "\n";
    };
    for (const auto& m : g_meshes)
        if (SelfVisible(m.first, m.second)) line("mesh", m.second.object, m.first, m.second.object.GetKinematics().GetGlobal().GetTransform().GetMatrix4());
    for (const auto& i : g_instances) {
        if (!i.second.visible) continue;
        const Placed place = PlacedAt(i.second.object.GetKinematics().GetGlobal().GetTransform());
        WalkInstance(i.second, &place, 0, [&](uint32_t id, const Placed* at) { line("shown", i.second.object, id, at->matrix); });
    }
    MirrorReset();   // the live view lists everything again
    return out;
}

void MirrorTraceToggle() {
    g_trace = !g_trace;
    g_traceLines = 0; g_traceSame = 0; g_traceLast.clear(); g_traceHashes.clear();
    Report(g_trace ? "trace ON\n" : "trace OFF\n", true);
}

namespace {

// ---- Match Cycles: when the Sycles add-on's renderer is the scene's renderer, the view uses its lights, world,
// exposure and view transform ----
struct MatchSettings {
    bool on = false;
    bool transparent = false;     // the render leaves the background empty
    bool applyToPictures = true;  // the colour management is applied to pictures that are not linear
    double filmExposure = 1.0, exposure = 0.0, gamma = 1.0;
    int mode = 0, display = 0, view = 0, look = 0;   // mode 0: plain sRGB, 1: the OpenColorIO configuration
    std::string why;              // what switched it on, or why it is off
};

// A property of the render settings: the current pass's own, else the one all passes share.
Property RenderProperty(const wchar_t* name) {
    const Scene scene = Application().GetActiveProject().GetActiveScene();
    const Pass pass = scene.GetActivePass();
    if (pass.IsValid()) {
        const Property own(pass.GetProperties().GetItem(name));
        if (own.IsValid()) return own;
    }
    return Property(scene.GetPassContainer().GetProperties().GetItem(name));
}

std::wstring TextOf(const wchar_t* parameter) {
    CRef found;
    if (found.Set(parameter) != CStatus::OK) return std::wstring();
    const CValue v = Parameter(found).GetValue();
    return v.IsEmpty() ? std::wstring() : std::wstring(CString(v).GetWideString());
}

// Where Cycles has been chosen as the renderer, "" if nowhere: a view's Render Region has a renderer of its own, as
// has the pass; left empty, both follow the render options of the scene.
std::string CyclesChosenBy() {
    const wchar_t* const cycles = L"Cycles Renderer";
    for (const wchar_t view : {L'A', L'B', L'C', L'D'})
        if (TextOf((std::wstring(L"Views.View") + view + L".RenderRegion.Renderer").c_str()) == cycles) return "a Render Region renders with Cycles";
    const Pass pass = Application().GetActiveProject().GetActiveScene().GetActivePass();
    if (pass.IsValid()) {
        const CValue own = pass.GetParameterValue(L"Renderer");
        if (!own.IsEmpty() && !CString(own).IsEmpty()) return CString(own) == cycles ? "the pass renders with Cycles" : "";
    }
    const Property general = RenderProperty(L"Scene Render Options");
    return general.IsValid() && CString(general.GetParameterValue(L"Renderer")) == cycles ? "the scene renders with Cycles" : "";
}

MatchSettings ReadMatch() {
    MatchSettings m;
    const Property effects(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEffects"));
    if (effects.IsValid()) {
        const CValue wanted = effects.GetParameterValue(L"MatchCycles");
        if (!wanted.IsEmpty() && !bool(wanted)) { m.why = "switched off"; return m; }
    }
    const std::string chosen = CyclesChosenBy();
    if (chosen.empty()) { m.why = "Cycles is not the renderer of the scene, the pass or a Render Region"; return m; }
    const Property options = RenderProperty(L"Cycles Renderer Options");
    if (!options.IsValid()) { m.why = "the scene has no Cycles Renderer Options"; return m; }
    m.why = chosen;
    auto number = [&](const wchar_t* name, double fallback) {
        const CValue v = options.GetParameterValue(name);
        return v.IsEmpty() ? fallback : double(v);
    };
    m.on = true;
    m.transparent = number(L"film_transparent", 0) != 0;
    m.applyToPictures = number(L"cm_apply_to_ldr", 1) != 0;
    m.filmExposure = number(L"film_exposure", 1.0);
    m.mode = int(number(L"cm_mode", 0));
    m.display = int(number(L"cm_display_index", 0));
    m.view = int(number(L"cm_view_index", 0));
    m.look = int(number(L"cm_look_index", 0));
    m.exposure = number(L"cm_exposure", 0.0);
    m.gamma = number(L"cm_gamma", 1.0);
    return m;
}

DisplaceSettings ReadDisplace() {
    DisplaceSettings s;
    const Property effects(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEffects"));
    if (effects.IsValid()) {
        const CValue wanted = effects.GetParameterValue(L"Displacement"), most = effects.GetParameterValue(L"DisplacementTriangles");
        if (!wanted.IsEmpty()) s.on = bool(wanted);
        if (!most.IsEmpty()) s.budget = size_t((std::max)(LONG(most), LONG(1))) * 1000;
    }
    const Property options = RenderProperty(L"Cycles Renderer Options");
    if (options.IsValid()) {
        const CValue method = options.GetParameterValue(L"options_displacement_method");
        if (!method.IsEmpty()) s.cycles = LONG(method) != 0;   // 0: bump only
    }
    return s;
}

void ColourOf(const Parameter& colour, float out[3]) {
    const wchar_t* parts[3] = {L"red", L"green", L"blue"};
    for (int k = 0; k < 3 && colour.IsValid(); ++k) {
        const Parameter part = colour.GetParameter(parts[k]);
        if (part.IsValid()) out[k] = float(double(part.GetValue()));
    }
}

double Number(const Primitive& primitive, const wchar_t* name, double fallback) {
    const CValue v = primitive.GetParameterValue(name);
    return v.IsEmpty() ? fallback : double(v);
}

// IES profiles of lights: the pictures made of the files (IES Texture on a light's Strength). A picture is kept by file and
// time of writing (an edited file is read again); the view's set is the ones this frame's lights use, in order of use.
std::map<std::string, std::vector<float>> g_iesCache;
std::vector<std::string> g_iesFrame, g_iesUploaded;   // keys: this frame's set, and the set the renderer holds

// 1 + the place of the profile that IES Texture node `node` gives, 0 when it cannot be read (note says why). `amount`: its Strength.
int IesSlotOf(const Shader& node, std::string& note, double& amount) {
    const CParameterRefArray& ins = node.GetParameters();
    const Parameter path(ins.GetItem(L"FilePath")), strength(ins.GetItem(L"Strength")), vector(ins.GetItem(L"Vector"));
    if (!path.IsValid()) return 0;
    const std::wstring file = path.GetValue().GetAsText().GetWideString();
    amount = strength.IsValid() ? double(strength.GetValue()) : 1.0;
    if (vector.IsValid() && vector.GetSource().IsValid()) note = "IES Texture's wired Vector is not followed (the light's own direction is used)";
    if (strength.IsValid() && strength.GetSource().IsValid()) note = "IES Texture's wired Strength is not followed (its number is used)";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (file.empty() || !GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &info)) { note = "IES file not found: drawn without it"; return 0; }
    char stamp[48];
    snprintf(stamp, sizeof stamp, "|%lu.%lu", (unsigned long)info.ftLastWriteTime.dwHighDateTime, (unsigned long)info.ftLastWriteTime.dwLowDateTime);
    const std::string name = std::string(CString(file.c_str()).GetAsciiString()) + stamp;
    for (size_t i = 0; i < g_iesFrame.size(); ++i) if (g_iesFrame[i] == name) return int(i) + 1;
    if (g_iesFrame.size() >= size_t(kMaxIes)) { note = "more IES profiles than the view takes"; return 0; }
    if (!g_iesCache.count(name)) {
        std::ifstream in(file, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        IESFile profile;
        if (!in || !profile.load(text.str())) { note = "not an IES profile: drawn without it"; return 0; }
        if (g_iesCache.size() >= 64) g_iesCache.clear();
        std::vector<float>& picture = g_iesCache[name];
        picture.resize(size_t(kIesWidth) * kIesHeight);
        profile.bake(kIesWidth, kIesHeight, 1.0f, picture.data());
    }
    g_iesFrame.push_back(name);
    return int(g_iesFrame.size());
}

// A Sycles light: its shape from the object, its colour from the cycEmission shader (without one it gives no light).
bool CyclesLight(const Other& o, const CString& type, RenderLight& light, std::string& note) {
    if (type == L"cyclesPoint") light.kind = kRenderPoint;
    else if (type == L"cyclesSun") light.kind = kRenderSun;
    else if (type == L"cyclesSpot") light.kind = kRenderSpot;
    else if (type == L"cyclesArea") light.kind = kRenderArea;
    else return false;
    const Shader emission = SurfaceShader(o.object.GetMaterial());
    if (!IsProgram(emission, "CyclesEmission")) { note = "no cycEmission on its Surface: dark, as in the render"; return false; }
    const CParameterRefArray& inputs = emission.GetParameters();
    light.colour[0] = light.colour[1] = light.colour[2] = 1.0f;
    ColourOf(Parameter(inputs.GetItem(L"Color")), light.colour);
    const Parameter strength(inputs.GetItem(L"Strength"));
    double amount = strength.IsValid() ? double(strength.GetValue()) : 1.0;
    if (strength.IsValid() && strength.GetSource().IsValid()) {   // an IES Texture on the Strength: its Fac is the strength
        const Parameter port(strength.GetSource());
        const Shader node(port.IsValid() ? port.GetParent() : CRef());
        if (IsProgram(node, "CyclesIESTexture") && (light.kind == kRenderPoint || light.kind == kRenderSpot)) {
            double scale = 1.0;
            light.ies = IesSlotOf(node, note, scale);
            if (light.ies > 0) amount = scale;
            else if (note.empty()) note = "IES Texture could not be read";
        }
    }
    for (float& c : light.colour) c *= float(amount);
    const Primitive shape = o.object.GetActivePrimitive();
    light.power = float(Number(shape, L"power", 0.0));
    light.radius = float(Number(shape, L"size", 0.0));
    light.spotDegrees = float(Number(shape, L"spot_angle", 45.0));
    light.spotBlend = float(Number(shape, L"spot_smooth", 0.15));
    light.width = float(Number(shape, L"sizeU", 1.0));
    light.height = float(Number(shape, L"sizeV", 1.0));
    light.ellipse = int(Number(shape, L"shape", 0.0)) == 1 ? 1 : 0;
    light.spreadDegrees = float(Number(shape, L"spread", 180.0));
    return true;
}

// One of Softimage's own lights, converted as Sycles converts it: intensity I and colour make 250 I watts (an
// infinite light: I watts per square metre); a spot fades in over its shader's `factor` share of the cone; a light
// with Area switched on is an area light of the area's size.
void SoftimageLight(const Light& source, const OGLLight& ogl, const X3DObject& object, RenderLight& light) {
    const Primitive shape = object.GetActivePrimitive();
    const int type = int(Number(shape, L"Type", double(ogl.GetType())));
    light.kind = type == 0 ? kRenderPoint : type == 2 ? kRenderSpot : kRenderSun;
    const CColor c = ogl.GetColor();
    light.colour[0] = float(c.r); light.colour[1] = float(c.g); light.colour[2] = float(c.b);
    double intensity = 1.0;
    light.spotBlend = 0.15f;
    const CRefArray shaders = source.GetShaders();
    for (LONG i = 0; i < shaders.GetCount(); ++i) {
        const Shader shader(shaders[i]);
        if (!shader.IsValid()) continue;
        const CParameterRefArray& inputs = shader.GetParameters();
        const Parameter strength(inputs.GetItem(L"intensity"));
        if (!strength.IsValid()) continue;
        intensity = double(strength.GetValue());
        ColourOf(Parameter(inputs.GetItem(L"color")), light.colour);
        const Parameter factor(inputs.GetItem(L"factor"));
        if (factor.IsValid()) light.spotBlend = float(double(factor.GetValue()));
        break;
    }
    light.power = float(light.kind == kRenderSun ? intensity : 250.0 * intensity);
    light.spotDegrees = float(Number(shape, L"LightCone", ogl.GetConeAngle()));
    light.radius = 0.01f;
    const int geometry = int(Number(shape, L"LightAreaGeom", 1.0));
    if (light.kind != kRenderSun && Number(shape, L"LightArea", 0.0) != 0 && (geometry == 1 || geometry == 2)) {
        light.kind = kRenderArea;
        light.width = float(Number(shape, L"LightAreaXformSX", 1.0));
        light.height = float(Number(shape, L"LightAreaXformSY", 1.0));
        light.ellipse = geometry == 2 ? 1 : 0;
        light.spreadDegrees = 180.0f;
    }
}

// (a report names the first lights only: a scene of many lights reads each of them at every redraw, and writing out every one
// there would cost more than reading it)
constexpr int kLightsReported = 16;

// Every object that may give light: the scene's own, then a model's again at each of its instances. `at` is where an
// instance puts it (null: where it stands).
template <class Visit> void ForEachLight(const Visit& visit) {
    for (const Other& o : g_others) visit(o, static_cast<const Placed*>(nullptr));
    for (const auto& i : g_instances) {
        if (!i.second.object.IsValid() || !i.second.visible) continue;
        const Placed place = PlacedAt(i.second.object.GetKinematics().GetGlobal().GetTransform());
        WalkInstance(i.second, &place, 0, [](uint32_t, const Placed*) {}, visit);
    }
}

void LightMatrix(const Other& o, const Placed* at, float m[16]) {
    if (at) Columns(at->matrix, m);
    else GlobalMatrix(o.object, m);
}

void RenderLights(ViewFrame& frame) {
    static std::string reported;
    std::string text;
    int listed = 0;
    g_iesFrame.clear();
    ForEachLight([&](const Other& o, const Placed* at) {
        if (frame.lights.size() >= size_t(kMaxLights) || !o.object.IsValid() || !IsVisible(o.renderVisibility)) return;
        RenderLight light{};
        std::string note;
        const CString type = o.object.GetType();
        if (!CyclesLight(o, type, light, note)) {
            if (!note.empty()) { if (++listed <= kLightsReported) text += std::string("light ") + o.object.GetName().GetAsciiString() + ": " + note + "\n"; return; }
            const Light source(o.object.GetRef());
            if (!source.IsValid()) return;
            const OGLLight ogl = source.GetOGLLight();
            if (!ogl.IsValid()) return;
            SoftimageLight(source, ogl, o.object, light);
        }
        LightMatrix(o, at, light.matrix);
        frame.lights.push_back(ToViewportLight(light));
        if (++listed > kLightsReported) return;
        char line[260];
        snprintf(line, sizeof line, "light %s (as rendered): kind %d, colour %.3f %.3f %.3f, power %.2f\n", o.object.GetName().GetAsciiString(), int(light.kind),
                 light.colour[0], light.colour[1], light.colour[2], light.power);
        text += line;
    });
    if (g_iesFrame != g_iesUploaded) {
        std::vector<float> pictures;
        for (const std::string& key : g_iesFrame) pictures.insert(pictures.end(), g_iesCache[key].begin(), g_iesCache[key].end());
        std::string error;
        if (InteropSetIes(pictures.data(), int(g_iesFrame.size()), error)) g_iesUploaded = g_iesFrame;
        else text += "IES profiles: " + error + "\n";
    }
    if (listed > kLightsReported) text += std::to_string(listed - kLightsReported) + " more lights\n";
    static int reports = 0;
    if (text != reported && reports < 12) { ++reports; reported = text; Report(text.empty() ? std::string("no lights\n") : text, true); }
}

// Where the Sycles add-on is installed (the folder its plug-in files are in), "" without it.
std::wstring SyclesFolder() {
    const CRefArray plugins = Application().GetPlugins();
    for (LONG i = 0; i < plugins.GetCount(); ++i) {
        const Plugin plugin(plugins[i]);
        if (plugin.GetName() == L"CyclesShadersPlugin") return plugin.GetOriginPath().GetWideString();
    }
    return std::wstring();
}

std::wstring g_colourKey;      // of the colour table in the renderer (or the one that could not be made)
bool g_colourMade = false;

}  // namespace

// Exposure and view transform as the render's colour management settings have them.
bool MirrorMatchCycles(ViewFrame& frame, std::string& err) {
    const MatchSettings m = ReadMatch();
    static std::string was;
    static int told = 0;
    if (m.why != was && told < 40) { ++told; was = m.why; Report(std::string("match Cycles: ") + (m.on ? "on (" : "off (") + m.why + ")\n", true); }
    if (!m.on) return true;
    frame.exposure = float(std::log2((std::max)(m.filmExposure, 1e-6)) + (m.mode == 1 ? m.exposure : 0.0));
    if (!m.applyToPictures) { frame.post.toneMap = 4; return true; }
    frame.post.toneMap = 2;   // plain sRGB
    if (m.mode != 1) return true;
    const std::wstring key = std::to_wstring(m.display) + L"|" + std::to_wstring(m.view) + L"|" + std::to_wstring(m.look) + L"|" + std::to_wstring(m.gamma);
    if (key != g_colourKey) {
        g_colourKey = key;
        g_colourMade = false;
        const std::wstring folder = SyclesFolder();
        std::vector<float> table;
        std::string names, why = "the Sycles add-on was not found";
        const ColourView view{m.display, m.view, m.look, float(m.gamma)};
        if (!folder.empty() && BakeColourTable(folder + L"bin\\nt-x86-64\\OpenColorIO_2_3.dll", folder + L"..\\..\\Data\\colormanagement\\config.ocio", view, table, names, why)) {
            if (!InteropSetColourTable(table.data(), kColourTableSize, err)) return false;
            g_colourMade = true;
            Report("view transform: " + names + "\n", true);
        } else Report("view transform NOT made (shown as plain sRGB): " + why + "\n", true);
    }
    if (g_colourMade) frame.post.toneMap = 3;
    return true;
}

// The Light Falloff of Softimage's light shader (off by default).
static void ReadFalloff(const Light& source, const X3DObject& object, SceneLight& out) {
    const CRefArray shaders = source.GetShaders();
    for (LONG i = 0; i < shaders.GetCount(); ++i) {
        const Shader shader(shaders[i]);
        if (!shader.IsValid()) continue;
        const CParameterRefArray& inputs = shader.GetParameters();
        const Parameter on(inputs.GetItem(L"atten"));
        if (!on.IsValid()) continue;
        if (!bool(on.GetValue())) return;
        const Parameter mode(inputs.GetItem(L"mode")), start(inputs.GetItem(L"start")), stop(inputs.GetItem(L"stop"));
        out.falloff = mode.IsValid() && int(mode.GetValue()) == 0 ? 1 : 2;
        out.falloffStart = start.IsValid() ? float(double(start.GetValue())) : 0.0f;
        out.falloffEnd = stop.IsValid() ? float(double(stop.GetValue())) : 1e30f;
        out.falloffExponent = float(Number(object.GetActivePrimitive(), L"LightExponent", 2.0));
        return;
    }
}

void MirrorLights(ViewFrame& frame) {
    static std::string reported;
    std::string text;
    frame.lights.clear();
    if (ReadMatch().on) { RenderLights(frame); return; }
    int listed = 0;
    ForEachLight([&](const Other& o, const Placed* at_) {
        if (frame.lights.size() >= size_t(kMaxLights) || !o.object.IsValid()) return;
        const Light light(o.object.GetRef());
        if (!light.IsValid()) return;
        const OGLLight ogl = light.GetOGLLight();
        if (!ogl.IsValid()) return;
        float m[16];
        LightMatrix(o, at_, m);
        frame.lights.push_back(SceneLight{});
        SceneLight& out = frame.lights.back();
        out.type = int(ogl.GetType());
        const CColor c = ogl.GetColor();
        out.color[0] = float(c.r); out.color[1] = float(c.g); out.color[2] = float(c.b);
        float length = std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]);   // (an instance may be scaled)
        if (length < 1e-12f) length = 1.0f;
        for (int k = 0; k < 3; ++k) { out.position[k] = m[12 + k]; out.direction[k] = -m[8 + k] / length; }   // lights shine along their -Z
        const double cone = ogl.GetConeAngle();
        out.cosHalfCone = float(std::cos(cone * 0.5 * 3.14159265358979 / 180.0));
        if (out.type == 0 || out.type == 2) ReadFalloff(light, o.object, out);
        if (++listed > kLightsReported) return;
        const MATH::CVector3 at = ogl.GetLightPosition(), interest = ogl.GetLightInterestPosition();
        char line[360];
        snprintf(line, sizeof line, "light %s: type %d colour %.2f %.2f %.2f cone %.1f, position %.2f %.2f %.2f shines %.2f %.2f %.2f (OpenGL: position %.2f %.2f %.2f interest %.2f %.2f %.2f)\n",
                 o.object.GetName().GetAsciiString(), out.type, c.r, c.g, c.b, cone, out.position[0], out.position[1], out.position[2], out.direction[0], out.direction[1], out.direction[2],
                 at.GetX(), at.GetY(), at.GetZ(), interest.GetX(), interest.GetY(), interest.GetZ());
        text += line;
    });
    if (listed > kLightsReported) text += std::to_string(listed - kLightsReported) + " more lights\n";
    static int reports = 0;
    if (text != reported && reports < 6) { ++reports; reported = text; Report(text.empty() ? std::string("no lights: headlight\n") : text, true); }
}

namespace {

// What the Sycles add-on renders behind the scene: a render-visible Cycles Background object (the last one counts)
// whose material is a cycBackground shader, its colour a plain value or a cycEnvironmentTexture image.
struct CyclesSky {
    bool found = false;
    CRef clip;                    // invalid: one colour all around
    std::wstring path;
    float colour[3] = {0.8f, 0.8f, 0.8f};
    float strength = 1.0f, rotation = 0.0f;
    bool srgb = true;             // the texture's Color Space is "color": its values are converted from sRGB
    bool procedural = false;      // a Sky Texture on Color: `sunSky` says which
    skytex::Params sunSky;
    std::string note;             // why a background object is not shown, or what of it is left out
};

CyclesSky ReadCyclesSky(const X3DObject& object) {
    CyclesSky sky;
    const std::string name = std::string("Cycles background ") + object.GetName().GetAsciiString();
    const Shader background = SurfaceShader(object.GetMaterial());
    if (!IsProgram(background, "CyclesBackground")) { sky.note = name + ": its Surface is not a cycBackground shader"; return sky; }
    const CParameterRefArray& inputs = background.GetParameters();
    const Parameter strength(inputs.GetItem(L"Strength")), colour(inputs.GetItem(L"Color"));
    if (strength.IsValid()) {
        if (strength.GetSource().IsValid()) sky.note = name + ": a shader wired to Strength is not read";
        else sky.strength = float(double(strength.GetValue()));
    }
    // The viewport's panorama starts a quarter turn away from the one in Cycles.
    const float quarter = 1.57079633f;
    sky.rotation = quarter;
    if (!colour.IsValid() || !colour.GetSource().IsValid()) {
        const wchar_t* parts[3] = {L"red", L"green", L"blue"};
        for (int k = 0; k < 3 && colour.IsValid(); ++k) { const Parameter c = colour.GetParameter(parts[k]); if (c.IsValid()) sky.colour[k] = float(double(c.GetValue())); }
        sky.found = true;
        return sky;
    }
    const Shader texture = SourceShader(colour);
    if (IsProgram(texture, "CyclesSkyTexture")) {
        const CParameterRefArray& s = texture.GetParameters();
        auto number = [&](const wchar_t* n, float fallback) { const Parameter p(s.GetItem(n)); return p.IsValid() ? float(double(p.GetValue())) : fallback; };
        const Parameter type(s.GetItem(L"Type")), disc(s.GetItem(L"SunDisc"));
        const std::wstring kind = type.IsValid() ? CString(type.GetValue()).GetWideString() : L"multiple_scattering";
        const float rad = 3.14159265f / 180.0f;
        skytex::Params& k = sky.sunSky;
        k.type = kind == L"preetham" ? 0 : kind == L"hosekwilkil" ? 1 : kind == L"single_scattering" ? 2 : 3;
        float d[3] = {number(L"SunDirectionX", 0.0f), number(L"SunDirectionY", 0.0f), number(L"SunDirectionZ", 1.0f)};
        const float square = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (square > 0.01f) { const float l = std::sqrt(square); for (float& v : d) v /= l; }
        k.sunDirection[0] = d[0]; k.sunDirection[1] = -d[2]; k.sunDirection[2] = d[1];   // Sycles' change of axes
        k.turbidity = number(L"Turbidity", 2.2f); k.groundAlbedo = number(L"GroundAlbedo", 0.3f);
        k.sunDisc = !disc.IsValid() || bool(disc.GetValue());
        k.sunSize = number(L"SunSize", 0.545f) * rad; k.sunIntensity = number(L"SunIntensity", 1.0f);
        k.sunElevation = number(L"SunElevation", 15.0f) * rad; k.sunRotation = number(L"SunRotation", 0.0f) * rad;
        k.altitude = number(L"Altitude", 0.0f); k.air = number(L"Air", 1.0f); k.dust = number(L"Dust", 1.0f); k.ozone = number(L"Ozone", 1.0f);
        if (SourceShader(Parameter(s.GetItem(L"Vector"))).IsValid()) sky.note = name + ": a Mapping on the Sky Texture's Vector is not read";
        sky.rotation = 0.0f;   // the panorama is made in the world's own directions
        sky.procedural = true;
        sky.found = true;
        return sky;
    }
    if (!IsProgram(texture, "CyclesEnvironmentTexture")) { sky.note = name + ": only a cycEnvironmentTexture or cycSkyTexture can be read on Color"; return sky; }
    const CParameterRefArray& settings = texture.GetParameters();
    const CRef clipRef = SourceOf(Parameter(settings.GetItem(L"image")));
    ImageClip2 clip(clipRef);
    if (!clip.IsValid()) { sky.note = name + ": the environment texture has no image"; return sky; }
    sky.clip = clipRef;
    sky.path = clip.GetFileName().GetWideString();
    const Parameter space(settings.GetItem(L"ColorSpace"));
    if (space.IsValid()) sky.srgb = CString(space.GetValue()) != L"none";
    const Parameter projection(settings.GetItem(L"Projection"));
    if (projection.IsValid() && CString(projection.GetValue()) != L"equirectangular") sky.note = name + ": only the equirectangular projection is supported";
    const Shader mapping = SourceShader(Parameter(settings.GetItem(L"Vector")));
    if (IsProgram(mapping, "CyclesMapping")) {   // turning about Y, as used to spin the picture
        const CParameterRefArray& values = mapping.GetParameters();
        const Parameter y(values.GetItem(L"RotationY")), type(values.GetItem(L"Type"));
        if (y.IsValid()) {
            const float angle = float(double(y.GetValue()) * 3.14159265358979 / 180.0);
            sky.rotation += type.IsValid() && CString(type.GetValue()) == L"Texture" ? -angle : angle;
        }
    }
    sky.found = true;
    return sky;
}

// A panorama in a format other than .hdr, read through Softimage: 8 bits, so nothing brighter than white.
bool LoadThroughClip(const CRef& ref, EnvironmentLevel& panorama, bool srgb, std::string& why) {
    ImageClip2 clip(ref);
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!clip.IsValid() || !ReadImage(clip, rgba, w, h, why)) return false;
    float linear[256];
    for (int i = 0; i < 256; ++i) { const float c = i / 255.0f; linear[i] = !srgb ? c : c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
    panorama = EnvironmentLevel{w, h, std::vector<float>(size_t(w) * h * 3)};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < 3; ++k) panorama.rgb[(size_t(y) * w + x) * 3 + k] = linear[rgba[(size_t(h - 1 - y) * w + x) * 4 + k]];
    return true;
}

}  // namespace

CyclesSky FindCyclesSky() {
    const Other* last = nullptr;
    for (const Other& o : g_others)
        if (o.background && o.object.IsValid() && IsVisible(o.renderVisibility)) last = &o;
    return last ? ReadCyclesSky(last->object) : CyclesSky();
}

bool MirrorBackgroundValues(std::wstring& file, double& strength, double& rotation) {
    const CRefArray all = Application().GetActiveSceneRoot().FindChildren2(L"", L"", CStringArray(), true);
    CyclesSky sky;
    for (LONG i = 0; i < all.GetCount(); ++i) {
        const X3DObject o(all[i]);
        if (!o.IsValid() || o.GetType() != L"cyclesBackground") continue;
        const Property vis(o.GetProperties().GetItem(L"Visibility"));
        if (vis.IsValid() && !IsVisible(Parameter(vis.GetParameters().GetItem(L"rendvis")))) continue;
        sky = ReadCyclesSky(o);
    }
    if (!sky.found) return false;
    file = sky.path;
    strength = sky.strength;
    rotation = double(sky.rotation - 1.57079633f) * 180.0 / 3.14159265358979;
    return true;
}

bool MirrorEnvironment(ViewFrame& frame, std::string& err) {
    frame.environmentIntensity = 1.0f; frame.environmentRotation = 0.0f; frame.exposure = 0.0f;
    frame.showBackground = 1; frame.backgroundBlur = 0.0f;
    std::wstring file;
    const Property settings(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEnvironment"));
    if (settings.IsValid()) {
        file = CString(settings.GetParameterValue(L"File")).GetWideString();
        frame.environmentIntensity = float(double(settings.GetParameterValue(L"Intensity")));
        frame.environmentRotation = float(double(settings.GetParameterValue(L"Rotation")) * 3.14159265358979 / 180.0);
        frame.exposure = float(double(settings.GetParameterValue(L"Exposure")));
        const CValue shown = settings.GetParameterValue(L"ShowBackground"), blur = settings.GetParameterValue(L"BackgroundBlur");
        if (!shown.IsEmpty()) frame.showBackground = bool(shown) ? 1 : 0;   // (a property made before these existed has neither)
        if (!blur.IsEmpty()) frame.backgroundBlur = float(double(blur));
    }
    // A Cycles background takes the place of the file, strength and rotation above, so the viewport matches the render.
    CyclesSky sky = FindCyclesSky();
    const MatchSettings match = ReadMatch();
    if (match.on && !sky.found && sky.note.empty()) {   // the world of a scene without one is its ambient colour
        sky.found = true;
        sky.colour[0] = sky.colour[1] = sky.colour[2] = 0.0f;
        const CRefArray properties = Application().GetActiveSceneRoot().GetProperties();
        for (LONG i = 0; i < properties.GetCount(); ++i) {
            const Property p(properties[i]);
            if (p.IsValid() && p.GetType() == L"AmbientLighting") ColourOf(Parameter(p.GetParameters().GetItem(L"ambience")), sky.colour);
        }
        if (match.transparent) frame.showBackground = 0;
    }
    static std::string noted;
    if (sky.note != noted) { noted = sky.note; if (!noted.empty()) Report(noted + "\n", true); }
    std::wstring key = file;
    if (sky.found) {
        frame.environmentIntensity = sky.strength;
        frame.environmentRotation = sky.rotation;
        file = sky.path;
        key = L"cycles|" + file;
        if (sky.procedural) {
            const skytex::Params& k = sky.sunSky;
            const float v[] = {float(k.type), k.sunDirection[0], k.sunDirection[1], k.sunDirection[2], k.turbidity, k.groundAlbedo, k.sunDisc ? 1.0f : 0.0f, k.sunSize,
                               k.sunIntensity, k.sunElevation, k.sunRotation, k.altitude, k.air, k.dust, k.ozone};
            key = L"cycles|sky";
            for (float x : v) key += L"|" + std::to_wstring(x);
        } else
        if (!sky.clip.IsValid()) for (float c : sky.colour) key += L"|" + std::to_wstring(c);
        else key += sky.srgb ? L"|sRGB" : L"|as stored";
    }
    const int lamps = frame.skyShadows > 0 ? frame.skyShadows : 32;
    key += L"|" + std::to_wstring(lamps);
    if (key == g_environmentFile) return true;
    g_environmentFile = key;
    InteropClearEnvironment();
    const auto t0 = std::chrono::steady_clock::now();
    EnvironmentLevel panorama;
    EnvironmentData data;
    std::string why, shown = CString(file.c_str()).GetAsciiString();
    if (sky.procedural) {   // a Sky Texture: worked out for every direction of a panorama
        const skytex::Sky model(sky.sunSky);
        const int w = 2048, h = 1024;
        panorama = EnvironmentLevel{w, h, std::vector<float>(size_t(w) * h * 3)};
        const unsigned workers = (std::max)(1u, std::thread::hardware_concurrency());
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < workers; ++t)
            pool.emplace_back([&, t] {
                for (int y = int(t); y < h; y += int(workers)) {
                    const float theta = (float(y) + 0.5f) / float(h) * 3.14159265f, st = std::sin(theta), ct = std::cos(theta);
                    for (int x = 0; x < w; ++x) {
                        const float phi = ((float(x) + 0.5f) / float(w) - 0.5f) * 6.28318531f;
                        const float world[3] = {st * std::sin(phi), ct, -st * std::cos(phi)};   // what panoramaAt in the shader undoes
                        const float dir[3] = {world[0], -world[2], world[1]};                     // the sky's own frame: Z up
                        model.Eval(dir, &panorama.rgb[(size_t(y) * w + x) * 3]);
                    }
                }
            });
        for (std::thread& t : pool) t.join();
        PrepareEnvironment(panorama, data, lamps);
        shown = std::string("a Sky Texture (") + (sky.sunSky.type == 0 ? "Preetham" : sky.sunSky.type == 1 ? "Hosek-Wilkie" : sky.sunSky.type == 2 ? "single scattering" : "multiple scattering") + ")";
    } else if (sky.found && !sky.clip.IsValid()) {
        ConstantEnvironment(sky.colour, data);
        panorama = data.background;
        shown = "of one colour";
    } else {
        if (file.empty()) return true;
        if (LoadHdr(file, panorama, why)) {
            if (sky.found && sky.srgb) { AsSrgbPicture(panorama); shown += " (Color Space \"color\": converted from sRGB, as Sycles renders it)"; }
        } else {
            std::string other;
            if (!sky.found || !LoadThroughClip(sky.clip, panorama, sky.srgb, other)) { Report("environment " + shown + " NOT loaded: " + why + (other.empty() ? std::string() : "; " + other) + "\n", true); return true; }
            shown += " (not read as .hdr: loaded with 8 bits, nothing brighter than white)";
        }
        PrepareEnvironment(panorama, data, lamps);
    }
    if (sky.found) shown = "from the Cycles background: " + shown;
    std::vector<EnvironmentImage> levels;
    for (const EnvironmentLevel& l : data.specular) levels.push_back({l.width, l.height, l.rgb.data()});
    const EnvironmentImage behind{data.background.width, data.background.height, data.background.rgb.data()};
    if (!InteropSetEnvironment(levels.data(), int(levels.size()), &data.diffuse[0][0], behind, err)) return false;
    InteropSetSkyLights(data.lamps.data(), int(data.lamps.size() / 8), &data.rest[0][0], data.lampThreshold);
    if (!data.lamps.empty()) shown += ", " + std::to_string(data.lamps.size() / 8) + " shadow lights";
    char line[100];
    snprintf(line, sizeof line, " %dx%d, prepared in %.0f ms\n", panorama.width, panorama.height, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    Report("environment " + shown + line, true);
    return true;
}

namespace {

// The scene root's XsiVkPostEffects property. Without it only anti-aliasing is on.
void MirrorPostEffects(PostEffects& post) {
    post = PostEffects{};
    const Property settings(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkPostEffects"));
    if (!settings.IsValid()) { post.antiAliasing = 1; return; }
    auto number = [&](const wchar_t* name, double fallback) {
        const CValue v = settings.GetParameterValue(name);
        return float(v.IsEmpty() ? fallback : double(v));
    };
    auto on = [&](const wchar_t* name, bool fallback) {
        const CValue v = settings.GetParameterValue(name);
        return v.IsEmpty() ? fallback : bool(v);
    };
    post.antiAliasing = on(L"AntiAliasing", true) ? 1 : 0;
    post.toneMap = int(number(L"ToneMap", 0));
    post.bloom = on(L"Bloom", false) ? number(L"BloomStrength", 0.3) : 0.0f;
    post.bloomThreshold = number(L"BloomThreshold", 1.0);
    post.bloomRadius = number(L"BloomRadius", 0.3);
    post.flare = on(L"LensFlare", false) ? number(L"FlareStrength", 0.5) : 0.0f;
    post.flareStreak = number(L"FlareStreak", 0.5);
    post.flareThreshold = number(L"FlareThreshold", 1.5);
    post.bokeh = on(L"Bokeh", false) ? 1 : 0;
    post.depthOfField = on(L"DepthOfField", false) || post.bokeh ? number(L"DofStrength", 1.0) : 0.0f;
    post.focusDistance = number(L"FocusDistance", 0.0);
    post.bokehBlades = number(L"BokehBlades", 6);
    post.bokehHighlights = number(L"BokehHighlights", 0.6);
    post.vignette = on(L"Vignette", false) ? number(L"VignetteStrength", 0.5) : 0.0f;
    post.vignetteSize = number(L"VignetteSize", 0.45);
    post.chromaticAberration = on(L"ChromaticAberration", false) ? number(L"ChromaStrength", 0.5) : 0.0f;
    post.colourCorrect = on(L"ColorCorrection", false) ? 1 : 0;
    post.brightness = number(L"Brightness", 0.0);
    post.contrast = number(L"Contrast", 1.0);
    post.gamma = number(L"Gamma", 1.0);
    post.saturation = number(L"Saturation", 1.0);
    post.vibrance = number(L"Vibrance", 0.0);
    post.hue = number(L"Hue", 0.0);
    post.temperature = number(L"Temperature", 0.0);
    post.tint = number(L"Tint", 0.0);
    post.gain[0] = number(L"RedGain", 1.0);
    post.gain[1] = number(L"GreenGain", 1.0);
    post.gain[2] = number(L"BlueGain", 1.0);
    // an FX Tree over the picture (docs/PLAN_FXTREE.md)
    if (on(L"FxTreeOn", false)) {
        auto text = [&](const wchar_t* name, const wchar_t* fallback) {
            const CValue v = settings.GetParameterValue(name);
            return std::wstring(v.IsEmpty() ? fallback : CString(v).GetWideString());
        };
        FxTreeUpdate(text(L"FxTreeName", L"FxTree"), text(L"FxOutput", L""));
        post.fxGraph = FxTreeGraph(post.fxVersion);
        post.fxDisplay = on(L"FxDisplay", true);
        if (post.fxGraph && !post.fxDisplay && !on(L"FxToneMap", true)) { post.toneMap = 2; post.colourCorrect = 0; }   // the tree's result as it is (clipped)
    }
}

}  // namespace

void MirrorEffects(ViewFrame& frame) {
    const Property settings(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEffects"));
    auto number = [&](const wchar_t* name, double fallback) {
        if (!settings.IsValid()) return fallback;
        const CValue v = settings.GetParameterValue(name);
        return v.IsEmpty() ? fallback : double(v);
    };
    auto on = [&](const wchar_t* name, bool fallback) {
        if (!settings.IsValid()) return fallback;
        const CValue v = settings.GetParameterValue(name);
        return v.IsEmpty() ? fallback : bool(v);
    };
    frame.shadowLights = on(L"Shadows", true) ? int(number(L"ShadowLights", 3)) : 0;
    frame.shadowSoftness = float(number(L"ShadowSoftness", 2.0));
    frame.shadowStrength = float(number(L"ShadowStrength", 1.0));
    frame.rayShadows = on(L"RayShadows", false) ? 1 : 0;
    frame.rayShadowRays = int(number(L"RayShadowRays", 1));
    frame.rayShadowSize = float(number(L"RayShadowSize", 2.0));
    frame.contactShadows = on(L"ContactShadows", true) ? 1 : 0;
    frame.groundShadow = on(L"GroundShadow", false) ? 1 : 0;
    frame.groundHeight = float(number(L"GroundHeight", 0.0));
    frame.occlusion = on(L"AO", true) ? 1 : 0;
    frame.occlusionRadius = float(number(L"AORadius", 0.05));
    frame.occlusionStrength = float(number(L"AOStrength", 1.0));
    frame.occlusionOnDirect = float(number(L"AODirect", 0.4));
    frame.reflections = on(L"ScreenReflections", true) ? 1 : 0;
    frame.reflectionRays = on(L"RayReflections", true) ? int(number(L"ReflectionRays", 4)) : 0;
    frame.smoothReflections = on(L"SmoothReflections", true) ? 1 : 0;
    frame.halfReflections = on(L"HalfReflections", true) ? 1 : 0;
    frame.refineSamples = on(L"Refine", true) ? int(number(L"RefineSamples", 64)) : 0;
    frame.temporalAA = on(L"TemporalAA", true) ? 1 : 0;
    frame.lightCulling = on(L"LightCulling", true) ? 1 : 0;
    frame.lightCutoff = float(number(L"LightCutoff", 0.001));
    frame.bounceRays = on(L"BounceLight", true) ? int(number(L"BounceRays", 8)) : 0;
    frame.bounceStrength = float(number(L"BounceStrength", 1.0));
    frame.skyShadows = on(L"SkyShadows", true) ? int(number(L"SkyShadowLights", 32)) : 0;
    frame.denoise = on(L"BounceDenoise", true) ? 1 : 0;
    frame.refraction = on(L"Refraction", true) ? 1 : 0;
    frame.refractionRays = on(L"RayRefraction", true) ? int(number(L"RefractionRays", 4)) : 0;
    frame.debugView = int(number(L"DebugView", 0.0));
    frame.colourPrecision = int(number(L"ColourPrecision", 1.0));   // (a scene saved before the setting: automatic)
    MirrorPostEffects(frame.post);
    // motion blur: the view a little later is the scene camera's own, when this view looks through one
    frame.motionBlur = 0.0f;
    std::memcpy(frame.viewLater, frame.view, sizeof frame.view);
    if (!g_motion.on) return;
    frame.motionBlur = (std::max)(g_motion.strength, 0.0f) * 2.0f;
    frame.motionLongest = g_motion.longest;
    frame.motionSamples = g_motion.samples;
    frame.motionPosition = g_motion.position;
    const CRefArray cameras = Application().GetActiveSceneRoot().FindChildren2(L"", L"camera", CStringArray(), true);
    for (LONG i = 0; i < cameras.GetCount(); ++i) {
        const X3DObject cam(cameras[i]);
        if (!cam.IsValid()) continue;
        MATH::CMatrix4 now = cam.GetKinematics().GetGlobal().GetTransform().GetMatrix4(), inverse;
        inverse.Invert(now);
        float view[16];
        Columns(inverse, view);
        if (!SameMatrix(view, frame.view)) continue;
        MATH::CMatrix4 later = cam.GetKinematics().GetGlobal().GetTransform(CTime(g_motion.frame + g_motion.later)).GetMatrix4(), back;
        back.Invert(later);
        Columns(back, frame.viewLater);
        break;
    }
}

CRefArray MirrorOverlayObjects() {
    CRefArray out;
    const std::set<uint32_t> selected = SelectedObjects(&out);
    for (const Other& o : g_others)
        if (o.visible && o.object.IsValid() && !selected.count(uint32_t(o.object.GetObjectID())) && !g_instances.count(uint32_t(o.object.GetObjectID()))) out.Add(o.object.GetRef());
    if (g_leftOut.empty()) return out;
    CRefArray shown;   // XSI draws a list whether or not the view has isolated it
    for (LONG i = 0; i < out.GetCount(); ++i) {
        const X3DObject o(out[i]);
        if (!o.IsValid() || !g_leftOut.count(uint32_t(o.GetObjectID()))) shown.Add(out[i]);
    }
    return shown;
}
