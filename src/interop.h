// Vulkan renders meshes into images shared with the host's OpenGL context; a fullscreen quad writes colour and depth
// into the host's frame. Every call needs the target OpenGL context current.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "displace.h"

constexpr int kMaxLights = 1024;   // the most lights drawn (the first ones)

struct SceneLight {        // world space
    int type;              // 0 point, 1 infinite, 2 spot (XSI's numbering), 3 area (physical only); else as infinite
    float color[3];
    float position[3];
    float direction[3];    // the way the light shines
    float cosHalfCone;     // spot only
    // As a path tracer measures light (see match_cycles.h). All zero: the plain light above, as bright at any distance.
    int physical;          // color is the light arriving (irradiance) / pi, for a point or spot at distance 1
    float blend;           // spot: how much of the cone, from its rim inwards, the light fades in over (0..1)
    float radius;          // point, spot: coming closer than this adds nothing
    float axisU[3], axisV[3];   // area: half of each side; the light leaves along `direction`
    float area;            // area: the size of the glowing surface in world units
    float spreadTan, spreadScale;   // area lights sending light into less than the half space; scale 0: all of it
    // The light shader's Light Falloff, for plain point and spot lights: 0 none, 1 linear (full to `falloffStart`,
    // nothing from `falloffEnd`), 2 light exponent ((1 + distance - start)^-exponent, nothing past `falloffEnd`)
    int falloff;
    float falloffStart, falloffEnd, falloffExponent;
    // An IES profile (InteropSetIes) for a point or spot light matched to Cycles: 1 + its place in the set, 0 none. The light's own
    // sideways directions (world space) tell where the profile's horizontal angle starts: axisU the local X axis, axisV the local Y.
    int ies;
};

namespace fx { struct Graph; }

// Effects on the finished picture (after ISX's). All zero: none, and the picture is not touched.
struct PostEffects {
    int antiAliasing;            // FXAA
    int toneMap;                 // PBR light to the screen: 0 ACES (as without effects), 1 AgX, 2 standard (clipped),
                                 // 3 the colour table (InteropSetColourTable), 4 raw (not encoded for the screen)
    float bloom, bloomThreshold, bloomRadius;     // strength (0: off); how bright before the tone map; 0 tight .. 1 wide
    float flare, flareStreak, flareThreshold;     // lens flare strength (0: off), anamorphic streak, threshold without bloom
    float depthOfField, focusDistance;            // strength (0: off); distance in focus (0: what is in the middle)
    int bokeh;                   // depth of field with an aperture shape that turns bright points into discs
    float bokehBlades, bokehHighlights;
    float vignette, vignetteSize;
    float chromaticAberration;
    int colourCorrect;           // the values below apply
    float brightness, contrast, gamma, saturation, vibrance, hue, temperature, tint, gain[3];   // hue in degrees
    const fx::Graph* fxGraph = nullptr;   // an FX graph the picture goes through first (docs/PLAN_FXTREE.md); the caller keeps it alive
    unsigned long long fxVersion = 0;     // changes whenever its content does
    int fxTest;                  // 1: the picture goes through a small FX graph first (Exposure then Gamma, docs/PLAN_FXTREE.md step 1)
    float fxExposure, fxGamma;   // stops; gamma (0: 1)
    bool fxDisplay = false;      // the FX graph works on the tone mapped picture, as Softimage's FX Tree does, not on linear light
};

struct ViewFrame {
    float view[16];        // column major, OpenGL convention
    float projection[16];
    int width, height;     // size of the GL viewport that is drawn into
    int invertNormalY;     // normal maps whose green channel points down (+v is up otherwise)
    float environmentIntensity, environmentRotation;   // rotation in radians about Y; used when an environment is set
    float exposure;        // PBR exposure in stops
    int showBackground;    // draw the environment behind everything (perspective views only)
    float backgroundBlur;  // 0 sharp .. 1
    // effects, all off when zero
    int shadowLights;      // how many lights cast shadows, in order (a point light takes six maps of its own set)
    float shadowSoftness, shadowStrength;   // filter radius in map texels; 0..1
    // 1: the shadow casting lights are shadowed by rays (where the GPU has ray queries) instead of shadow maps, soft by the light's
    // size: rays to each light per pixel, aimed at points spread over it, and the size in degrees of a light that has none of its
    // own (an infinite light; a point or spot light not matched to Cycles), as seen from the point lit
    int rayShadows = 0;
    int rayShadowRays = 1;
    float rayShadowSize = 2.0f;
    int contactShadows;    // screen space: small shadows of the sky's sun and the shadow casting lights
    int occlusion;         // screen space ambient occlusion
    float occlusionRadius, occlusionStrength, occlusionOnDirect;   // radius as a share of the scene's size
    int reflections;       // screen space reflections on PBR surfaces
    int groundShadow;      // a ground plane that shows only shadows
    int bounceRays;        // ray traced bounce light: rays per half-resolution pixel (replaces the ambient light)
    float bounceStrength;
    int skyShadows;        // the environment's bright parts cast ray traced shadows: how many lights they become, 0 off
    // 1: the traced bounce light and sky shadows are denoised: averaged over the view's last frames (each point found where
    // it was) and filtered across the picture, so they look settled while the view or objects move
    int denoise = 0;
    int reflectionRays;    // ray traced reflections on PBR surfaces: rays per rough pixel (instead of the screen space ones)
    int smoothReflections; // 1: the traced reflections of rough surfaces are blended with their neighbours'
    int refraction;        // 1: surfaces with `transmission` show what is behind them, bent (0: they are drawn opaque)
    int refractionRays;    // refraction by ray tracing: rays per rough pixel; 0: from the picture (screen space)
    float groundHeight;
    PostEffects post;
    // the scene's lights, up to kMaxLights (none: a headlight at the camera; PBR: none when there is an environment). Kept out of
    // the bytes a frame is compared by: Signature in interop.cpp adds them by their content.
    std::vector<SceneLight> lights;
    // a still view is refined: frames are averaged while nothing changes, up to this many (0 or 1: off). viewKey tells
    // views apart, each keeping its own average.
    unsigned long long viewKey;
    int refineSamples;
    // temporal anti-aliasing (0: off): a frame that is not part of a still view's average is shifted by a part of a pixel (another part
    // each frame) and blended into the view's own average, moved to where the camera now sees it. FXAA is left out of such a frame.
    int temporalAA = 0;
    // motion blur (0: off). A velocity pass finds how far each pixel moves between now and `viewLater`/DrawItem::modelLater (the view and
    // the objects a little later, as far as half the shutter); the picture is blurred along that, `motionBlur` times 2 (how many halves
    // make the whole shutter, normally 2, times the strength). motionLongest: the longest streak, in pixels.
    float motionBlur = 0.0f;
    float motionLongest = 96.0f;
    int motionSamples = 16;
    float motionPosition = 1.0f;   // where the shutter lies about the frame: 0 it opens there (blurs ahead), 1 centred, 2 it closes there (a trail behind)
    float viewLater[16];
    // a debug view instead of the lit picture (DebugView below); lighting, shadows, rays, volumes and post effects are left out
    int debugView = 0;
    // the finished picture handed to OpenGL: 0 8 bits, as it always was; 1 automatic (16-bit float where the picture is shared in video
    // memory, 8 bits dithered on the host copy path); 2 8 bits dithered; 3 10 bits (2 bits of alpha: four levels of coverage against the
    // host's own background); 4 16-bit float. A format the GPU or OpenGL cannot share or copy falls back to 8 bits dithered (InteropColourNote).
    int colourPrecision = 0;
    // more than 16 lights: each tile of the screen lists the lights that may reach it, and a pixel takes only those (0: every pixel
    // takes every light). A light that falls off with distance is left out where it would add less than `lightCutoff` to the
    // picture (linear light after the exposure, white 1); it fades to nothing there, so each such light reaching a point is that
    // much darker there.
    int lightCulling = 1;
    float lightCutoff = 0.001f;
    // (fills what would be padding at the end. A frame holds a std::vector, so a copy no longer carries padding bytes, yet
    // Signature in interop.cpp hashes the frame's bytes: keep the struct free of padding; interop_test checks it)
    int halfReflections = 0;   // traced reflections of rough surfaces at half resolution, then scaled up; mirrors stay at full
    int unusedPadding[1] = {0};
};

// What a debug view shows (ViewFrame::debugView).
enum DebugView { kDebugOff = 0, kDebugAlbedo, kDebugNormals, kDebugRoughness, kDebugOcclusion, kDebugUvChecker, kDebugTexelDensity, kDebugViews };

struct DrawItem {
    uint32_t mesh;      // id given to InteropSetMesh
    float model[16];    // column major
    float color[4];     // rgb multiplies the texture; a: 1 lit, 0 constant (unlit)
    uint32_t texture;   // id given to InteropSetTexture; 0 = none
    uint32_t normalMap; // a tangent-space normal map (a texture id); 0 = none
    float specular[3];  // highlight colour, multiplied by the specular map
    float shininess;    // Phong exponent (whole numbers, up to 1000)
    uint32_t specularMap;   // a texture id; 0 = none
    // PBR (metallic-roughness) instead of the above: color is the albedo tint, texture the albedo map (sRGB).
    // The other maps are read from their red channel and multiply the values; normalMap works as above.
    int pbr;
    float roughness, metallic;
    float heightScale;      // depth faked by shifting UVs; in UV units, 0 = off
    uint32_t roughnessMap, metallicMap, aoMap, heightMap;   // height: white is the surface, black the deepest
    int invertGreen;        // this material's normal map has its green channel the other way (with ViewFrame::invertNormalY)
    bool bakedNormals;      // the normal map was made here from a bump picture: neither of the two applies
    // below 0, not slopes: -1 a picture whose colour is the normal (a world direction), -2 the same added to the
    // normal, -3 an ordinary normal map whose normal is added to the surface's, -4 an ordinary normal map with the colour
    // of `normalB` added to it (a world direction, as -2)
    float bumpSlope;        // plain materials; above 0: the normal map holds height slopes per UV (red along u, green
                            // along v), this much at full, to be divided by the world length of a UV unit
    // PBR only:
    float subsurface;       // 0..1: how much of the diffuse light goes under the surface
    float subsurfaceColor[3];    // linear; red below 0: the surface colour, and `subsurface` is the share of the light that scatters
    float subsurfaceRadius[3];   // world units per channel (with a subsurface colour: times `subsurface`)
    float specularBias;     // dielectric reflectance: 0.04 * (1 + this)
    float emission[3];      // linear light given off
    float transmission;     // 0..1: how much of the light goes through (glass); the surface colour tints it
    float ior;              // index of refraction; 0: 1.45
    float specularShade[3]; // taken off the specular tint: 0 = white reflections
    // glTF 2.0 (the Vulkan PBR node)
    uint32_t emissiveMap;   // a texture id (sRGB, multiplies `emission`); 0 = none
    float aoStrength = 1.0f;       // 0..1: how much of the occlusion map is used (glTF occlusionTexture.strength)
    float normalScale = 1.0f;      // scales the normal map's x and y (glTF normalTexture.scale)
    int packedMaps;         // bits: 2 = roughness is read from the green channel, 4 = metallic from the blue channel (glTF's packed map)
    int alphaMode;          // 0 opaque, 1 mask (texels under the cutoff are left out), 2 blend (drawn over what is behind, one layer deep)
    uint32_t alphaMap;      // a texture id the alpha is read from; 0 = the albedo picture
    bool alphaGrey;         // read the average of its colour instead of its alpha channel
    float alpha = 1.0f;     // multiplies the alpha read
    float alphaCutoff = 0.5f;
    // layers on the PBR base (Principled BSDF's Coat, Sheen and Anisotropic; glTF's clearcoat, sheen and anisotropy)
    float coat = 0.0f, coatRoughness = 0.03f, coatIor = 1.5f, coatTint[3] = {1.0f, 1.0f, 1.0f};   // coat: weight 0 = none
    float sheen = 0.0f, sheenRoughness = 0.5f, sheenTint[3] = {1.0f, 1.0f, 1.0f};
    float edgeTint[3] = {1.0f, 1.0f, 1.0f}, diffuseShare = 1.0f;   // a metal's F82 colour; the diffuse light kept on this side
    int sheenKind = 0;   // 0: the PBR node's sheen; 1: Cycles Principled's; 2: a Cycles Sheen shader's
    float hair[4] = {0, 0, 0, 0}, hairB[4] = {0, 0, 0, 0}, hairC[4] = {0, 0, 0, 0};   // a Cycles Hair shader (as in mesh.frag)
    float toon[4] = {0, 0, 0, 0};   // a Cycles Toon shader: kind (1 diffuse, 2 glossy; 0 none), size and smoothness (radians), its share
    float translucent[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // light from behind: its colour, or ([3]) that share of the surface's own
    float anisotropy = 0.0f, anisotropyRotation = 0.0f;   // 0..1, turns
    // PBR: how the pictures lie on the UVs (u * tile[0] + tile[2], v * tile[1] + tile[3]), and a second layer of them,
    // blended in by the red of `mask` (none: one layer). A missing upper map leaves that input to the lower layer.
    float tile[4] = {1, 1, 0, 0}, tileB[4] = {1, 1, 0, 0}, tileMask[4] = {1, 1, 0, 0};
    uint32_t mask = 0, textureB = 0, normalB = 0, roughnessB = 0;
    // values that change with the angle of view (Cycles Fresnel, Layer Weight): a picture of a column each and 8 rows of
    // angles (cosine (row / 7)^2). angle: the column + 1 of colour, roughness, metallic, alpha, emission (0: none), columns
    uint32_t angleMap = 0;
    float angle[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    bool moving = false;        // modelLater differs from model (an animated object); else the object stands still for the velocity pass
    float modelLater[16];       // the object's place a little later (see ViewFrame::motionBlur)
    uint32_t firstIndex, indexCount;   // the part of the mesh's triangles to draw; indexCount 0 = all of them
    // instancing: an id given to InteropSetInstances. The item is drawn once at each of those places, each taking the mesh into the
    // item's own space first (model * place; modelLater * the place's later one). 0: drawn once, at model; an unknown id: not drawn.
    uint32_t instances = 0;
    // plain materials: the share of each channel that mirrors (red, green, blue; times metallicMap's picture when there
    // is one), and the roughness of that mirroring
    float mirror[4] = {0, 0, 0, 0};
    // plain materials, XSI's Snow texture: rgb snow colour and its thickness; rgb ground colour and the threshold; the depth
    // decay (above 0: this surface has snow). The albedo picture's red is then half plus the snow's noise.
    float snow[12] = {0};
};

// Places for instanced items (DrawItem::instances): `count` matrices (16 floats each, column major), and where each will be a little
// later for motion blur (null: where it is now). Replaces the places with this id; the renderer keeps a copy (InteropClearMeshes
// lets them all go).
void InteropSetInstances(uint32_t id, const float* places, const float* later, uint32_t count);
void InteropRemoveInstances(uint32_t id);

// vertices: 8 floats each (position, normal, u, v). indices == nullptr keeps the mesh's current triangles.
// True displacement on the graphics card: the mesh is split and moved there (arguments as for Subdivide and Displace,
// `base` having 8 floats a node). Needs what ray tracing needs; InteropCanDisplace says whether that is there.
struct GpuDisplaced {
    std::vector<std::pair<uint32_t, uint32_t>> ranges;   // first index and count of each given range's triangles
    float nearest = 0.0f, pixels = 0.0f;
    uint32_t triangles = 0;
};
bool InteropCanDisplace(std::string& err);
bool InteropDisplaceMesh(uint32_t id, const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, const uint32_t* weld, uint32_t welds,
                         const std::vector<DisplaceRange>& ranges, const DisplaceView& view, uint32_t budget, int most, GpuDisplaced& out, std::string& err,
                         uint64_t stamp = 0);   // not 0: the same number as before means the same mesh, whose preparation is reused
bool InteropSetMesh(uint32_t id, const float* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount, std::string& err);
// Vertex colours (RGBA8, one per vertex, same order as the vertices) that multiply the surface colour; null takes them away.
bool InteropSetMeshColours(uint32_t id, const uint8_t* rgba, uint32_t vertexCount, std::string& err);
// Motion blur of a deforming mesh: where each vertex (3 floats, in the mesh's own space, same order as the vertices) will be at the
// time ViewFrame::viewLater and DrawItem::modelLater are taken at; null takes them away (the mesh then only moves as a whole).
bool InteropSetMeshLater(uint32_t id, const float* positions, uint32_t vertexCount, std::string& err);

// Volumes (fog, clouds): a box with a density grid, ray-marched in the last pass with the scene's lights.
struct VolumeItem {
    float model[16];         // the box's place (column major); the box itself is low..high in its own units
    float low[3], high[3];
    float colour[3];         // scattering colour
    float density;           // multiplies the grid
    float anisotropy;        // Henyey-Greenstein g, -1..1
    float emission[3];       // light the medium gives out, times emissionStrength
    float absorptionColour[3];   // Cycles' Absorption Color: the colour light has after passing (0: black, all absorbed; 1: none)
    float blackbody[3];      // extra emission, linear rgb (Cycles' blackbody from Temperature, already times its intensity and tint)
    float emissionStrength;
    float absorbed[3];       // absorption on top of the above, for each unit of density (Volume Scatter / Absorption)
    uint32_t grid;           // id given to InteropSetVolumeGrid (0: an even density of 1)
};
// nx * ny * nz densities (x runs fastest), 0 or more; replaces the grid with this id.
// `colour`, `emission` and `absorbed` (3 values a cell, same order) are optional: where they are given they replace the volume's scattering colour,
// emission and added absorption.
bool InteropSetVolumeGrid(uint32_t id, int nx, int ny, int nz, const float* density, std::string& err, const float* colour = nullptr, const float* emission = nullptr,
                          const float* absorbed = nullptr);
void InteropRemoveVolumeGrid(uint32_t id);
// The volumes of the next frames (up to 4 are drawn). A change makes the picture be drawn again.
void InteropSetVolumes(const std::vector<VolumeItem>& volumes);
// Steps of the ray march through a volume (8..128).
void InteropSetVolumeSteps(int steps);
void InteropRemoveMesh(uint32_t id);
void InteropClearMeshes();

// An RGBA8 image; the first row is the bottom of the picture (v = 0). id must not be 0.
bool InteropSetTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err);
void InteropClearTextures();

// The HDR environment (see environment.h): mip levels of 3 floats per pixel, and the diffuse harmonics.
struct EnvironmentImage { int width, height; const float* rgb; };
bool InteropSetEnvironment(const EnvironmentImage* levels, int count, const float diffuse[27], const EnvironmentImage& background, std::string& err);
// The environment's bright parts as lights that cast shadows (8 floats each: direction in the panorama, angular radius,
// irradiance / pi, 0; at most 64), the diffuse harmonics of the rest of the sky, and the luminance where "bright"
// begins. Belongs to the environment set last.
void InteropSetSkyLights(const float* lights, int count, const float rest[27], float threshold);
void InteropClearEnvironment();

// IES profiles of lights (SceneLight::ies): `count` pictures of kIesWidth x kIesHeight values one after another, each the light's
// brightness (IES Texture's Fac) over the horizontal angle 0..2 pi across and the vertical angle 0..pi down.
constexpr int kIesWidth = 256, kIesHeight = 128, kMaxIes = 16;
bool InteropSetIes(const float* values, int count, std::string& err);

// The table tone map 3 looks colours up in: size^3 colours, red changing fastest (see color_lut.h).
bool InteropSetColourTable(const float* rgb, int size, std::string& err);

// Renders the items and composites them into the bound GL framebuffer at the current viewport, with depth,
// leaving the GL state as it found it. Pixels no mesh covers keep what the host drew.
// How a picture file of an FX Tree image clip is read (RGBA bytes, bottom row first; false: unreadable). The plug-in sets it; the renderer does not read files itself.
typedef bool (*FxPictureLoader)(const std::wstring& path, std::vector<uint8_t>& rgba, int& width, int& height);
void InteropSetPictureLoader(FxPictureLoader loader);
void InteropSetTrace(void (*trace)(const std::string&));   // one-line notes of the risky first steps (written to the report before they run)
std::string InteropPinnedNote();   // host copy mode: whether pinned memory is used, and why not
std::string InteropColourNote();   // the format the last frame was handed to OpenGL in (ViewFrame::colourPrecision), and why
// The Khronos validation layer with synchronization validation (when installed): XSIVK_VALIDATE=1, or this call before Vulkan starts.
void InteropRequestValidation();
std::string InteropValidationNote();   // whether validation is on, and why not
int InteropValidationCount(std::vector<std::string>* first = nullptr);   // its warnings and errors so far (the first ones in `first`); kept after a shutdown
bool InteropRender(const ViewFrame& frame, const std::vector<DrawItem>& items, std::string& err);
void InteropShutdown();
// After a render: how many frames the view's average holds (0 without refinement; temporal anti-aliasing alone: the frames of an
// unchanged picture blended so far), and whether more would add to it.
int InteropRefined();
bool InteropWantsMore();
int InteropSkippedFrames();   // host copy mode: frames that were not rendered because the picture had not changed
std::string InteropDeviceName();
std::string InteropFaultReport();   // after a lost device: the last passes the GPU reached (NVIDIA checkpoints)
// GPU time of each pass (timestamp queries after each one), added up while on; switching on starts over. InteropGpuTimes:
// one line per pass, average milliseconds of the frames that were rendered since.
void InteropSetGpuTiming(bool on);
bool InteropGpuTiming();
std::string InteropGpuTimes();
std::string InteropSyncMode();   // how Vulkan and OpenGL are ordered (needs a current OpenGL context)
bool InteropHasRayTracing();   // meaningful after the first call that started Vulkan
