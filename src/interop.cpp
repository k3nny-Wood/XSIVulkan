#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include "gl_api.h"
#include <vulkan/vulkan.h>
#include "interop.h"
#include "fx_graph.h"
#include "color_lut.h"
#include "spirv.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <execution>
#include <numeric>
#include <map>
#include <sstream>
#include <cstdio>
#include <memory>
#include <mutex>
#include <tuple>
#include <vector>
#include <initializer_list>

namespace {

#define VK_GLOBAL(X) X(vkCreateInstance)
#define VK_INSTANCE(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceProperties2) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define VK_DEVICE(X) \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass) \
    X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateCommandPool) \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkFreeCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdPushConstants) \
    X(vkCmdDraw) X(vkCmdDrawIndexed) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkQueueWaitIdle) X(vkQueueSubmit) \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreateDescriptorPool) \
    X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkFreeDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdBindDescriptorSets) \
    X(vkCmdPipelineBarrier) X(vkCmdCopyImageToBuffer) X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCreateComputePipelines) X(vkCmdDispatch) X(vkCmdDispatchIndirect) X(vkCmdUpdateBuffer) X(vkCmdCopyBuffer) X(vkCmdCopyBufferToImage) X(vkCmdBlitImage) X(vkCreateFence) X(vkDestroyFence) X(vkGetFenceStatus) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) \
    X(vkDestroySemaphore) X(vkGetMemoryWin32HandleKHR) X(vkGetSemaphoreWin32HandleKHR) \
    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults)
#define VK_RAY(X) \
    X(vkGetBufferDeviceAddress) X(vkCreateAccelerationStructureKHR) X(vkDestroyAccelerationStructureKHR) X(vkGetAccelerationStructureBuildSizesKHR) \
    X(vkCmdBuildAccelerationStructuresKHR) X(vkGetAccelerationStructureDeviceAddressKHR)

#define VK_DECL(n) PFN_##n n = nullptr;
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr_ = nullptr;
VK_GLOBAL(VK_DECL) VK_INSTANCE(VK_DECL) VK_DEVICE(VK_DECL) VK_RAY(VK_DECL)
PFN_vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceFeatures2_ = nullptr;
PFN_vkEnumerateDeviceExtensionProperties vkEnumerateDeviceExtensionProperties_ = nullptr;
PFN_vkGetMemoryHostPointerPropertiesEXT vkGetMemoryHostPointerPropertiesEXT_ = nullptr;
// NVIDIA's diagnostic checkpoints: each pass leaves a marker in the command stream, and after a lost device the queue says which ones it reached
PFN_vkCmdSetCheckpointNV vkCmdSetCheckpointNV_ = nullptr;
PFN_vkGetQueueCheckpointDataNV vkGetQueueCheckpointDataNV_ = nullptr;
VkDeviceSize g_hostAlign = 0;       // VK_EXT_external_memory_host: the alignment of memory the card may take over (0: the extension is not there)
void (*g_trace)(const std::string&) = nullptr;
std::string g_pinnedNote;
void Trace(const std::string& line) { if (g_trace) g_trace(line); }
bool UseHostCopy();

// XSIVK_VALIDATE=1 (or InteropRequestValidation): the Khronos validation layer, with synchronization validation, when it is installed.
// Its warnings and errors are counted, and the first ones kept and written to the trace. Outside State: it outlives a shutdown.
struct Validation {
    bool asked = false, on = false;
    std::string note = "validation off";
    int count = 0;
    std::vector<std::string> first;
    std::mutex lock;   // the layer may report from the driver's threads
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT destroy = nullptr;
} g_validation;

VKAPI_ATTR VkBool32 VKAPI_CALL OnValidation(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                            const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity < VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) return VK_FALSE;
    const std::string line = std::string(severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "validation error: " : "validation warning: ") +
                             (data && data->pMessage ? data->pMessage : "");
    bool kept = false;
    {
        std::lock_guard<std::mutex> hold(g_validation.lock);
        ++g_validation.count;
        if (g_validation.first.size() < 20) { g_validation.first.push_back(line); kept = true; }
    }
    if (kept) Trace(line);   // the first ones only: the same complaint can come every frame
    return VK_FALSE;   // the call goes on as it would without the layer
}

struct Push { float mvp[16]; float normal[3][4]; float color[4]; };   // 128 bytes: the size every device guarantees
const VkFormat kFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_SFLOAT};   // colour, depth
const GLenum kGlFormats[2] = {GL_RGBA8, GL_R32F};
// The finished picture handed to OpenGL (ViewFrame::colourPrecision): the format of the shared colour image and of the passes writing it,
// how OpenGL takes it, its bytes a pixel (host copy), its bits a channel, and the dither added before it is rounded (a step of the
// format, colour and alpha; see dither.glsl). The first is kFormats[0] as it always was. 10 bits keep only 2 bits of alpha (the coverage
// the host blends by): four levels, which no dither helps, so its alpha is not dithered.
enum Handoff { kHandoff8, kHandoffDither8, kHandoff10, kHandoffHalf, kHandoffs };
struct HandoffFormat { VkFormat vk; GLenum gl, glType; uint32_t bytes; int bits; float ditherColour, ditherAlpha; const char* name; };
const HandoffFormat kHandoffFormats[kHandoffs] = {
    {VK_FORMAT_R8G8B8A8_UNORM, GL_RGBA8, GL_UNSIGNED_BYTE, 4, 8, 0.0f, 0.0f, "8-bit"},
    {VK_FORMAT_R8G8B8A8_UNORM, GL_RGBA8, GL_UNSIGNED_BYTE, 4, 8, 1.0f / 255.0f, 1.0f / 255.0f, "8-bit, dithered"},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, GL_RGB10_A2, GL_UNSIGNED_INT_2_10_10_10_REV, 4, 10, 1.0f / 1023.0f, 0.0f, "10-bit (2-bit alpha)"},
    {VK_FORMAT_R16G16B16A16_SFLOAT, GL_RGBA16F, GL_HALF_FLOAT, 8, 16, 0.0f, 0.0f, "16-bit float"}};
struct GpuLight { float positionType[4], directionCone[4], color[4], shape[4], axisU[4], axisV[4]; };   // std140 and std430 alike
// Shadow maps: a layer for each spot, area or infinite light in one array, six for each point light in another, which grows
// with the number of point lights casting (one has full size maps, more have half size ones: 192 MB at the eight the setting
// allows). Layers are numbered through: the flat array's first, then the point lights'.
constexpr int kFlatLayers = 8, kPointLayers = 48, kShadowLayers = kFlatLayers + kPointLayers, kShadowSize = 2048;
// Up to this many lights live in the view's block, and every pixel takes all of them. More go into a storage buffer, all of
// them, and are culled by tiles of the screen (CullLights).
constexpr int kPlainLights = 16;
struct LightBlock {   // std140, as in scene.glsl
    float projection[16], inverseProjection[16], inverseView[16];
    float info[4], environment[4], exposure[4], effects[4], sizes[4], shadowing[4], harmonics[9][4];
    GpuLight lights[kPlainLights];
    float shadows[kShadowLayers][16];
    float shadowInfo[kShadowLayers][4];
    float view[16], trace[4], trace2[4];
    float skyInfo[4], skyLamps[128][4];
    float contact[4], sun[4];
    float debug[4];   // x: the debug view (ViewFrame::debugView), 0 none
    float denoise[4]; // y: the bounce light's rays turned this frame (ViewFrame::denoise)
    float shadowRays[4];   // lights shadowed by rays: rays to each, tan of half a light's size, how far they turn this frame
    float tiling[4];  // x: 1 when the lights are in the storage buffer, y: 1 when they are culled by tiles, z: tile size in pixels, w: cut-off (CullLights)
};
constexpr uint32_t kRayTextures = 256;
struct GpuExtra { float scatter[4], radius[4], emission[4], glass[4], shade[4], maps[4], coat[4], coatTint[4], sheen[4], sheenTint[4], tile[4], tileB[4], tileMask[4], layers[4], edge[4], behind[4], angle[4], angleMore[4], toon[4], hair[4], hairB[4], hairC[4]; };   // as in mesh.frag
struct GpuPlace { float rows[3][4], later[3][4]; uint32_t item[4]; };   // as in place.glsl
constexpr int kMaps = 14;   // base, normal, specular, roughness, metallic, ambient occlusion, height, emission, alpha; mask, and the upper layer's base, normal, roughness; the angle pictures
constexpr uint32_t kMaterialSets = 1000;
constexpr uint32_t kPostSlots = 13;
constexpr uint32_t kFxInputs = 6;
struct FxValues { float p[6][4]; };   // as in fx.glsl
const VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;   // Vulkan's own depth test; not shared

struct Shared { VkImage image{}; VkDeviceMemory memory{}; VkImageView view{}; GLuint glMemory = 0, glTexture = 0; };

// usage: as made by Fill or FillGeometry (0: made elsewhere). local: mesh geometry in the card's own memory, which the processor cannot
// write (it arrives through a staging buffer, see FillGeometry); place: where FillGeometry put it (1 card memory the processor writes,
// 2 card memory through staging, 3 system memory; 0: not geometry)
struct Buffer { VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped = nullptr; VkDeviceSize capacity = 0; VkBufferUsageFlags usage = 0; bool local = false; uint8_t place = 0; };

struct Structure { VkAccelerationStructureKHR handle{}; Buffer storage, scratch; uint64_t address = 0, version = 0; unsigned long long lastUse = 0; };   // lastUse: S.frame of the last frame that traced it

// a view's average: two pairs of images (light; colours shown as they are), written in turn. A still view's frames are averaged in it
// (refinement); a moving view's are blended into it (temporal anti-aliasing), which carries on from what the refinement left, and back.
struct History {
    Shared image[2][2];
    VkFramebuffer fb[2] = {};
    VkDescriptorSet add[2] = {}, resolve[2] = {};   // writing pair k from the other one; reading pair k
    unsigned long long signature = 0, lastUse = 0;
    int count = 0, current = 0;
    bool fresh = true;
    // temporal anti-aliasing, made the first time it runs: the depth of the frame beside each pair, the pass writing pair k (and its
    // depth) from the other one
    Shared depth[2];
    VkFramebuffer blendFb[2] = {};
    VkDescriptorSet blend[2] = {};
    float viewProjection[16] = {};   // of the frame that wrote pair `current`, without its shift
    unsigned long long settings = 0, written = 0;   // what that frame was made with besides the camera and the scene (TemporalSettings); its S.frame
    bool held = false, deep = false;   // pair `current` holds a picture of this view to carry on from; the depth beside it is that frame's
    int phase = 0;    // where the shifts are in their sequence
    int steady = 0;   // without refinement: frames of an unchanged picture blended since it last changed
    // the bounce light's denoiser (ViewFrame::denoise), at half resolution: two sets of the light kept, its moments and the
    // surfaces it was kept for, written in turn; the latest one was written by the frame with these matrices and settings
    Shared kept[2][3];
    VkFramebuffer fbKept[2] = {};
    int keptLatest = 0;
    bool keptValid = false;           // the latest set holds this view's last frame
    unsigned long long keptKey = 0;
    unsigned keptFrames = 0;
    float keptViewProjection[16] = {}, keptDepthRow[4] = {};
};

// everything tied to one viewport size in one GL context
struct FxState;   // the FX graph of the view (see RecordPost)

struct Target {
    FxState* fx = nullptr;
    std::map<unsigned long long, History> histories;   // by view
    VkFramebuffer fbResolve{};
    HGLRC context{};
    int w = 0, h = 0;
    Shared img[2];
    int handoff = kHandoff8;   // the format of img[0] (kHandoffFormats), and of the passes that write it
    Buffer readback[2][2];   // host copy mode: [set][image]; the shared images arrive here instead of through shared memory (a second set when a frame may lag behind)
    int writeSet = 0, lastWritten = 0, prevWritten = 0;   // host copy: the set the next frame writes, the last one written, the one before
    bool hasPrev = false;
    // pinned memory (AMD): both buffer sets are ordinary system memory that Vulkan writes and OpenGL reads as a pixel buffer, no copy by the processor
    bool pinned = false;
    void* pinMemory[2][2] = {};
    GLuint pinBuffer[2][2] = {};
    GLsync pinFence[2] = {};   // OpenGL's reading of a set is over when this has passed; Vulkan writes the set again only then
    unsigned long long shownSignature = 0, setSignature[2] = {};   // host copy: what the OpenGL textures were last made from; what each buffer set holds
    bool shown = false, shownFinal = false, setFinal[2] = {};      // (final: the refinement of that picture was finished)
    Shared depth, occlusion, blurred, lit, reflect, normals, hostDepth;   // between the passes, not shared
    VkFramebuffer fbDepth{}, fbOcclusion{}, fbBlur{}, fbMesh{};
    VkDescriptorSet postSet{};
    Shared bounce, bounceTemp;   // half resolution
    Shared scatterLight, scatterRadius, scatterColour, scattered;   // subsurface scattering
    Shared backDepth;   // and the far side of the scattering surfaces
    VkFramebuffer fbBack{};
    // post effects: the picture in linear light, its half size copy, the finished picture before the last step, the glow
    Shared hdr, half_, ldr, bright, blurAcross[5], blurDown[5], glow;
    VkFramebuffer fbHdr{}, fbHalf{}, fbLdr{}, fbPresent{}, fbBright{}, fbAcross[5] = {}, fbDown[5] = {}, fbGlow{};
    VkDescriptorSet halfSet{}, brightSet{}, acrossSet[5] = {}, downSet[5] = {}, glowSet{}, compositeSet{}, presentSet{};
    VkFramebuffer fbScatter{}, fbMeshScatter{};
    // see-through surfaces, drawn apart from the rest: made the first time a view shows one
    Shared glassDepth, glassLit, glassReflect, glassNormals, glassHostDepth, glassLight, glassRadius, glassTint;
    Shared layers;   // the see-through surfaces behind the nearest, laid over one another
    VkFramebuffer fbGlassDepth{}, fbGlass{}, fbLayers{};
    VkDescriptorSet scatterSet{}, scatteredSet{};   // the scattering pass's inputs; the last pass reading its result
    Buffer extras;
    VkFramebuffer fbBounce{}, fbBounceTemp{};
    VkDescriptorSet blurSet[2] = {};   // post sets whose second image is bounce, bounceTemp
    // the bounce light's denoiser, made the first time a view denoises: the variance going through the filter passes beside
    // bounceTemp and bounce (fbSpread: bounceTemp with spread[0], bounce with spread[1]); the sets of its passes (over time,
    // the first pass across the picture, the passes reading bounceTemp and bounce), pointed at the view's history each frame
    Shared spread[2];
    VkFramebuffer fbSpread[2] = {};
    VkDescriptorSet denoiseSet[4] = {};
    // traced reflections on their way through the filter, made the first time a view smooths them
    Shared mirrored[2];
    VkFramebuffer fbMirrored[2] = {};
    VkDescriptorSet mirroredSet[2] = {};   // post sets whose second image is mirrored[0], mirrored[1]
    Structure scene;                   // over this frame's items
    Buffer instances, surfaces;
    Buffer places;                     // the places of this frame's instanced items (set 2 of S.layout), made the first time a view has one
    VkDescriptorSet placeSet{};
    VkDescriptorSet raySet{};
    VkFramebuffer framebuffer{};   // the last pass, into the shared images
    VkCommandBuffer cmd{};
    VkFence fence{};
    uint64_t lastSubmit = 0;   // S.submits when this target last submitted with its fence
    VkSemaphore vkDone{}, glDone{};
    GLuint glVkDone = 0, glGlDone = 0;
    bool glSignalled = false;   // GL has signalled glDone, so the next Vulkan submit waits for it
    unsigned long long lastUse = 0;
    Buffer lightBuffer;
    VkDescriptorSet lightSet{};
    Buffer manyLights, lightTiles;  // more than kPlainLights lights: all of them, and the tiles' lists (bindings 12 and 13 of lightSet)
    std::vector<GpuLight> allLights;   // this frame's lights in view space (FillScene)
    std::vector<uint32_t> tileLists;   // and the tiles' lists (CullLights)
    Buffer volumeHeader;            // this frame's volumes (binding 10 of lightSet)
    Buffer fxProgram;               // the FX graph's programs for this frame (binding 9 of lightSet), made with the first FX run
    // motion blur, made the first time a view blurs: the velocity of each pixel (and the depth it was drawn with), the blurred picture
    Shared velocity, velocityDepth, motionPic, velocityH, velocityMax;
    VkFramebuffer fbVelocityH{}, fbVelocityMax{}, fbVelocity{}, fbMotionPic{};
    VkDescriptorSet motionSet{}, motionBackSet{}, dilateSetH{}, dilateSetV{};
    // temporal anti-aliasing, made the first time a view uses it: the host's depth drawn again without the shift (into img[1]), with a depth of its own
    Shared unshiftedDepth;
    VkFramebuffer fbUnshifted{};
    // GPU timing (InteropSetGpuTiming): timestamps written between the passes of the frame last submitted, and what ends at each
    VkQueryPool queries{};
    std::vector<const char*> stamped;
};

struct Mesh { Buffer vertices, indices, colours, later; uint32_t colourCount = 0, laterCount = 0; bool coloured = false; uint32_t vertexCount = 0, indexCount = 0; float low[3] = {0, 0, 0}, high[3] = {0, 0, 0}; uint64_t version = 0; };

// The places of instanced items (InteropSetInstances): the rows of each 3x4 matrix, now and a little later (empty: as now), and for each
// mesh drawn at them the box around all of its places (in the item's space), kept while the mesh and the places stay the same.
struct PlaceBox { uint64_t mesh = 0, places = 0; float low[3], high[3]; };
struct PlaceSet { std::vector<float> rows, later; uint32_t count = 0; uint64_t version = 0; std::map<uint32_t, PlaceBox> boxes; };

struct Texture { VkImage image{}; VkDeviceMemory memory{}; VkImageView view{}; };

struct State {
    HMODULE loader{};
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family = 0;
    VkRenderPass pass{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{}, depthPipeline{}, shadowPipeline{}, occlusionPipeline{}, blurPipeline{}, finalPipeline{};
    VkRenderPass depthPass{}, occlusionPass{}, meshPass{};
    VkDescriptorSetLayout postLayout{};
    VkPipelineLayout postPipelineLayout{};
    VkSampler pointSampler{}, shadowSampler{};
    bool rays = false;   // the GPU has ray queries
    VkRenderPass bouncePass{}, scatterPass{}, meshScatterPass{}, layerPass{};
    VkPipeline scatterPipeline{}, meshScatterPipeline{};   // the shading pass writing the scattering images as well
    VkPipeline layerPipeline[2]{}, rayLayerPipeline[2]{};  // see-through surfaces behind the nearest: insides, outsides
    VkPipeline backPipeline{};   // a depth pass keeping the farthest surface
    VkPipeline depthMaskPipeline{}, shadowMaskPipeline{};   // depth passes that cut out alpha masked surfaces
    VkRenderPass hdrPass{}, ldrPass{}, presentPass{};
    VkDescriptorSetLayout fxLayout{};
    VkPipelineLayout fxPipelineLayout{};
    VkSampler linearClamp{};
    VkPipeline fxPixelPipeline{}, fxFilterPipeline{}, fxDofPipeline{}, fxGeometryPipeline{}, fxDisplayPipeline{}, finalHdrPipeline{}, tracedFinalHdrPipeline{}, halfPipeline{}, brightPipeline{}, acrossPipeline{}, glowPipeline{}, compositePipeline{}, presentPipeline{};
    VkDescriptorSetLayout rayLayout{};
    VkPipelineLayout rayPipelineLayout{};
    VkPipeline bouncePipeline{}, blurPipeline1{}, blurPipeline2{}, tracedFinalPipeline{};
    VkPipeline reflectPipeline{}, smoothPipeline[3] = {};
    VkRenderPass accumulatePass{};
    VkPipeline accumulatePipeline{}, resolvePipeline{};
    VkRenderPass velocityPass{};
    VkPipeline velocityPipeline{}, motionPipeline{};   // motion blur
    VkRenderPass blendPass{}, unshiftedPass{};   // temporal anti-aliasing: the blend into a view's average; the host's depth without the shift
    VkPipeline blendPipeline{}, unshiftedPipeline{}, unshiftedMaskPipeline{};
    std::map<unsigned long long, unsigned long long> viewFrames;   // by view: S.frame of its last frame rendered (at any size)
    VkRenderPass denoiseTimePass{}, denoiseSpacePass{};   // the bounce light's denoiser
    VkPipeline denoiseTimePipeline{}, denoiseSpacePipeline{};
    // the passes ending in the shared colour image, for each handoff format: the first are pass, ldrPass, presentPass and their pipelines
    // above; the others are made the first time a view asks for them (EnsureHandoff), with the finished picture before the last step in
    // 16-bit float and the dither of their format
    struct HandoffPasses { VkRenderPass pass{}, ldrPass{}, presentPass{}; VkPipeline final{}, tracedFinal{}, composite{}, present{}; };
    HandoffPasses handoff[kHandoffs];
    int handoffSupport[kHandoffs] = {};   // whether the format can be shared or copied here: 0 not asked yet, 1 yes, -1 no (handoffWhy)
    std::string handoffWhy[kHandoffs];
    std::string handoffNote;   // the format the last frame was handed over in, and why (InteropColourNote)
    VkPipelineLayout meshRayLayout{};   // the shading pass with the ray tracing set: lights shadowed by rays
    VkPipeline rayShadowPipeline{}, rayShadowScatterPipeline{};
    unsigned long long content = 1;   // moves on when anything handed to the renderer changes
    int refined = 0;
    bool wantsMore = false;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Structure> parts;   // by mesh, first index, index count
    // structures no longer used, freed once no frame submitted before they were let go can still be running (another view's included)
    struct Retired { uint64_t serial = 0; Structure structure; Buffer buffer; };   // serial: S.submits when let go
    std::vector<Retired> retired;
    std::vector<Buffer> spare;   // buffers Fill and FillGeometry made, let go and finished with: a mesh edit takes one instead of allocating
    VkDeviceSize spareBytes = 0;
    // mesh geometry on its way into the card's own memory: copied from `staging` at the start of the next frame (see FillGeometry);
    // round: the frame that recorded the copy (0: not yet), whose submit lets the staging buffer go
    struct Upload { Buffer staging; VkBuffer dst{}; VkDeviceSize size = 0; uint64_t round = 0; };
    std::vector<Upload> uploads;
    uint64_t uploadRound = 0;
    VkDeviceSize geometryBytes[3] = {};   // mesh geometry now in each place (Buffer::place 1, 2, 3)
    VkDeviceSize stagedBytes = 0;         // copied through staging since GPU timing was switched on
    uint64_t submits = 0;   // fenced frame submits so far
    uint64_t meshVersion = 0;
    uint64_t textureVersion = 0;   // moves on whenever a texture is made or let go (alpha masked shadow casters read them)
    Shared shadowMaps;   // an array of depth layers; its view covers all of them
    Shared pointShadowMaps;   // the same for point lights (kFlatLayers on)
    int pointLayers = 0, pointSize = 1;   // what it is built for: the layers in use (two empty ones when none), texels a side
    VkImageView shadowLayer[kShadowLayers] = {};
    VkFramebuffer shadowFramebuffer[kShadowLayers] = {};
    // what each shadow map layer holds: a key made of its light's matrix and the casters drawn into it (0: not known). A frame whose key
    // for a layer is the same is not drawn again: the layer still holds it (every view shares the maps, so a view whose lights differ
    // draws over them, and the key says so)
    uint64_t shadowKey[kShadowLayers] = {};
    uint64_t shadowLayersDrawn = 0, shadowLayersKept = 0;   // since GPU timing was switched on (XsiVkStats)
    uint64_t partsBuilt = 0, partTriangles = 0, sceneBuilds = 0, sceneInstances = 0;   // ray tracing structures made, likewise
    uint64_t viewDraws = 0, viewCulled = 0, shadowDraws = 0, shadowCulled = 0;   // and items drawn or left out as outside the view, a shadow map
    uint64_t placedDraws = 0, placedCopies = 0;   // instanced items drawn in the views, and their instances
    VkCommandPool pool{};
    std::string deviceName;
    std::map<uint32_t, Mesh> meshes;
    Buffer white;   // opaque white vertex colours, for meshes that have none
    // instancing: the places by id; the layout of a view's places (set 2 of `layout`); the pipelines that draw meshes made again with
    // mesh_placed.vert (velocity_placed.vert), by the one each stands in for, the first time an item is instanced; while a frame is
    // recorded, the set of its places and where each item's begin among them (by the item's number)
    std::map<uint32_t, PlaceSet> placeSets;
    uint64_t placeVersion = 0;
    VkDescriptorSetLayout placeLayout{};
    std::map<VkPipeline, VkPipeline> placed;
    VkDescriptorSet placeSet{};
    const DrawItem* placeItems = nullptr;
    std::vector<uint32_t> firstPlace;
    uint32_t traceLimit = 0;   // ray tracing: the most instances the scene's structure may hold
    struct VolumeGrid { int nx = 0, ny = 0, nz = 0; std::vector<float> data, colour, emission, absorbed; uint32_t offset = 0, colourOffset = 0, emissionOffset = 0, absorbedOffset = 0; };
    std::map<uint32_t, VolumeGrid> volumeGrids;
    Buffer volumeData;           // every grid, one after the other (always something in it: the shader's binding 11)
    std::vector<VolumeItem> volumes;
    int volumeSteps = 40;
    std::map<uint32_t, Texture> textures;   // 0 is the white pixel
    VkSampler sampler{}, environmentSampler{};
    std::map<std::array<uint32_t, kMaps>, VkDescriptorSet> materials;   // one set per combination of maps in use
    Texture environment, black, background;
    Texture iesMap;        // the lights' IES profiles, one under another (binding 16 of lightSet)
    int iesCount = 0;
    Texture colourTable;   // a strip of slices, one for each blue
    bool hasColourTable = false;
    int environmentLevels = 0;
    float harmonics[27] = {};
    float restHarmonics[27] = {}, skyLamps[64 * 8] = {}, skyThreshold = 0.0f;   // for shadows cast by the sky
    int skyLampCount = 0;
    VkDescriptorSetLayout setLayout{}, lightLayout{};
    VkDescriptorPool descriptors{};
    bool inFlight = false;   // work was submitted since the queue was last idle: buffers may still be read
    std::vector<std::unique_ptr<Target>> targets;
    std::vector<std::pair<HGLRC, GLuint>> programs;   // composite program per GL context
    unsigned long long frame = 0;
    // images made since the last frame's commands began: their first use may be a read, so the next frame clears them and puts them in the
    // layout they are read in (a pass that writes one starts from an undefined layout anyway); none are added while a frame is being recorded
    struct Unwritten { VkImage image; bool depth; uint32_t layers; };
    std::vector<Unwritten> unwritten;
    bool recording = false;
    // GPU timing: what a timestamp tick is in nanoseconds, how many of its bits count (0: the queue has no timestamps)
    float timestampPeriod = 0.0f;
    uint32_t timestampBits = 0;
    bool timing = false;
    struct PassTime { double ms = 0.0; int frames = 0; int order = 0; };
    std::map<std::string, PassTime> passTimes;   // added up since timing was switched on
    int timedFrames = 0;
    double timedTotal = 0.0;
} S;

#define VKCHECK(call) do { const VkResult r_ = (call); if (r_ != VK_SUCCESS) { err = std::string(#call) + " failed (" + std::to_string(r_) + ")"; return false; } } while (0)

bool UploadTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err);
struct Texture;
bool BuildEnvironment(Texture& t, const EnvironmentImage* levels, int count, std::string& err);
void ForgetMaterials();

struct ColourAttachment { VkFormat format; VkImageLayout final; };
struct DepthAttachment { VkFormat format = VK_FORMAT_UNDEFINED; VkImageLayout initial{}, final{}, during{}; };

// A render pass that clears its colours (and a depth attachment it starts from scratch; one with a starting layout is kept).
bool MakePass(const std::vector<ColourAttachment>& colours, const DepthAttachment& depth, VkRenderPass& out, std::string& err) {
    std::vector<VkAttachmentDescription> att;
    std::vector<VkAttachmentReference> refs;
    VkAttachmentDescription a{};
    a.samples = VK_SAMPLE_COUNT_1_BIT; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    for (const ColourAttachment& c : colours) {
        a.format = c.format; a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; a.finalLayout = c.final;
        refs.push_back({uint32_t(att.size()), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
        att.push_back(a);
    }
    VkAttachmentReference depthRef{uint32_t(att.size()), depth.during};
    if (depth.format != VK_FORMAT_UNDEFINED) {
        a.format = depth.format; a.loadOp = depth.initial == VK_IMAGE_LAYOUT_UNDEFINED ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.initialLayout = depth.initial; a.finalLayout = depth.final;
        att.push_back(a);
    }
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount = uint32_t(refs.size()); sub.pColorAttachments = refs.data();
    if (depth.format != VK_FORMAT_UNDEFINED) sub.pDepthStencilAttachment = &depthRef;
    // each pass waits for everything before it: simple, and the passes follow one another anyway
    const VkAccessFlags any = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    const VkSubpassDependency dep[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, any, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, any, 0}};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = uint32_t(att.size()); rp.pAttachments = att.data(); rp.subpassCount = 1; rp.pSubpasses = &sub; rp.dependencyCount = 2; rp.pDependencies = dep;
    VKCHECK(vkCreateRenderPass(S.device, &rp, nullptr, &out));
    return true;
}

struct ShaderCode { const uint32_t* words = nullptr; size_t bytes = 0; };
template <size_t N> ShaderCode Code(const uint32_t (&words)[N]) { return {words, sizeof words}; }
enum DepthUse { DepthNone, DepthWrite, DepthTest, DepthFarthest };
struct PipelineSpec { ShaderCode vertex, fragment; VkPipelineLayout layout; VkRenderPass pass; bool vertices; uint32_t colours; DepthUse depth; bool bias; VkPipeline* out; bool laterPositions = false;   // laterPositions: binding 1 holds whole vertices too, read for their position (motion blur of deforming meshes)
                     const VkSpecializationInfo* fragmentConstants = nullptr;
                     bool over = false; };   // over: premultiplied colours laid over what is there   // the fragment shader's specialization constants (the dither, dither.glsl)

bool BuildPipeline(const PipelineSpec& spec, std::string& err) {
    VkShaderModule mod[2] = {};
    VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    const uint32_t stages = spec.fragment.words ? 2 : 1;
    for (uint32_t i = 0; i < stages; ++i) {
        const ShaderCode& code = i ? spec.fragment : spec.vertex;
        sm.codeSize = code.bytes; sm.pCode = code.words;
        VKCHECK(vkCreateShaderModule(S.device, &sm, nullptr, &mod[i]));
        st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT; st[i].module = mod[i]; st[i].pName = "main";
        if (i) st[i].pSpecializationInfo = spec.fragmentConstants;
    }
    const VkVertexInputBindingDescription binding[2] = {{0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}, {1, 4, VK_VERTEX_INPUT_RATE_VERTEX}};   // 1: the vertex colours (RGBA8)
    const VkVertexInputAttributeDescription attributes[4] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float)}, {2, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)}, {3, 1, VK_FORMAT_R8G8B8A8_UNORM, 0}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (spec.vertices) { vi.vertexBindingDescriptionCount = 2; vi.pVertexBindingDescriptions = binding; vi.vertexAttributeDescriptionCount = 4; vi.pVertexAttributeDescriptions = attributes; }
    const VkVertexInputBindingDescription laterBinding[2] = {{0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}, {1, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}};
    const VkVertexInputAttributeDescription laterAttributes[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {3, 1, VK_FORMAT_R32G32B32_SFLOAT, 0}};
    if (spec.vertices && spec.laterPositions) { vi.pVertexBindingDescriptions = laterBinding; vi.vertexAttributeDescriptionCount = 2; vi.pVertexAttributeDescriptions = laterAttributes; }
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = spec.depth != DepthNone; depth.depthWriteEnable = spec.depth == DepthWrite || spec.depth == DepthFarthest; depth.depthCompareOp = spec.depth == DepthFarthest ? VK_COMPARE_OP_GREATER : VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = 1; vs.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    if (spec.bias) { rs.depthBiasEnable = VK_TRUE; rs.depthBiasConstantFactor = 1.25f; rs.depthBiasSlopeFactor = 1.75f; }
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba[8] = {};
    for (auto& b : ba) b.colorWriteMask = 0xF;
    if (spec.over) {
        ba[0].blendEnable = VK_TRUE;
        ba[0].srcColorBlendFactor = ba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba[0].dstColorBlendFactor = ba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = spec.colours; cb.pAttachments = ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = stages; gp.pStages = st; gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vs;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pColorBlendState = &cb; gp.pDynamicState = &ds; gp.pDepthStencilState = &depth; gp.layout = spec.layout; gp.renderPass = spec.pass;
    const VkResult made = vkCreateGraphicsPipelines(S.device, VK_NULL_HANDLE, 1, &gp, nullptr, spec.out);
    for (VkShaderModule m : mod) if (m) vkDestroyShaderModule(S.device, m, nullptr);
    if (made != VK_SUCCESS) { err = "pipeline creation failed (" + std::to_string(made) + ")"; return false; }
    return true;
}

bool BuildShadowMaps(std::string& err);
void DestroyShadowLayers(Shared& maps, int first, int count);
void Sampled(VkDescriptorSet set, uint32_t binding, VkSampler sampler, VkImageView view, VkImageLayout layout);

bool InitVulkan(std::string& err) {
    if (S.finalPipeline) return true;
    std::string missing;
    if (!GlApiLoad(missing)) { err = "OpenGL is missing: " + missing; return false; }
    GLubyte glUuid[16] = {};
    glGetUnsignedBytei_vEXT(GL_DEVICE_UUID_EXT, 0, glUuid);

    S.loader = LoadLibraryA("vulkan-1.dll");
    if (!S.loader) { err = "vulkan-1.dll is not installed"; return false; }
    vkGetInstanceProcAddr_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(S.loader, "vkGetInstanceProcAddr"));
    if (!vkGetInstanceProcAddr_) { err = "vkGetInstanceProcAddr is missing"; return false; }
#define VK_LOADG(n) n = reinterpret_cast<PFN_##n>(vkGetInstanceProcAddr_(nullptr, #n));
    VK_GLOBAL(VK_LOADG)
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "XsiVulkanViewport";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    const char* validate = std::getenv("XSIVK_VALIDATE");
    if (validate && validate[0] && validate[0] != '0') g_validation.asked = true;
    const char* layer = "VK_LAYER_KHRONOS_validation";
    std::vector<const char*> instanceExtensions;
    VkDebugUtilsMessengerCreateInfoEXT messenger{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    const VkValidationFeatureEnableEXT syncValidation = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT checks{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    if (g_validation.asked) {
        auto layers = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(vkGetInstanceProcAddr_(nullptr, "vkEnumerateInstanceLayerProperties"));
        auto extensions = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(vkGetInstanceProcAddr_(nullptr, "vkEnumerateInstanceExtensionProperties"));
        uint32_t n = 0;
        std::vector<VkLayerProperties> found;
        if (layers && layers(&n, nullptr) == VK_SUCCESS) { found.resize(n); if (layers(&n, found.data()) != VK_SUCCESS) found.clear(); found.resize(n); }
        bool there = false;
        for (const VkLayerProperties& l : found) there = there || !std::strcmp(l.layerName, layer);
        std::vector<VkExtensionProperties> offered;
        n = 0;
        if (there && extensions && extensions(layer, &n, nullptr) == VK_SUCCESS) { offered.resize(n); if (extensions(layer, &n, offered.data()) != VK_SUCCESS) offered.clear(); offered.resize(n); }
        auto offers = [&](const char* name) { for (const VkExtensionProperties& e : offered) if (!std::strcmp(e.extensionName, name)) return true; return false; };
        if (!there) g_validation.note = "validation asked for, but VK_LAYER_KHRONOS_validation is not installed (it comes with the Vulkan SDK)";
        else if (!offers(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) g_validation.note = "validation asked for, but the layer has no VK_EXT_debug_utils";
        else {
            g_validation.on = true;
            ici.enabledLayerCount = 1; ici.ppEnabledLayerNames = &layer;
            instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            messenger.pfnUserCallback = OnValidation;
            ici.pNext = &messenger;   // also hears instance creation and destruction
            g_validation.note = "validation on (VK_LAYER_KHRONOS_validation)";
            if (offers(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME)) {
                instanceExtensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
                checks.enabledValidationFeatureCount = 1; checks.pEnabledValidationFeatures = &syncValidation;
                messenger.pNext = &checks;
                g_validation.note = "validation on (VK_LAYER_KHRONOS_validation, with synchronization validation)";
            }
            ici.enabledExtensionCount = uint32_t(instanceExtensions.size()); ici.ppEnabledExtensionNames = instanceExtensions.data();
        }
        Trace(g_validation.note);
    }
    if (vkCreateInstance(&ici, nullptr, &S.instance) != VK_SUCCESS) {
        app.apiVersion = VK_API_VERSION_1_1;
        VKCHECK(vkCreateInstance(&ici, nullptr, &S.instance));
    }
#define VK_LOADI(n) n = reinterpret_cast<PFN_##n>(vkGetInstanceProcAddr_(S.instance, #n)); if (!n) { err = std::string(#n) + " is missing"; return false; }
    VK_INSTANCE(VK_LOADI)
    if (g_validation.on) {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr_(S.instance, "vkCreateDebugUtilsMessengerEXT"));
        g_validation.destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr_(S.instance, "vkDestroyDebugUtilsMessengerEXT"));
        messenger.pNext = nullptr;
        if (!create || create(S.instance, &messenger, nullptr, &g_validation.messenger) != VK_SUCCESS) g_validation.messenger = VK_NULL_HANDLE;
    }

    uint32_t count = 0;
    VKCHECK(vkEnumeratePhysicalDevices(S.instance, &count, nullptr));
    std::vector<VkPhysicalDevice> devices(count);
    VKCHECK(vkEnumeratePhysicalDevices(S.instance, &count, devices.data()));
    for (VkPhysicalDevice d : devices) {   // only the GPU that owns the GL context can share memory with it
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
        vkGetPhysicalDeviceProperties2(d, &p);
        if (std::memcmp(id.deviceUUID, glUuid, 16) == 0) { S.physical = d; S.deviceName = p.properties.deviceName; break; }
    }
    if (!S.physical) { err = "no Vulkan device matches the UUID of the OpenGL context"; return false; }
    {
        VkPhysicalDeviceProperties limits{};
        vkGetPhysicalDeviceProperties(S.physical, &limits);
        if (limits.limits.maxColorAttachments < 7) { err = "the GPU cannot write seven images in one pass"; return false; }
    }

    vkGetPhysicalDeviceQueueFamilyProperties(S.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(S.physical, &count, families.data());
    S.family = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { S.family = i; break; }
    if (S.family == UINT32_MAX) { err = "no graphics queue"; return false; }
    S.timestampBits = families[S.family].timestampValidBits;
    {
        VkPhysicalDeviceProperties limits{};
        vkGetPhysicalDeviceProperties(S.physical, &limits);
        S.timestampPeriod = limits.limits.timestampPeriod;
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = S.family; qci.queueCount = 1; qci.pQueuePriorities = &priority;
    std::vector<const char*> exts = {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;

    // ray queries, when the GPU and driver have them (without them everything else works as before)
    vkGetPhysicalDeviceFeatures2_ = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(vkGetInstanceProcAddr_(S.instance, "vkGetPhysicalDeviceFeatures2"));
    vkEnumerateDeviceExtensionProperties_ = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(vkGetInstanceProcAddr_(S.instance, "vkEnumerateDeviceExtensionProperties"));
    VkPhysicalDeviceRayQueryFeaturesKHR query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR structures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &query};
    VkPhysicalDeviceVulkan12Features core{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &structures};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &core};
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(S.physical, &properties);
    if (app.apiVersion >= VK_API_VERSION_1_2 && properties.apiVersion >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceFeatures2_ && vkEnumerateDeviceExtensionProperties_) {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> have(n);
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, have.data());
        const char* wanted[3] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
        int present = 0;
        for (const char* w : wanted) for (const auto& e : have) if (!std::strcmp(e.extensionName, w)) { ++present; break; }
        vkGetPhysicalDeviceFeatures2_(S.physical, &features);
        if (present == 3 && query.rayQuery && structures.accelerationStructure && core.bufferDeviceAddress && core.scalarBlockLayout && core.shaderSampledImageArrayNonUniformIndexing &&
            properties.limits.maxPerStageDescriptorSamplers >= kRayTextures + 32 && properties.limits.maxBoundDescriptorSets >= 3) {
            S.rays = true;
            exts.insert(exts.end(), wanted, wanted + 3);
            VkPhysicalDeviceAccelerationStructurePropertiesKHR most{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &most};
            vkGetPhysicalDeviceProperties2(S.physical, &p2);
            S.traceLimit = uint32_t((std::min)(most.maxInstanceCount ? most.maxInstanceCount : uint64_t(1) << 24, uint64_t(1) << 24));   // (instanced items can bring a great many)
        }
    }
    // host copy mode: the card can write into memory the processor side hands it (AMD's pinned memory then reads that very memory)
    bool hostPointer = false;
    if (UseHostCopy() && vkEnumerateDeviceExtensionProperties_) {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> have(n);
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, have.data());
        for (const auto& e : have) if (!std::strcmp(e.extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) hostPointer = true;
        if (hostPointer) {
            exts.push_back(VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
            VkPhysicalDeviceExternalMemoryHostPropertiesEXT hostProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &hostProps};
            vkGetPhysicalDeviceProperties2(S.physical, &p2);
            g_hostAlign = hostProps.minImportedHostPointerAlignment;
        }
    }
    bool checkpoints = false;
    if (vkEnumerateDeviceExtensionProperties_) {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> have(n);
        vkEnumerateDeviceExtensionProperties_(S.physical, nullptr, &n, have.data());
        for (const auto& e : have) if (!std::strcmp(e.extensionName, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME)) checkpoints = true;
        if (checkpoints) exts.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    }
    // only what is used is switched on
    VkPhysicalDeviceRayQueryFeaturesKHR useQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    useQuery.rayQuery = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR useStructures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &useQuery};
    useStructures.accelerationStructure = VK_TRUE;
    VkPhysicalDeviceVulkan12Features useCore{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &useStructures};
    useCore.bufferDeviceAddress = VK_TRUE; useCore.scalarBlockLayout = VK_TRUE; useCore.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    if (S.rays) dci.pNext = &useCore;
    dci.enabledExtensionCount = uint32_t(exts.size()); dci.ppEnabledExtensionNames = exts.data();
    VKCHECK(vkCreateDevice(S.physical, &dci, nullptr, &S.device));
#define VK_LOADD(n) n = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr(S.device, #n)); if (!n) { err = std::string(#n) + " is missing"; return false; }
    VK_DEVICE(VK_LOADD)
    if (S.rays) { VK_RAY(VK_LOADD) }
    vkGetDeviceQueue(S.device, S.family, 0, &S.queue);
    if (hostPointer) vkGetMemoryHostPointerPropertiesEXT_ = reinterpret_cast<PFN_vkGetMemoryHostPointerPropertiesEXT>(vkGetDeviceProcAddr(S.device, "vkGetMemoryHostPointerPropertiesEXT"));
    if (!vkGetMemoryHostPointerPropertiesEXT_) g_hostAlign = 0;
    if (checkpoints) {
        vkCmdSetCheckpointNV_ = reinterpret_cast<PFN_vkCmdSetCheckpointNV>(vkGetDeviceProcAddr(S.device, "vkCmdSetCheckpointNV"));
        vkGetQueueCheckpointDataNV_ = reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>(vkGetDeviceProcAddr(S.device, "vkGetQueueCheckpointDataNV"));
    }

    // the passes: shadow maps and a depth prepass; ambient occlusion and its blur; the meshes; the finishing pass
    const VkImageLayout readable = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthRead = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    if (!MakePass({}, {kDepthFormat, VK_IMAGE_LAYOUT_UNDEFINED, depthRead, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, S.depthPass, err)) return false;
    if (!MakePass({{VK_FORMAT_R8G8B8A8_UNORM, readable}}, {}, S.occlusionPass, err)) return false;
    if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}}, {}, S.bouncePass, err) || !MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}}, {}, S.scatterPass, err)) return false;
    std::vector<ColourAttachment> shaded = {{VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {VK_FORMAT_R32_SFLOAT, readable}};
    const DepthAttachment kept{kDepthFormat, depthRead, depthRead, depthRead};
    if (!MakePass(shaded, kept, S.meshPass, err)) return false;
    shaded.insert(shaded.end(), {{VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {VK_FORMAT_R8G8B8A8_UNORM, readable}});
    if (!MakePass(shaded, kept, S.meshScatterPass, err)) return false;
    if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}}, kept, S.layerPass, err)) return false;
    if (!MakePass({{kFormats[0], VK_IMAGE_LAYOUT_GENERAL}, {kFormats[1], VK_IMAGE_LAYOUT_GENERAL}}, {}, S.pass, err)) return false;
    if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}}, {kDepthFormat, VK_IMAGE_LAYOUT_UNDEFINED, depthRead, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, S.velocityPass, err)) return false;

    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkDescriptorSetLayoutBinding slots[kMaps];
    for (uint32_t i = 0; i < kMaps; ++i) slots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sl.bindingCount = kMaps; sl.pBindings = slots;
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.setLayout));
    VkDescriptorSetLayoutBinding sceneSlots[kPostSlots + 4];
    sceneSlots[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    for (uint32_t i = 1; i < 6; ++i) sceneSlots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sceneSlots[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sceneSlots[7] = {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sceneSlots[8] = {8, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sceneSlots[9] = {9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sceneSlots[10] = {10, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // volumes
    sceneSlots[11] = {11, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // their density grids
    sceneSlots[12] = {12, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // many lights
    sceneSlots[13] = {13, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // their tiles' lists
    sceneSlots[14] = {14, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // point lights' shadow maps
    sceneSlots[15] = {15, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // the nearest see-through surfaces' depth
    sceneSlots[16] = {16, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};   // IES profiles of the lights
    sl.bindingCount = 17; sl.pBindings = sceneSlots;   // block, environment, panorama, occlusion, shadow maps, bounce light, item values, far side, reflections, FX programs
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.lightLayout));
    for (uint32_t i = 0; i < 6; ++i) sceneSlots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    for (uint32_t i = 6; i < kPostSlots; ++i) sceneSlots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    sl.bindingCount = kPostSlots;   // depth, raw occlusion, lit, reflect, normals, host depth; seven of the see-through surfaces
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.postLayout));
    const VkDescriptorSetLayoutBinding placeSlot{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
    sl.bindingCount = 1; sl.pBindings = &placeSlot;   // the places of instanced items (place.glsl)
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.placeLayout));
    // (+ 32 sets and their samplers: the bounce light denoiser's four of each of up to 8 targets)
    std::vector<VkDescriptorPoolSize> poolSizes = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaterialSets * kMaps + 3200 + 16 * kRayTextures + 32 * kFxInputs}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16}};
    poolSizes.push_back({VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 96 + 8});   // (+ 8: the places of instanced items, one set for each target)
    if (S.rays) poolSizes.push_back({VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 16});
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; dp.maxSets = kMaterialSets + 384 + 32 + 8; dp.poolSizeCount = uint32_t(poolSizes.size()); dp.pPoolSizes = poolSizes.data();
    VKCHECK(vkCreateDescriptorPool(S.device, &dp, nullptr, &S.descriptors));
    if (S.rays) {
        const VkDescriptorSetLayoutBinding raySlots[3] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                          {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                          {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kRayTextures, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
        sl.bindingCount = 3; sl.pBindings = raySlots;
        VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.rayLayout));
    }
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; sci.maxLod = VK_LOD_CLAMP_NONE;
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.sampler));
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;   // the panorama wraps around but not over its poles
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.environmentSampler));
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sci.maxLod = 0.0f;
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.pointSampler));
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;   // compares, then filters: each tap is already a 2x2 average
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    sci.compareEnable = VK_TRUE; sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.shadowSampler));
    sci.compareEnable = VK_FALSE; sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.linearClamp));
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    const VkDescriptorSetLayout setLayouts[3] = {S.setLayout, S.lightLayout, S.placeLayout};   // a material's maps; the view's lights; its instances' places
    pl.setLayoutCount = 3; pl.pSetLayouts = setLayouts;
    pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &range;
    VKCHECK(vkCreatePipelineLayout(S.device, &pl, nullptr, &S.layout));
    pl.setLayoutCount = 2;
    const VkDescriptorSetLayout postSets[2] = {S.postLayout, S.lightLayout};
    pl.pSetLayouts = postSets; pl.pushConstantRangeCount = 0;
    VKCHECK(vkCreatePipelineLayout(S.device, &pl, nullptr, &S.postPipelineLayout));
    if (S.rays) {
        const VkDescriptorSetLayout rayed[3] = {S.postLayout, S.lightLayout, S.rayLayout};
        pl.setLayoutCount = 3; pl.pSetLayouts = rayed;
        VKCHECK(vkCreatePipelineLayout(S.device, &pl, nullptr, &S.rayPipelineLayout));
        // (as S.layout for the first two, push constants too; an instanced item's places at set 3, as the ray set takes set 2)
        const VkDescriptorSetLayout shaded[4] = {S.setLayout, S.lightLayout, S.rayLayout, S.placeLayout};
        pl.setLayoutCount = 4; pl.pSetLayouts = shaded; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &range;
        VKCHECK(vkCreatePipelineLayout(S.device, &pl, nullptr, &S.meshRayLayout));
        pl.setLayoutCount = 3;
    }

    //                    vertex shader        fragment shader      layout                 pass             vertices colours depth bias
    const PipelineSpec specs[11] = {
        {Code(k_mesh_vert),       {},                  S.layout,             S.depthPass,     true,  0, DepthFarthest, false, &S.backPipeline},
        {Code(k_mesh_vert),       Code(k_mesh_frag),   S.layout,             S.meshScatterPass, true,  7, DepthTest,  false, &S.meshScatterPipeline},
        {Code(k_fullscreen_vert), Code(k_sss_frag),    S.postPipelineLayout, S.scatterPass,   false, 1, DepthNone,  false, &S.scatterPipeline},
        {Code(k_mesh_vert),       Code(k_mesh_frag),   S.layout,             S.meshPass,      true,  4, DepthTest,  false, &S.pipeline},
        {Code(k_mesh_vert),       {},                  S.layout,             S.depthPass,     true,  0, DepthWrite, false, &S.depthPipeline},
        {Code(k_mesh_vert),       {},                  S.layout,             S.depthPass,     true,  0, DepthWrite, true,  &S.shadowPipeline},
        {Code(k_mesh_vert),       Code(k_depth_mask_frag), S.layout,         S.depthPass,     true,  0, DepthWrite, false, &S.depthMaskPipeline},
        {Code(k_mesh_vert),       Code(k_depth_mask_frag), S.layout,         S.depthPass,     true,  0, DepthWrite, true,  &S.shadowMaskPipeline},
        {Code(k_fullscreen_vert), Code(k_ssao_frag),   S.postPipelineLayout, S.occlusionPass, false, 1, DepthNone,  false, &S.occlusionPipeline},
        {Code(k_fullscreen_vert), Code(k_aoblur_frag), S.postPipelineLayout, S.occlusionPass, false, 1, DepthNone,  false, &S.blurPipeline},
        {Code(k_fullscreen_vert), Code(k_final_frag),  S.postPipelineLayout, S.pass,          false, 2, DepthNone,  false, &S.finalPipeline}};
    for (const PipelineSpec& spec : specs) if (!BuildPipeline(spec, err)) return false;
    const ShaderCode layered[2] = {Code(k_mesh_layer_back_frag), Code(k_mesh_layer_front_frag)};
    for (int side = 0; side < 2; ++side)
        if (!BuildPipeline({Code(k_mesh_vert), layered[side], S.layout, S.layerPass, true, 1, DepthTest, false, &S.layerPipeline[side], false, nullptr, true}, err)) return false;
    if (!BuildPipeline({Code(k_velocity_vert), Code(k_velocity_frag), S.layout, S.velocityPass, true, 1, DepthWrite, false, &S.velocityPipeline, true}, err)) return false;
    if (S.rays) {
        const PipelineSpec traced[10] = {
            {Code(k_mesh_vert),       Code(k_mesh_rt_frag),  S.meshRayLayout,      S.meshPass,      true, 4, DepthTest, false, &S.rayShadowPipeline},
            {Code(k_mesh_vert),       Code(k_mesh_rt_frag),  S.meshRayLayout,      S.meshScatterPass, true, 7, DepthTest, false, &S.rayShadowScatterPipeline},
            {Code(k_fullscreen_vert), Code(k_rtgi_frag),     S.rayPipelineLayout,  S.bouncePass, false, 1, DepthNone, false, &S.bouncePipeline},
            {Code(k_fullscreen_vert), Code(k_giblur1_frag),  S.postPipelineLayout, S.bouncePass, false, 1, DepthNone, false, &S.blurPipeline1},
            {Code(k_fullscreen_vert), Code(k_giblur2_frag),  S.postPipelineLayout, S.bouncePass, false, 1, DepthNone, false, &S.blurPipeline2},
            {Code(k_fullscreen_vert), Code(k_final_rt_frag), S.rayPipelineLayout,  S.pass,       false, 2, DepthNone, false, &S.tracedFinalPipeline},
            {Code(k_fullscreen_vert), Code(k_reflect_frag),  S.rayPipelineLayout,  S.scatterPass, false, 1, DepthNone, false, &S.reflectPipeline},
            {Code(k_fullscreen_vert), Code(k_refblur1_frag), S.postPipelineLayout, S.scatterPass, false, 1, DepthNone, false, &S.smoothPipeline[0]},
            {Code(k_fullscreen_vert), Code(k_refblur2_frag), S.postPipelineLayout, S.scatterPass, false, 1, DepthNone, false, &S.smoothPipeline[1]},
            {Code(k_fullscreen_vert), Code(k_refblur4_frag), S.postPipelineLayout, S.scatterPass, false, 1, DepthNone, false, &S.smoothPipeline[2]}};
        for (const PipelineSpec& spec : traced) if (!BuildPipeline(spec, err)) return false;
        const ShaderCode layeredRays[2] = {Code(k_mesh_layer_back_rt_frag), Code(k_mesh_layer_front_rt_frag)};
        for (int side = 0; side < 2; ++side)
            if (!BuildPipeline({Code(k_mesh_vert), layeredRays[side], S.meshRayLayout, S.layerPass, true, 1, DepthTest, false, &S.rayLayerPipeline[side], false, nullptr, true}, err)) return false;
    }

    // post effects: the last scene pass can write linear light instead; then the effect passes end in the shared picture
    if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}, {kFormats[1], VK_IMAGE_LAYOUT_GENERAL}}, {}, S.hdrPass, err) || !MakePass({{kFormats[0], readable}}, {}, S.ldrPass, err) ||
        !MakePass({{kFormats[0], VK_IMAGE_LAYOUT_GENERAL}}, {}, S.presentPass, err)) return false;
    {
        const VkDescriptorSetLayoutBinding inputs{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFxInputs, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = 1; li.pBindings = &inputs;
        VKCHECK(vkCreateDescriptorSetLayout(S.device, &li, nullptr, &S.fxLayout));
        const VkDescriptorSetLayout sets[2] = {S.fxLayout, S.lightLayout};
        const VkPushConstantRange values{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FxValues)};
        VkPipelineLayoutCreateInfo fl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        fl.setLayoutCount = 2; fl.pSetLayouts = sets; fl.pushConstantRangeCount = 1; fl.pPushConstantRanges = &values;
        VKCHECK(vkCreatePipelineLayout(S.device, &fl, nullptr, &S.fxPipelineLayout));
        const PipelineSpec effects[12] = {
            {Code(k_fullscreen_vert), Code(k_final_frag),        S.postPipelineLayout, S.hdrPass,     false, 2, DepthNone, false, &S.finalHdrPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_half_frag),      S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.halfPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_bright_frag),    S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.brightPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_blur_frag),      S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.acrossPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_bloom_frag),     S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.glowPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_composite_frag), S.fxPipelineLayout,   S.ldrPass,     false, 1, DepthNone, false, &S.compositePipeline},
            {Code(k_fullscreen_vert), Code(k_fx_present_frag),   S.fxPipelineLayout,   S.presentPass, false, 1, DepthNone, false, &S.presentPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_pixel_frag),     S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.fxPixelPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_filter_frag),    S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.fxFilterPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_dof_frag),       S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.fxDofPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_geometry_frag),  S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.fxGeometryPipeline},
            {Code(k_fullscreen_vert), Code(k_fx_display_frag),   S.fxPipelineLayout,   S.scatterPass, false, 1, DepthNone, false, &S.fxDisplayPipeline}};
        for (const PipelineSpec& spec : effects) if (!BuildPipeline(spec, err)) return false;
        if (S.rays && !BuildPipeline({Code(k_fullscreen_vert), Code(k_final_rt_frag), S.rayPipelineLayout, S.hdrPass, false, 2, DepthNone, false, &S.tracedFinalHdrPipeline}, err)) return false;
        const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, read}, {VK_FORMAT_R16G16B16A16_SFLOAT, read}}, {}, S.accumulatePass, err) ||
            !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_accumulate_frag), S.fxPipelineLayout, S.accumulatePass, false, 2, DepthNone, false, &S.accumulatePipeline}, err) ||
            !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_resolve_frag), S.fxPipelineLayout, S.scatterPass, false, 1, DepthNone, false, &S.resolvePipeline}, err) ||
            !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_motion_frag), S.fxPipelineLayout, S.scatterPass, false, 1, DepthNone, false, &S.motionPipeline}, err)) return false;
        // temporal anti-aliasing: the two layers of a view's average and the depth beside them; the host's depth without the shift
        if (!MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, read}, {VK_FORMAT_R16G16B16A16_SFLOAT, read}, {VK_FORMAT_R32_SFLOAT, read}}, {}, S.blendPass, err) ||
            !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_temporal_frag), S.fxPipelineLayout, S.blendPass, false, 3, DepthNone, false, &S.blendPipeline}, err) ||
            !MakePass({{kFormats[1], VK_IMAGE_LAYOUT_GENERAL}}, {kDepthFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, S.unshiftedPass, err) ||
            !BuildPipeline({Code(k_mesh_vert), Code(k_host_depth_frag), S.layout, S.unshiftedPass, true, 1, DepthWrite, false, &S.unshiftedPipeline}, err) ||
            !BuildPipeline({Code(k_mesh_vert), Code(k_host_depth_mask_frag), S.layout, S.unshiftedPass, true, 1, DepthWrite, false, &S.unshiftedMaskPipeline}, err)) return false;
        // the bounce light's denoiser: over time (the light kept, its moments, the surfaces), then across the picture (light, variance)
        const VkFormat light = VK_FORMAT_R16G16B16A16_SFLOAT;
        if (S.rays && (!MakePass({{light, read}, {light, read}, {light, read}}, {}, S.denoiseTimePass, err) || !MakePass({{light, read}, {light, read}}, {}, S.denoiseSpacePass, err) ||
                       !BuildPipeline({Code(k_fullscreen_vert), Code(k_denoise_time_frag), S.fxPipelineLayout, S.denoiseTimePass, false, 3, DepthNone, false, &S.denoiseTimePipeline}, err) ||
                       !BuildPipeline({Code(k_fullscreen_vert), Code(k_denoise_space_frag), S.fxPipelineLayout, S.denoiseSpacePass, false, 2, DepthNone, false, &S.denoiseSpacePipeline}, err))) return false;
    }
    S.handoff[kHandoff8] = {S.pass, S.ldrPass, S.presentPass, S.finalPipeline, S.tracedFinalPipeline, S.compositePipeline, S.presentPipeline};

    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = S.family;
    VKCHECK(vkCreateCommandPool(S.device, &cp, nullptr, &S.pool));
    const uint8_t white[4] = {255, 255, 255, 255};
    if (!UploadTexture(0, white, 1, 1, err) || !BuildShadowMaps(err)) return false;
    const float dark[3] = {0, 0, 0};
    const EnvironmentImage none{1, 1, dark};
    return BuildEnvironment(S.black, &none, 1, err);
}

void ForgetMaterials() {
    for (auto& m : S.materials) vkFreeDescriptorSets(S.device, S.descriptors, 1, &m.second);
    S.materials.clear();
}

void DestroyTexture(Texture& t) {
    if (t.view) vkDestroyImageView(S.device, t.view, nullptr);
    if (t.image) vkDestroyImage(S.device, t.image, nullptr);
    if (t.memory) vkFreeMemory(S.device, t.memory, nullptr);
    t = Texture{};
}

void DestroyBuffer(Buffer& b);
struct Mesh;
VkBuffer VertexColours(const Mesh& m);
void DestroyImage(Shared& s);
struct Structure;
void DestroyStructure(Structure& a);
bool Fill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err);

void DestroyHistory(History& h) {
    for (int k = 0; k < 2; ++k) {
        for (VkFramebuffer f : {h.fb[k], h.blendFb[k]}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
        for (VkDescriptorSet* set : {&h.add[k], &h.resolve[k], &h.blend[k]}) if (*set) vkFreeDescriptorSets(S.device, S.descriptors, 1, set);
        for (Shared& s : h.image[k]) DestroyImage(s);
        DestroyImage(h.depth[k]);
        if (h.fbKept[k]) vkDestroyFramebuffer(S.device, h.fbKept[k], nullptr);
        for (Shared& s : h.kept[k]) DestroyImage(s);
    }
    h = History{};
}

void FxDestroy(Target& t);

// GL names belong to the context that made them. A target let go while another context is current (an evicted size, another pane) hands
// its OpenGL objects here; they are deleted the next time their own context is current (ReleaseGlLeftovers, from InteropRender), instead
// of staying for the rest of the session. (A context that is never current again keeps them, as before.)
struct GlLeftovers {
    HGLRC context{};
    std::vector<GLuint> buffers, textures, memoryObjects, semaphores;
    std::vector<GLsync> fences;
    std::vector<void*> memory;   // pinned memory (VirtualAlloc) that OpenGL's buffers above still point at
};
std::vector<GlLeftovers> g_glLeftovers;

GlLeftovers& GlLeftoversFor(HGLRC context) {
    for (GlLeftovers& l : g_glLeftovers) if (l.context == context) return l;
    g_glLeftovers.push_back({});
    g_glLeftovers.back().context = context;
    return g_glLeftovers.back();
}

void ReleaseGlLeftovers() {
    const HGLRC current = wglGetCurrentContext();
    for (size_t k = 0; k < g_glLeftovers.size(); ++k) {
        GlLeftovers& l = g_glLeftovers[k];
        if (!current || l.context != current) continue;
        for (GLsync s : l.fences) if (glDeleteSync) glDeleteSync(s);
        for (GLuint b : l.buffers) if (glDeleteBuffers) glDeleteBuffers(1, &b);
        for (GLuint x : l.textures) glDeleteTextures(1, &x);
        for (GLuint m : l.memoryObjects) glDeleteMemoryObjectsEXT(1, &m);
        for (GLuint s : l.semaphores) glDeleteSemaphoresEXT(1, &s);
        if (!l.memory.empty()) {
            glFinish();   // OpenGL is done with the pinned pages before they go back
            for (void* p : l.memory) VirtualFree(p, 0, MEM_RELEASE);
        }
        Trace("released OpenGL objects left by an evicted target (" + std::to_string(l.buffers.size() + l.textures.size()) + " buffers and textures)");
        g_glLeftovers.erase(g_glLeftovers.begin() + ptrdiff_t(k));
        --k;
    }
}

void ReleasePinned(Target& t);
void DestroyTarget(Target& t) {
    vkDeviceWaitIdle(S.device);
    FxDestroy(t);
    for (auto& h : t.histories) DestroyHistory(h.second);
    t.histories.clear();
    if (t.fbResolve) vkDestroyFramebuffer(S.device, t.fbResolve, nullptr);
    if (wglGetCurrentContext() == t.context) {   // GL names belong to their context; in any other one they wait for it (GlLeftovers)
        glFinish();
        for (Shared& s : t.img) { if (s.glTexture) glDeleteTextures(1, &s.glTexture); if (s.glMemory) glDeleteMemoryObjectsEXT(1, &s.glMemory); }
        if (t.glVkDone) glDeleteSemaphoresEXT(1, &t.glVkDone);
        if (t.glGlDone) glDeleteSemaphoresEXT(1, &t.glGlDone);
    } else if (t.context) {
        GlLeftovers& later = GlLeftoversFor(t.context);
        for (Shared& s : t.img) { if (s.glTexture) later.textures.push_back(s.glTexture); if (s.glMemory) later.memoryObjects.push_back(s.glMemory); }
        for (GLuint s : {t.glVkDone, t.glGlDone}) if (s) later.semaphores.push_back(s);
    }
    for (VkFramebuffer f : {t.framebuffer, t.fbDepth, t.fbOcclusion, t.fbBlur, t.fbMesh}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
    for (Shared* s : {&t.depth, &t.occlusion, &t.blurred, &t.lit, &t.reflect, &t.normals, &t.hostDepth}) DestroyImage(*s);
    if (t.postSet) vkFreeDescriptorSets(S.device, S.descriptors, 1, &t.postSet);
    for (VkFramebuffer f : {t.fbScatter, t.fbMeshScatter, t.fbBack, t.fbGlassDepth, t.fbGlass, t.fbLayers}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
    for (Shared* s : {&t.scatterLight, &t.scatterRadius, &t.scatterColour, &t.scattered, &t.backDepth}) DestroyImage(*s);
    for (Shared* s : {&t.glassDepth, &t.glassLit, &t.glassReflect, &t.glassNormals, &t.glassHostDepth, &t.glassLight, &t.glassRadius, &t.glassTint, &t.layers}) DestroyImage(*s);
    DestroyBuffer(t.extras);
    for (VkFramebuffer f : {t.fbVelocity, t.fbMotionPic, t.fbVelocityH, t.fbVelocityMax}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
    for (Shared* s : {&t.velocity, &t.velocityDepth, &t.motionPic, &t.velocityH, &t.velocityMax}) DestroyImage(*s);
    for (VkDescriptorSet* set : {&t.motionSet, &t.motionBackSet, &t.dilateSetH, &t.dilateSetV}) if (*set) vkFreeDescriptorSets(S.device, S.descriptors, 1, set);
    if (t.fbUnshifted) vkDestroyFramebuffer(S.device, t.fbUnshifted, nullptr);
    DestroyImage(t.unshiftedDepth);
    for (VkFramebuffer f : {t.fbHdr, t.fbHalf, t.fbLdr, t.fbPresent, t.fbBright, t.fbGlow}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
    for (int i = 0; i < 5; ++i) {
        for (VkFramebuffer f : {t.fbAcross[i], t.fbDown[i]}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
        DestroyImage(t.blurAcross[i]); DestroyImage(t.blurDown[i]);
        for (VkDescriptorSet* set : {&t.acrossSet[i], &t.downSet[i]}) if (*set) vkFreeDescriptorSets(S.device, S.descriptors, 1, set);
    }
    for (Shared* s : {&t.hdr, &t.half_, &t.ldr, &t.bright, &t.glow}) DestroyImage(*s);
    for (VkDescriptorSet* set : {&t.halfSet, &t.brightSet, &t.glowSet, &t.compositeSet, &t.presentSet}) if (*set) vkFreeDescriptorSets(S.device, S.descriptors, 1, set);
    for (VkDescriptorSet* set : {&t.blurSet[0], &t.blurSet[1], &t.raySet, &t.scatterSet, &t.scatteredSet}) if (*set) vkFreeDescriptorSets(S.device, S.descriptors, 1, set);
    for (VkFramebuffer f : {t.fbBounce, t.fbBounceTemp}) if (f) vkDestroyFramebuffer(S.device, f, nullptr);
    DestroyImage(t.bounce); DestroyImage(t.bounceTemp);
    for (int i = 0; i < 2; ++i) { if (t.fbSpread[i]) vkDestroyFramebuffer(S.device, t.fbSpread[i], nullptr); DestroyImage(t.spread[i]); }
    for (VkDescriptorSet& set : t.denoiseSet) if (set) vkFreeDescriptorSets(S.device, S.descriptors, 1, &set);
    for (int i = 0; i < 2; ++i) {
        if (t.mirroredSet[i]) vkFreeDescriptorSets(S.device, S.descriptors, 1, &t.mirroredSet[i]);
        if (t.fbMirrored[i]) vkDestroyFramebuffer(S.device, t.fbMirrored[i], nullptr);
        DestroyImage(t.mirrored[i]);
    }
    if (S.rays) { DestroyStructure(t.scene); DestroyBuffer(t.instances); DestroyBuffer(t.surfaces); }
    if (t.placeSet) vkFreeDescriptorSets(S.device, S.descriptors, 1, &t.placeSet);
    DestroyBuffer(t.places);
    if (t.pinned || t.pinMemory[0][0]) ReleasePinned(t);
    for (auto& set : t.readback) for (Buffer& b : set) DestroyBuffer(b);
    for (Shared& s : t.img) { if (s.view) vkDestroyImageView(S.device, s.view, nullptr); if (s.image) vkDestroyImage(S.device, s.image, nullptr); if (s.memory) vkFreeMemory(S.device, s.memory, nullptr); }
    if (t.lightSet) vkFreeDescriptorSets(S.device, S.descriptors, 1, &t.lightSet);
    DestroyBuffer(t.lightBuffer);
    DestroyBuffer(t.manyLights); DestroyBuffer(t.lightTiles);
    DestroyBuffer(t.fxProgram);
    DestroyBuffer(t.volumeHeader);
    if (t.cmd) vkFreeCommandBuffers(S.device, S.pool, 1, &t.cmd);
    if (t.queries) vkDestroyQueryPool(S.device, t.queries, nullptr);
    if (t.fence) vkDestroyFence(S.device, t.fence, nullptr);
    if (t.vkDone) vkDestroySemaphore(S.device, t.vkDone, nullptr);
    if (t.glDone) vkDestroySemaphore(S.device, t.glDone, nullptr);
}

uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(S.physical, &mp);
    for (uint32_t k = 0; k < mp.memoryTypeCount; ++k) if ((bits & (1u << k)) && (mp.memoryTypes[k].propertyFlags & want) == want) return k;
    return UINT32_MAX;
}

// An image the passes keep to themselves.
bool MakeImage(Shared& s, uint32_t w, uint32_t h, uint32_t layers, VkFormat format, std::string& err) {
    const bool depth = format == kDepthFormat;
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = format; ic.extent = {w, h, 1}; ic.mipLevels = 1; ic.arrayLayers = layers;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VKCHECK(vkCreateImage(S.device, &ic, nullptr, &s.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(S.device, s.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &s.memory));
    VKCHECK(vkBindImageMemory(S.device, s.image, s.memory, 0));
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = s.image; vc.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vc.format = format;
    vc.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, layers};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &s.view));
    if (!S.recording) S.unwritten.push_back({s.image, depth, layers});
    return true;
}

// The image was written before anything reads it (or is going away): it needs no clearing.
void Written(VkImage image) {
    for (size_t i = 0; i < S.unwritten.size(); ++i)
        if (S.unwritten[i].image == image) { S.unwritten.erase(S.unwritten.begin() + i); return; }
}

// Clears the new images (colour 0, depth 1) and leaves them readable; returns the images it recorded, to be let go once the commands are submitted.
std::vector<VkImage> ClearNewImages(VkCommandBuffer c) {
    std::vector<VkImage> done;
    if (S.unwritten.empty()) return done;
    std::vector<VkImageMemoryBarrier> toClear, toRead;
    for (const State::Unwritten& u : S.unwritten) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = u.image;
        b.subresourceRange = {VkImageAspectFlags(u.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, u.layers};
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toClear.push_back(b);
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.newLayout = u.depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        toRead.push_back(b);
        done.push_back(u.image);
    }
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, uint32_t(toClear.size()), toClear.data());
    const VkClearColorValue black{};
    VkClearDepthStencilValue far_{};
    far_.depth = 1.0f;
    for (const VkImageMemoryBarrier& b : toClear) {
        if (b.subresourceRange.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT) vkCmdClearDepthStencilImage(c, b.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far_, 1, &b.subresourceRange);
        else vkCmdClearColorImage(c, b.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &b.subresourceRange);
    }
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, uint32_t(toRead.size()), toRead.data());
    return done;
}

void DestroyImage(Shared& s) {
    if (s.image) Written(s.image);
    if (s.view) vkDestroyImageView(S.device, s.view, nullptr);
    if (s.image) vkDestroyImage(S.device, s.image, nullptr);
    if (s.memory) vkFreeMemory(S.device, s.memory, nullptr);
    s = Shared{};
}

bool MakeFramebuffer(VkRenderPass pass, const std::vector<VkImageView>& views, uint32_t w, uint32_t h, VkFramebuffer& out, std::string& err) {
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass; fb.attachmentCount = uint32_t(views.size()); fb.pAttachments = views.data(); fb.width = w; fb.height = h; fb.layers = 1;
    VKCHECK(vkCreateFramebuffer(S.device, &fb, nullptr, &out));
    return true;
}

// The shadow maps, shared by all views; every layer starts out empty so that it can always be read.
bool ClearShadowLayers(Shared& maps, int first, int count, int size, std::string& err) {
    if (!MakeImage(maps, uint32_t(size), uint32_t(size), uint32_t(count), kDepthFormat, err)) return false;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = S.pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer c{};
    VKCHECK(vkAllocateCommandBuffers(S.device, &ca, &c));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKCHECK(vkBeginCommandBuffer(c, &bi));
    VkClearValue clear{};
    clear.depthStencil.depth = 1.0f;
    for (int i = first; i < first + count; ++i) {
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image = maps.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = kDepthFormat; vc.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, uint32_t(i - first), 1};
        VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &S.shadowLayer[i]));
        if (!MakeFramebuffer(S.depthPass, {S.shadowLayer[i]}, uint32_t(size), uint32_t(size), S.shadowFramebuffer[i], err)) return false;
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = S.depthPass; rb.framebuffer = S.shadowFramebuffer[i]; rb.renderArea = {{0, 0}, {uint32_t(size), uint32_t(size)}}; rb.clearValueCount = 1; rb.pClearValues = &clear;
        vkCmdBeginRenderPass(c, &rb, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdEndRenderPass(c);
    }
    VKCHECK(vkEndCommandBuffer(c));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &c;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, VK_NULL_HANDLE));
    VKCHECK(vkQueueWaitIdle(S.queue));
    vkFreeCommandBuffers(S.device, S.pool, 1, &c);
    Written(maps.image);   // every layer was just cleared by its pass
    for (int i = first; i < first + count; ++i) S.shadowKey[i] = 0;   // (cleared: no frame's shadows are in them)
    return true;
}

bool BuildShadowMaps(std::string& err) {
    return ClearShadowLayers(S.shadowMaps, 0, kFlatLayers, kShadowSize, err) && ClearShadowLayers(S.pointShadowMaps, kFlatLayers, 2, 1, err);
}

void DestroyShadowLayers(Shared& maps, int first, int count) {
    for (int i = first; i < first + count; ++i) {
        if (S.shadowFramebuffer[i]) vkDestroyFramebuffer(S.device, S.shadowFramebuffer[i], nullptr);
        if (S.shadowLayer[i]) vkDestroyImageView(S.device, S.shadowLayer[i], nullptr);
        S.shadowFramebuffer[i] = {}; S.shadowLayer[i] = {};
        S.shadowKey[i] = 0;
    }
    DestroyImage(maps);
}

// The point lights' maps, made again when the number of point lights casting changes (the frames using them are waited for, and
// every view's set is pointed at the new ones). A frame with no point light casting keeps what is there.
bool FitPointShadows(int layers, std::string& err) {
    if (!layers || layers == S.pointLayers) return true;
    const int size = layers > 6 ? kShadowSize / 2 : kShadowSize;
    vkDeviceWaitIdle(S.device);
    DestroyShadowLayers(S.pointShadowMaps, kFlatLayers, (std::max)(S.pointLayers, 2));
    S.pointLayers = 0; S.pointSize = 1;
    const bool made = ClearShadowLayers(S.pointShadowMaps, kFlatLayers, layers, size, err);
    if (made) { S.pointLayers = layers; S.pointSize = size; }
    else {   // no room for them: two empty layers (one would not make an array view), so that the sets stay good
        DestroyShadowLayers(S.pointShadowMaps, kFlatLayers, layers);
        std::string again;
        if (!ClearShadowLayers(S.pointShadowMaps, kFlatLayers, 2, 1, again)) return false;
    }
    for (const auto& t : S.targets) if (t->lightSet) Sampled(t->lightSet, 14, S.shadowSampler, S.pointShadowMaps.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    return made;
}

void DropUploads(VkBuffer dst);
void DestroyBuffer(Buffer& b) {
    if (b.buffer && !S.uploads.empty()) DropUploads(b.buffer);
    if (b.place) S.geometryBytes[b.place - 1] -= b.capacity;
    if (b.buffer) vkDestroyBuffer(S.device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(S.device, b.memory, nullptr);   // unmaps it too
    b = Buffer{};
}

bool Refill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err);
// Vertex colours: a mesh without its own colours reads white from one shared buffer (grown by the calls that change meshes).
bool EnsureWhite(uint32_t vertices, std::string& err) {
    if (VkDeviceSize(vertices) * 4 <= S.white.capacity && S.white.buffer) return true;
    const uint32_t count = (std::max)(vertices, 4096u) * 2;
    std::vector<uint8_t> ones(size_t(count) * 4, 255);
    return Refill(S.white, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, ones.data(), ones.size(), err);
}
VkBuffer VertexColours(const Mesh& m) { return m.coloured && m.colourCount == m.vertexCount ? m.colours.buffer : S.white.buffer; }

// Lifetimes past the frames in flight. Each view target waits only for its own fence, and frames of other views may still read a mesh's
// buffers or trace through a structure, so what is let go waits in S.retired until no frame submitted before it was let go can still be
// running (a target records only after its previous frame is over, so at most its last submit is pending). Buffers Fill made go to
// S.spare once finished, for the next mesh edit to reuse: an edited mesh is written into another buffer while the frames before it read the
// old one (no vkQueueWaitIdle), and after the first edits that costs no allocation.
constexpr VkDeviceSize kSpareBytes = VkDeviceSize(256) << 20;   // what S.spare may hold; beyond it buffers are freed

void RetireStructure(Structure& a) {
    if (a.handle || a.storage.buffer || a.scratch.buffer) { State::Retired r; r.serial = S.submits; r.structure = a; S.retired.push_back(r); }
    a = Structure{};
}

void RetireBuffer(Buffer& b) {
    if (b.buffer && !S.uploads.empty()) DropUploads(b.buffer);   // (frames in flight read what it held; nothing reads it after them)
    if (b.buffer || b.memory) { State::Retired r; r.serial = S.submits; r.buffer = b; S.retired.push_back(r); }
    b = Buffer{};
}

void KeepSpare(Buffer& b) {
    if ((b.mapped || b.local) && b.usage && S.spareBytes + b.capacity <= kSpareBytes) { S.spareBytes += b.capacity; S.spare.push_back(b); b = Buffer{}; }
    else DestroyBuffer(b);
}

// What a mesh's vertex, index or colour buffer is made with: copied into (staging), read by ray tracing.
VkBufferUsageFlags GeometryUsage(VkBufferUsageFlags usage) {
    usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (S.rays) usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    return usage;
}

// a finished buffer Fill or FillGeometry made with this usage (geometry: vertex or index buffers, as FillGeometry makes them), big
// enough and not much bigger (the smallest that fits)
bool TakeSpare(Buffer& b, VkBufferUsageFlags usage, VkDeviceSize size) {
    if (usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) usage = GeometryUsage(usage);
    size_t best = S.spare.size();
    for (size_t i = 0; i < S.spare.size(); ++i) {
        const Buffer& c = S.spare[i];
        if (c.usage != usage || c.capacity < size || c.capacity > size * 2 + (VkDeviceSize(64) << 10)) continue;
        if (best == S.spare.size() || c.capacity < S.spare[best].capacity) best = i;
    }
    if (best == S.spare.size()) return false;
    b = S.spare[best];
    S.spareBytes -= b.capacity;
    S.spare.erase(S.spare.begin() + ptrdiff_t(best));
    return true;
}

// `everything`: the queue is known to be idle
void FreeRetired(bool everything) {
    if (S.retired.empty()) return;
    uint64_t pendingFrom = UINT64_MAX;   // the earliest submit that may still be running
    if (!everything)
        for (const auto& t : S.targets)
            if (t->fence && t->lastSubmit && vkGetFenceStatus(S.device, t->fence) != VK_SUCCESS) pendingFrom = (std::min)(pendingFrom, t->lastSubmit);
    size_t kept = 0;
    for (State::Retired& r : S.retired) {
        if (everything || r.serial < pendingFrom) { DestroyStructure(r.structure); KeepSpare(r.buffer); }
        else S.retired[kept++] = r;
    }
    S.retired.resize(kept);
}

void FreeSpare() {
    for (Buffer& b : S.spare) DestroyBuffer(b);
    S.spare.clear();
    S.spareBytes = 0;
}

bool FillGeometry(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err);
// Fill for a buffer that frames in flight may read (meshes, their colours, the shared white): the new contents go into another buffer
// and the old one is retired, instead of draining the queue first.
bool Refill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err) {
    if (!S.inFlight) return FillGeometry(b, usage, data, size, err);   // (nothing is running: in place)
    RetireBuffer(b);
    TakeSpare(b, usage, size);
    return FillGeometry(b, usage, data, size, err);
}

// Waits until the GPU has finished reading mesh buffers, so they can be changed or freed.
void Idle() {
    if (S.inFlight) { vkQueueWaitIdle(S.queue); S.inFlight = false; }
    FreeRetired(true);   // (nothing is running now)
}

// Copies data into a host-visible buffer, growing it when needed. Mesh geometry is read many times in every frame, so
// it goes into the graphics card's own memory where the processor can write there (with Resizable BAR that is all of
// it, without it a small window); otherwise, or when that is full, into system memory.
bool Fill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err) {
    if (size > b.capacity || !b.mapped) {   // (one the card made for itself cannot be written)
        DestroyBuffer(b);
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        if (S.rays && (usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)))
            usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bc.size = size; bc.usage = usage; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VKCHECK(vkCreateBuffer(S.device, &bc, nullptr, &b.buffer));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(S.device, b.buffer, &req);
        VkMemoryAllocateFlagsInfo addressed{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        addressed.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &addressed;
        ai.allocationSize = req.size;
        const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if (usage & (VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
            ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, visible | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (ai.memoryTypeIndex != UINT32_MAX && vkAllocateMemory(S.device, &ai, nullptr, &b.memory) != VK_SUCCESS) b.memory = VK_NULL_HANDLE;
        }
        if (!b.memory) {
            ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, visible);
            if (ai.memoryTypeIndex == UINT32_MAX) { err = "no host-visible memory type"; return false; }
            VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &b.memory));
        }
        VKCHECK(vkBindBufferMemory(S.device, b.buffer, b.memory, 0));
        VKCHECK(vkMapMemory(S.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
        b.capacity = size;
        b.usage = usage;
    }
    std::memcpy(b.mapped, data, size_t(size));
    return true;
}

// Copies waiting for a buffer that is going away or is written whole again are let go (their staging buffers kept for reuse).
void DropUploads(VkBuffer dst) {
    std::vector<Buffer> unused;
    size_t kept = 0;
    for (State::Upload& u : S.uploads) {
        if (u.dst == dst) unused.push_back(u.staging);
        else S.uploads[kept++] = u;
    }
    S.uploads.resize(kept);
    for (Buffer& b : unused) KeepSpare(b);
}

// The data goes into a staging buffer (system memory), and the next frame copies it into `b` (the card's own memory) before any pass
// reads it (RecordUploads).
bool Stage(Buffer& b, const void* data, VkDeviceSize size, std::string& err) {
    DropUploads(b.buffer);   // (this copy writes everything they would)
    State::Upload u;
    u.dst = b.buffer; u.size = size;
    TakeSpare(u.staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, size);
    if (!Fill(u.staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, data, size, err)) { DestroyBuffer(u.staging); return false; }
    S.uploads.push_back(u);
    S.stagedBytes += size;
    return true;
}

// A memory type with all of `want` and none of `avoid`.
uint32_t MemoryTypeWithout(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(S.physical, &mp);
    for (uint32_t k = 0; k < mp.memoryTypeCount; ++k)
        if ((bits & (1u << k)) && (mp.memoryTypes[k].propertyFlags & want) == want && !(mp.memoryTypes[k].propertyFlags & avoid)) return k;
    return UINT32_MAX;
}

// Mesh geometry (vertices, triangles, vertex colours), read in every geometry pass of every frame (shadow maps, depth, shading, motion
// vectors), so it belongs in the graphics card's own memory. In order: card memory the processor can write (with Resizable BAR that is
// all of it, without it a small window), written at once; then card memory it cannot write, filled through a staging buffer that the
// next frame copies from (before it reads any mesh); only when neither has room, system memory, which the card reads over PCIe.
bool FillGeometry(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err) {
    usage = GeometryUsage(usage);
    if (b.buffer && b.usage == usage && size <= b.capacity) {   // written again where it is
        if (b.mapped) { std::memcpy(b.mapped, data, size_t(size)); return true; }
        if (b.local) return Stage(b, data, size, err);
    }
    DestroyBuffer(b);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size = size; bc.usage = usage; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VKCHECK(vkCreateBuffer(S.device, &bc, nullptr, &b.buffer));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(S.device, b.buffer, &req);
    VkMemoryAllocateFlagsInfo addressed{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    addressed.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &addressed;
    ai.allocationSize = req.size;
    const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const uint32_t types[3] = {MemoryType(req.memoryTypeBits, visible | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
                               MemoryTypeWithout(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT),
                               MemoryType(req.memoryTypeBits, visible)};
    uint8_t place = 0;
    for (uint8_t k = 0; k < 3 && !b.memory; ++k) {
        if (types[k] == UINT32_MAX) continue;
        ai.memoryTypeIndex = types[k];
        if (vkAllocateMemory(S.device, &ai, nullptr, &b.memory) == VK_SUCCESS) place = uint8_t(k + 1);
        else b.memory = VK_NULL_HANDLE;
    }
    if (!b.memory) { err = "no memory for mesh geometry"; DestroyBuffer(b); return false; }
    VKCHECK(vkBindBufferMemory(S.device, b.buffer, b.memory, 0));
    b.capacity = size; b.usage = usage; b.place = place;
    S.geometryBytes[place - 1] += size;
    if (place == 2) { b.local = true; return Stage(b, data, size, err); }
    VKCHECK(vkMapMemory(S.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
    std::memcpy(b.mapped, data, size_t(size));
    return true;
}

// The copies waiting for mesh buffers in the card's own memory, at the start of a frame's commands, before any pass reads a mesh (the
// barrier also covers the frames after it on the queue, of any view). Returns the round that names them (0: none), for LetUploadsGo
// once the frame is submitted; a frame given up before its submit leaves them to the next one, which records them again.
uint64_t RecordUploads(VkCommandBuffer c) {
    if (S.uploads.empty()) return 0;
    const uint64_t round = ++S.uploadRound;
    for (State::Upload& u : S.uploads) {
        const VkBufferCopy copy{0, 0, u.size};
        vkCmdCopyBuffer(c, u.staging.buffer, u.dst, 1, &copy);
        u.round = round;
    }
    VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    written.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    written.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &written, 0, nullptr, 0, nullptr);
    return round;
}

// The frame that copied them was submitted: their staging buffers wait until it is over (S.retired), then are kept for reuse.
void LetUploadsGo(uint64_t round) {
    if (!round) return;
    std::vector<Buffer> copied;
    size_t kept = 0;
    for (State::Upload& u : S.uploads) {
        if (u.round == round) copied.push_back(u.staging);
        else S.uploads[kept++] = u;
    }
    S.uploads.resize(kept);
    for (Buffer& b : copied) RetireBuffer(b);
}

void Barrier(VkCommandBuffer c, VkImage image, uint32_t level, uint32_t levels, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
             VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = from; b.newLayout = to; b.srcAccessMask = src; b.dstAccessMask = dst; b.image = image;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, levels, 0, 1};
    vkCmdPipelineBarrier(c, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Fills a new texture with the image and its smaller versions (mipmaps).
bool RecordTexture(Texture& t, VkCommandBuffer c, VkBuffer staging, int width, int height, uint32_t levels, std::string& err) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKCHECK(vkBeginCommandBuffer(c, &bi));
    const VkPipelineStageFlags transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    Barrier(c, t.image, 0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, transfer);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {uint32_t(width), uint32_t(height), 1};
    vkCmdCopyBufferToImage(c, staging, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    int w = width, h = height;
    for (uint32_t i = 1; i < levels; ++i) {
        Barrier(c, t.image, i - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, transfer, transfer);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1};
        blit.srcOffsets[1] = {w, h, 1};
        w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1;
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        blit.dstOffsets[1] = {w, h, 1};
        vkCmdBlitImage(c, t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }
    const VkPipelineStageFlags fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if (levels > 1) Barrier(c, t.image, 0, levels - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, transfer, fragment);
    Barrier(c, t.image, levels - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, transfer, fragment);
    VKCHECK(vkEndCommandBuffer(c));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &c;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, VK_NULL_HANDLE));
    VKCHECK(vkQueueWaitIdle(S.queue));
    return true;
}

bool BuildTexture(Texture& t, Buffer& staging, const uint8_t* rgba, int width, int height, std::string& err) {
    uint32_t levels = 1;
    for (int m = width > height ? width : height; m > 1; m /= 2) ++levels;
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = VK_FORMAT_R8G8B8A8_UNORM; ic.extent = {uint32_t(width), uint32_t(height), 1}; ic.mipLevels = levels; ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VKCHECK(vkCreateImage(S.device, &ic, nullptr, &t.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(S.device, t.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &t.memory));
    VKCHECK(vkBindImageMemory(S.device, t.image, t.memory, 0));
    if (!Fill(staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, rgba, VkDeviceSize(width) * height * 4, err)) return false;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = S.pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer c{};
    VKCHECK(vkAllocateCommandBuffers(S.device, &ca, &c));
    const bool recorded = RecordTexture(t, c, staging.buffer, width, height, levels, err);
    vkFreeCommandBuffers(S.device, S.pool, 1, &c);
    if (!recorded) return false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = VK_FORMAT_R8G8B8A8_UNORM; vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &t.view));
    return true;
}

bool UploadTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err) {
    Idle();
    ForgetMaterials();
    ++S.textureVersion;
    const auto old = S.textures.find(id);
    if (old != S.textures.end()) { DestroyTexture(old->second); S.textures.erase(old); }
    Texture t;
    Buffer staging;
    const bool ok = BuildTexture(t, staging, rgba, width, height, err);
    DestroyBuffer(staging);
    if (!ok) { DestroyTexture(t); return false; }
    S.textures[id] = t;
    return true;
}

// half floats, for the environment (no infinities or denormals wanted: clamped instead)
uint16_t Half(float v) {
    if (!(v > 6.1e-5f)) return 0;
    if (v > 65000.0f) v = 65000.0f;
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    bits += 0x1000;   // round
    return uint16_t(((bits >> 23) - 112) << 10 | ((bits >> 13) & 0x3ff));
}

bool RecordEnvironment(Texture& t, VkCommandBuffer c, VkBuffer staging, const std::vector<VkBufferImageCopy>& copies, std::string& err) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKCHECK(vkBeginCommandBuffer(c, &bi));
    const uint32_t levels = uint32_t(copies.size());
    Barrier(c, t.image, 0, levels, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkCmdCopyBufferToImage(c, staging, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, copies.data());
    Barrier(c, t.image, 0, levels, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    VKCHECK(vkEndCommandBuffer(c));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &c;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, VK_NULL_HANDLE));
    VKCHECK(vkQueueWaitIdle(S.queue));
    return true;
}

bool FillEnvironment(Texture& t, Buffer& staging, const EnvironmentImage* levels, int count, std::string& err) {
    std::vector<uint16_t> texels;
    std::vector<VkBufferImageCopy> copies;
    for (int l = 0; l < count; ++l) {
        const EnvironmentImage& e = levels[l];
        if (e.width != (std::max)(1, levels[0].width >> l) || e.height != (std::max)(1, levels[0].height >> l) || !e.rgb) { err = "the environment levels do not halve"; return false; }
        VkBufferImageCopy copy{};
        copy.bufferOffset = texels.size() * sizeof(uint16_t);
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, uint32_t(l), 0, 1};
        copy.imageExtent = {uint32_t(e.width), uint32_t(e.height), 1};
        copies.push_back(copy);
        for (size_t i = 0; i < size_t(e.width) * e.height; ++i) { for (int k = 0; k < 3; ++k) texels.push_back(Half(e.rgb[i * 3 + k])); texels.push_back(Half(1.0f)); }
    }
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = VK_FORMAT_R16G16B16A16_SFLOAT; ic.extent = {uint32_t(levels[0].width), uint32_t(levels[0].height), 1};
    ic.mipLevels = uint32_t(count); ic.arrayLayers = 1; ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VKCHECK(vkCreateImage(S.device, &ic, nullptr, &t.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(S.device, t.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &t.memory));
    VKCHECK(vkBindImageMemory(S.device, t.image, t.memory, 0));
    if (!Fill(staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, texels.data(), texels.size() * sizeof(uint16_t), err)) return false;
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = S.pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer c{};
    VKCHECK(vkAllocateCommandBuffers(S.device, &ca, &c));
    const bool recorded = RecordEnvironment(t, c, staging.buffer, copies, err);
    vkFreeCommandBuffers(S.device, S.pool, 1, &c);
    if (!recorded) return false;
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = VK_FORMAT_R16G16B16A16_SFLOAT; vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, uint32_t(count), 0, 1};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &t.view));
    return true;
}

bool BuildEnvironment(Texture& t, const EnvironmentImage* levels, int count, std::string& err) {
    Idle();
    Texture made;
    Buffer staging;
    const bool ok = FillEnvironment(made, staging, levels, count, err);
    DestroyBuffer(staging);
    if (!ok) { DestroyTexture(made); return false; }
    DestroyTexture(t);
    t = made;
    return true;
}

// The descriptor set for a combination of maps (unknown ids count as none).
VkDescriptorSet MaterialSet(std::array<uint32_t, kMaps> maps) {
    for (uint32_t& id : maps) if (!S.textures.count(id)) id = 0;
    const auto found = S.materials.find(maps);
    if (found != S.materials.end()) return found->second;
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.setLayout;
    VkDescriptorSet set{};
    if (S.materials.size() >= kMaterialSets - 1 || vkAllocateDescriptorSets(S.device, &da, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkDescriptorImageInfo info[kMaps];
    VkWriteDescriptorSet writes[kMaps];
    for (uint32_t i = 0; i < kMaps; ++i) {
        info[i] = {S.sampler, S.textures[maps[i]].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = set; writes[i].dstBinding = i; writes[i].descriptorCount = 1; writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[i].pImageInfo = &info[i];
    }
    vkUpdateDescriptorSets(S.device, kMaps, writes, 0, nullptr);
    S.materials[maps] = set;
    return set;
}

bool UseHostCopy();
bool CopyLag();

// Pinned memory: the two buffer sets that take Vulkan's pictures are plain system memory (VirtualAlloc), which Vulkan imports as a host pointer
// and OpenGL (GL_AMD_pinned_memory) takes as a pixel buffer: the card copies it up, the processor copies nothing. Any step failing leaves the
// target on the ordinary copy; `why` says which.
// (in another context than the target's, OpenGL's half is handed to GlLeftoversFor and freed when that context is current again)
void ReleasePinned(Target& t) {
    const bool gl = wglGetCurrentContext() == t.context;
    GlLeftovers* later = gl ? nullptr : &GlLeftoversFor(t.context);
    bool glHeld = false;
    for (int set = 0; set < 2; ++set) {
        if (t.pinFence[set]) { if (later) later->fences.push_back(t.pinFence[set]); else if (glDeleteSync) glDeleteSync(t.pinFence[set]); }
        t.pinFence[set] = nullptr;
        for (int i = 0; i < 2; ++i) {
            if (t.pinBuffer[set][i]) {
                if (later) later->buffers.push_back(t.pinBuffer[set][i]);
                else if (glDeleteBuffers) { glDeleteBuffers(1, &t.pinBuffer[set][i]); glHeld = true; }
            }
            const bool glOwns = later && t.pinBuffer[set][i];   // (memory OpenGL still holds is freed with its buffer)
            t.pinBuffer[set][i] = 0;
            DestroyBuffer(t.readback[set][i]);
            if (t.pinMemory[set][i]) {
                if (glOwns) later->memory.push_back(t.pinMemory[set][i]);
                else { if (glHeld) { glFinish(); glHeld = false; } VirtualFree(t.pinMemory[set][i], 0, MEM_RELEASE); }
            }
            t.pinMemory[set][i] = nullptr;
        }
    }
    t.pinned = false;
}

bool BuildPinned(Target& t, std::string& why) {
    if (!g_hostAlign || !vkGetMemoryHostPointerPropertiesEXT_) { why = "the graphics card does not offer VK_EXT_external_memory_host"; return false; }
    const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    const bool glPinned = extensions && std::strstr(extensions, "GL_AMD_pinned_memory");   // (checked after Vulkan has taken the memory: the Vulkan half is then also exercised where OpenGL cannot do its half)
    if (!glGenBuffers || !glBindBuffer || !glBufferData || !glDeleteBuffers || !glFenceSync || !glClientWaitSync || !glDeleteSync) { why = "OpenGL lacks buffer or sync entry points"; return false; }
    const VkDeviceSize align = (std::max)(g_hostAlign, VkDeviceSize(4096));
    while (glGetError() != GL_NO_ERROR) {}
    for (int set = 0; set < 2; ++set)
        for (int i = 0; i < 2; ++i) {
            const VkDeviceSize bytes = (VkDeviceSize(t.w) * t.h * (i ? 4 : kHandoffFormats[t.handoff].bytes) + align - 1) / align * align;   // (colour: 8 bytes a pixel in 16-bit float)
            Buffer& b = t.readback[set][i];
            Trace("pinned memory: set " + std::to_string(set) + " image " + std::to_string(i) + ", allocating " + std::to_string(bytes >> 10) + " KB");
            void* p = VirtualAlloc(nullptr, size_t(bytes), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!p || (reinterpret_cast<uintptr_t>(p) % align)) { if (p) VirtualFree(p, 0, MEM_RELEASE); why = "no suitably aligned system memory"; ReleasePinned(t); return false; }
            t.pinMemory[set][i] = p;
            VkMemoryHostPointerPropertiesEXT hp{VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
            if (vkGetMemoryHostPointerPropertiesEXT_(S.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, p, &hp) != VK_SUCCESS) { why = "Vulkan does not take this memory"; ReleasePinned(t); return false; }
            VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
            ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
            VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &ext};
            bc.size = bytes; bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (vkCreateBuffer(S.device, &bc, nullptr, &b.buffer) != VK_SUCCESS) { why = "Vulkan could not make a buffer"; ReleasePinned(t); return false; }
            VkMemoryRequirements req{};
            vkGetBufferMemoryRequirements(S.device, b.buffer, &req);
            const uint32_t type = MemoryType(req.memoryTypeBits & hp.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            if (type == UINT32_MAX) { why = "no memory type takes this memory"; ReleasePinned(t); return false; }
            VkImportMemoryHostPointerInfoEXT import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT};
            import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT; import.pHostPointer = p;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import};
            ai.allocationSize = (std::max)(req.size, bytes); ai.memoryTypeIndex = type;
            if (vkAllocateMemory(S.device, &ai, nullptr, &b.memory) != VK_SUCCESS || vkBindBufferMemory(S.device, b.buffer, b.memory, 0) != VK_SUCCESS) { why = "Vulkan could not take this memory"; ReleasePinned(t); return false; }
            b.capacity = bytes;   // (not mapped: the processor never reads it)
            if (!glPinned) { why = "OpenGL does not offer GL_AMD_pinned_memory"; ReleasePinned(t); return false; }
            Trace("pinned memory: Vulkan has it; handing it to OpenGL");
            GLuint name = 0;
            glGenBuffers(1, &name);
            glBindBuffer(GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, name);
            glBufferData(GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, ptrdiff_t(bytes), p, GL_STREAM_DRAW);
            glBindBuffer(GL_EXTERNAL_VIRTUAL_MEMORY_BUFFER_AMD, 0);
            t.pinBuffer[set][i] = name;
            const GLenum e = glGetError();
            if (e != GL_NO_ERROR) { why = "OpenGL refused the memory (error " + std::to_string(e) + ")"; ReleasePinned(t); return false; }
        }
    t.pinned = true;
    return true;
}

bool BuildImage(Target& t, int i, std::string& err) {
    Shared& s = t.img[i];
    const bool hostCopy = UseHostCopy();
    const HandoffFormat& colour = kHandoffFormats[t.handoff];
    const VkFormat format = i ? kFormats[1] : colour.vk;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, hostCopy ? nullptr : &ext};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = format; ic.extent = {uint32_t(t.w), uint32_t(t.h), 1}; ic.mipLevels = 1; ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | (hostCopy ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    VKCHECK(vkCreateImage(S.device, &ic, nullptr, &s.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(S.device, s.image, &req);
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(S.physical, &mp);
    uint32_t type = UINT32_MAX;
    for (uint32_t k = 0; k < mp.memoryTypeCount; ++k) if ((req.memoryTypeBits & (1u << k)) && (mp.memoryTypes[k].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = k; break; }
    if (type == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    ded.image = s.image;
    VkExportMemoryAllocateInfo exp{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &ded};
    exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, hostCopy ? nullptr : &exp};
    ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &s.memory));
    VKCHECK(vkBindImageMemory(S.device, s.image, s.memory, 0));
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = s.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = format; vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &s.view));

    if (hostCopy) {   // a plain OpenGL texture; each frame's pixels are copied into it from a host buffer (see InteropRender)
        const VkDeviceSize bytes = VkDeviceSize(t.w) * t.h * (i ? 4 : colour.bytes);   // as tightly packed as the copy leaves it
        const char* pinSwitch = std::getenv("XSIVK_COPY_PINNED");
        if (i == 0) {   // both images' buffers at once
            std::string why;
            if (pinSwitch && pinSwitch[0] == '0') why = "switched off (XSIVK_COPY_PINNED=0)";
            else BuildPinned(t, why);
            g_pinnedNote = t.pinned ? "pinned memory: used (the card copies the picture up, the processor copies nothing)" : "pinned memory: not used, " + why;
            Trace(g_pinnedNote);
        }
        for (int set = 0; !t.pinned && set < (CopyLag() ? 2 : 1); ++set) {
        Buffer& b = t.readback[set][i];
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size = bytes; bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VKCHECK(vkCreateBuffer(S.device, &bc, nullptr, &b.buffer));
        VkMemoryRequirements breq{};
        vkGetBufferMemoryRequirements(S.device, b.buffer, &breq);
        const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t bt = MemoryType(breq.memoryTypeBits, visible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);   // cached: the processor reads it
        if (bt == UINT32_MAX) bt = MemoryType(breq.memoryTypeBits, visible);
        if (bt == UINT32_MAX) { err = "no host-visible memory type"; return false; }
        VkMemoryAllocateInfo bai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        bai.allocationSize = breq.size; bai.memoryTypeIndex = bt;
        VKCHECK(vkAllocateMemory(S.device, &bai, nullptr, &b.memory));
        VKCHECK(vkBindBufferMemory(S.device, b.buffer, b.memory, 0));
        VKCHECK(vkMapMemory(S.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
        b.capacity = bytes;
        }
        while (glGetError() != GL_NO_ERROR) {}
        glGenTextures(1, &s.glTexture);
        glBindTexture(GL_TEXTURE_2D, s.glTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, i ? kGlFormats[1] : colour.gl, t.w, t.h, 0, i ? GL_RED : GL_RGBA, i ? GL_FLOAT : colour.glType, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        const GLenum made = glGetError();
        if (made != GL_NO_ERROR) { err = "OpenGL could not make a texture (error " + std::to_string(made) + ")"; return false; }
        return true;
    }

    VkMemoryGetWin32HandleInfoKHR gh{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
    gh.memory = s.memory; gh.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    HANDLE h = nullptr;
    VKCHECK(vkGetMemoryWin32HandleKHR(S.device, &gh, &h));
    while (glGetError() != GL_NO_ERROR) {}
    const GLint dedicated = GL_TRUE;
    glCreateMemoryObjectsEXT(1, &s.glMemory);
    glMemoryObjectParameterivEXT(s.glMemory, GL_DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
    glImportMemoryWin32HandleEXT(s.glMemory, req.size, GL_HANDLE_TYPE_OPAQUE_WIN32_EXT, h);
    const GLenum imported = glGetError();   // also makes a multithreaded driver finish the import: closing the handle first fails it
    CloseHandle(h);                         // the import holds its own reference
    glGenTextures(1, &s.glTexture);
    glBindTexture(GL_TEXTURE_2D, s.glTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_TILING_EXT, GL_OPTIMAL_TILING_EXT);
    glTexStorageMem2DEXT(GL_TEXTURE_2D, 1, i ? kGlFormats[1] : colour.gl, t.w, t.h, s.glMemory, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const GLenum stored = glGetError();
    const GLenum e = imported != GL_NO_ERROR ? imported : stored;
    if (e != GL_NO_ERROR) { err = "OpenGL could not import the image (error " + std::to_string(e) + ")"; return false; }
    return true;
}

// The AMD OpenGL driver (seen in a crash dump: atio6axx.dll, a worker thread writing to address 0 while the render thread sat in
// glWaitSemaphoreEXT) does not survive the Vulkan <-> OpenGL semaphores. There the two sides are ordered on the CPU instead:
// Vulkan's frame is waited for after its submit, and OpenGL finishes with the pictures (glFinish) before Vulkan may overwrite them.
// XSIVK_INTEROP=semaphores|cpu|copy forces a mode (XSIVK_GL_SEMAPHORES=1/0, the older switch, still works).
// Which GPU it is comes from the Vulkan device that matched the OpenGL context's UUID (PCI vendor 0x1002 is AMD), not from a substring of
// GL_VENDOR: "ati" is inside "NVIDIA Corporation" and "Intel Corporation", which sent both down the host copy. The decision is kept once
// that device is known; before it (the report's first line) the OpenGL vendor, matched by whole words, gives a provisional answer.
int g_skipped = 0;
int g_semaphoreMode = -1;   // -1 not decided; 0 CPU ordering (shared memory, no semaphores); 1 shared memory + semaphores; 2 host copy (no sharing at all)
std::string g_semaphoreWhy;
constexpr uint32_t kAmdVendorId = 0x1002;

std::string Hex(uint32_t v) {
    const char* digits = "0123456789abcdef";
    std::string s;
    do { s.insert(s.begin(), digits[v & 15]); v >>= 4; } while (v);
    return "0x" + s;
}

// whole words only: "ATI Technologies Inc.", "AMD", "Advanced Micro Devices, Inc."
bool AmdGlVendor(std::string v) {
    for (char& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (v.rfind("ati technologies", 0) == 0 || v.find("advanced micro devices") != std::string::npos) return true;
    for (size_t p = v.find("amd"); p != std::string::npos; p = v.find("amd", p + 1)) {
        const bool before = p == 0 || !std::isalnum(static_cast<unsigned char>(v[p - 1]));
        const bool after = p + 3 >= v.size() || !std::isalnum(static_cast<unsigned char>(v[p + 3]));
        if (before && after) return true;
    }
    return false;
}

// the device picked in InitVulkan: its PCI vendor, and the driver when the device is Vulkan 1.2 (VkPhysicalDeviceDriverProperties)
bool AmdVulkanDevice(std::string& what) {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(S.physical, &props);
    what = std::string(props.deviceName) + ", vendor " + Hex(props.vendorID);
    bool amdDriver = false;
    if (props.apiVersion >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceProperties2) {
        VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &driver};
        vkGetPhysicalDeviceProperties2(S.physical, &p2);
        what += std::string(", driver ") + driver.driverName + " (id " + std::to_string(int(driver.driverID)) + ")";
        amdDriver = driver.driverID == VK_DRIVER_ID_AMD_PROPRIETARY || driver.driverID == VK_DRIVER_ID_AMD_OPEN_SOURCE;
    }
    return props.vendorID == kAmdVendorId || amdDriver;
}

int InteropMode() {
    if (g_semaphoreMode >= 0) return g_semaphoreMode;
    const char* forced = std::getenv("XSIVK_INTEROP");           // semaphores | cpu | copy
    const char* old = std::getenv("XSIVK_GL_SEMAPHORES");        // 1 | 0 (the first experimental build)
    const std::string f = forced ? forced : (old ? (old[0] == '1' ? "semaphores" : "cpu") : "");
    if (f == "semaphores") { g_semaphoreWhy = "shared memory with OpenGL semaphores (forced)"; return g_semaphoreMode = 1; }
    if (f == "cpu") { g_semaphoreWhy = "shared memory, ordered on the CPU, no OpenGL semaphores (forced)"; return g_semaphoreMode = 0; }
    if (f == "copy") { g_semaphoreWhy = "host copy: the picture goes through system memory, nothing is shared with OpenGL (forced)"; return g_semaphoreMode = 2; }
    const char* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const std::string glVendor = vendor ? vendor : "(none: no current OpenGL context)";
    std::string device;
    const bool known = S.physical != VK_NULL_HANDLE;
    const bool amd = known ? AmdVulkanDevice(device) : AmdGlVendor(glVendor);
    const std::string seen = known ? device + "; OpenGL " + glVendor : "OpenGL " + glVendor + ", provisional until the Vulkan device is picked";
    const int mode = amd ? 2 : 1;
    g_semaphoreWhy = amd ? "host copy: the picture goes through system memory, nothing is shared with OpenGL (AMD: " + seen + "); an unchanged picture is not redrawn"
                         : "shared memory with OpenGL semaphores (" + seen + ")";
    if (known) g_semaphoreMode = mode;
    return mode;
}
bool UseGlSemaphores() { return InteropMode() == 1; }
bool UseHostCopy() { return InteropMode() == 2; }
// XSIVK_COPY_LAG=1: a frame shows the picture of the one before (no waiting for Vulkan inside the frame; one frame late while the view moves)
bool CopyLag() { static const bool lag = [] { const char* v = std::getenv("XSIVK_COPY_LAG"); return v && v[0] == '1'; }(); return lag; }

bool BuildSemaphore(VkSemaphore& vk, GLuint& gl, std::string& err) {
    VkExportSemaphoreCreateInfo exp{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    exp.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkSemaphoreCreateInfo sc{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exp};
    VKCHECK(vkCreateSemaphore(S.device, &sc, nullptr, &vk));
    VkSemaphoreGetWin32HandleInfoKHR gh{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
    gh.semaphore = vk; gh.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    HANDLE h = nullptr;
    VKCHECK(vkGetSemaphoreWin32HandleKHR(S.device, &gh, &h));
    while (glGetError() != GL_NO_ERROR) {}
    glGenSemaphoresEXT(1, &gl);
    glImportSemaphoreWin32HandleEXT(gl, GL_HANDLE_TYPE_OPAQUE_WIN32_EXT, h);
    const GLenum e = glGetError();   // before CloseHandle, as for the memory import
    CloseHandle(h);
    if (e != GL_NO_ERROR) { err = "OpenGL could not import a semaphore"; return false; }
    return true;
}

void Sampled(VkDescriptorSet set, uint32_t binding, VkSampler sampler, VkImageView view, VkImageLayout layout) {
    const VkDescriptorImageInfo info{sampler, view, layout};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set; write.dstBinding = binding; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &info;
    vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
}

// The images and sets of subsurface scattering, made the first time a view shows a scattering surface.
bool EnsureScatter(Target& t, std::string& err) {
    if (t.scatteredSet) return true;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
    const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!MakeImage(t.scatterLight, w, h, 1, half, err) || !MakeImage(t.scatterRadius, w, h, 1, half, err) || !MakeImage(t.scatterColour, w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, err) || !MakeImage(t.scattered, w, h, 1, half, err) ||
        !MakeFramebuffer(S.meshScatterPass, {t.lit.view, t.reflect.view, t.normals.view, t.hostDepth.view, t.scatterLight.view, t.scatterRadius.view, t.scatterColour.view, t.depth.view}, w, h, t.fbMeshScatter, err) ||
        !MakeFramebuffer(S.scatterPass, {t.scattered.view}, w, h, t.fbScatter, err) ||
        !MakeImage(t.backDepth, w, h, 1, kDepthFormat, err) || !MakeFramebuffer(S.depthPass, {t.backDepth.view}, w, h, t.fbBack, err)) return false;
    const VkImageView inputs[6] = {t.depth.view, t.scatterLight.view, t.lit.view, t.scatterRadius.view, t.scatterColour.view, t.hostDepth.view};
    const VkImageView after[6] = {t.depth.view, t.occlusion.view, t.scattered.view, t.reflect.view, t.normals.view, t.hostDepth.view};
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.postLayout;
    VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t.scatterSet));
    VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t.scatteredSet));
    for (uint32_t i = 0; i < 6; ++i) {
        const VkImageLayout layout = i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        Sampled(t.scatterSet, i, S.pointSampler, inputs[i], layout);
        Sampled(t.scatteredSet, i, S.pointSampler, after[i], layout);
    }
    return true;
}

// The images and sets for smoothing traced reflections.
bool EnsureMirrored(Target& t, std::string& err) {
    if (t.mirroredSet[1]) return true;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
    const VkImageView views[6] = {t.depth.view, t.occlusion.view, t.lit.view, t.reflect.view, t.normals.view, t.hostDepth.view};
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.postLayout;
    for (int k = 0; k < 2; ++k)
        if (!MakeImage(t.mirrored[k], w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err) || !MakeFramebuffer(S.scatterPass, {t.mirrored[k].view}, w, h, t.fbMirrored[k], err)) return false;
    for (int k = 0; k < 2; ++k) {
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t.mirroredSet[k]));
        for (uint32_t i = 0; i < 6; ++i)
            Sampled(t.mirroredSet[k], i, S.pointSampler, i == 1 ? t.mirrored[k].view : views[i], i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    }
    return true;
}

// Whether an item is drawn as a see-through surface (while refraction is on).
bool Transmits(const DrawItem& d) { return d.pbr && d.transmission * (d.metallicMap ? 1.0f : 1.0f - d.metallic) > 0.01f; }
// Alpha blended surfaces go in the same layer as glass (their light is mixed with what is behind by their alpha); not tied to the refraction setting.
bool Blends(const DrawItem& d) { return d.alphaMode == 2; }
bool Masks(const DrawItem& d) { return d.alphaMode == 1; }
// A plain material seen through that bends what is behind (XSI's index_of_refraction; while refraction is on).
bool Refracts(const DrawItem& d) { return !d.pbr && Blends(d) && d.ior > 1.0001f; }

bool EnsureGlass(Target& t, std::string& err) {
    if (t.fbGlass) return true;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
    const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
    return MakeImage(t.glassDepth, w, h, 1, kDepthFormat, err) && MakeImage(t.glassLit, w, h, 1, half, err) && MakeImage(t.glassReflect, w, h, 1, half, err) && MakeImage(t.glassNormals, w, h, 1, half, err) &&
           MakeImage(t.glassHostDepth, w, h, 1, VK_FORMAT_R32_SFLOAT, err) && MakeImage(t.glassLight, w, h, 1, half, err) && MakeImage(t.glassRadius, w, h, 1, half, err) && MakeImage(t.glassTint, w, h, 1, VK_FORMAT_R8G8B8A8_UNORM, err) &&
           MakeFramebuffer(S.depthPass, {t.glassDepth.view}, w, h, t.fbGlassDepth, err) &&
           MakeFramebuffer(S.meshScatterPass, {t.glassLit.view, t.glassReflect.view, t.glassNormals.view, t.glassHostDepth.view, t.glassLight.view, t.glassRadius.view, t.glassTint.view, t.glassDepth.view}, w, h, t.fbGlass, err) &&
           MakeImage(t.layers, w, h, 1, half, err) && MakeFramebuffer(S.layerPass, {t.layers.view, t.depth.view}, w, h, t.fbLayers, err);
}

// The last pass's view of the see-through surfaces (white pixels while there are none).
void SetGlassInputs(Target& t, VkDescriptorSet set, bool glass) {
    const VkImageView views[6] = {t.glassDepth.view, t.glassLit.view, t.glassReflect.view, t.glassNormals.view, t.glassTint.view, t.glassHostDepth.view};
    for (uint32_t i = 0; i < 6; ++i)
        Sampled(set, 6 + i, S.pointSampler, glass ? views[i] : S.textures[0].view, glass && !i ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    Sampled(set, 12, S.pointSampler, glass ? t.layers.view : S.textures[0].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (glass) Sampled(t.lightSet, 15, S.pointSampler, t.glassDepth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
}

bool PostOn(const PostEffects& p) {
    return p.fxTest || p.fxGraph || p.antiAliasing || p.toneMap || p.bloom > 0 || p.flare > 0 || p.depthOfField > 0 || p.vignette > 0 || p.chromaticAberration > 0 || p.colourCorrect;
}

void SetInput(VkDescriptorSet set, uint32_t place, VkSampler sampler, VkImageView view, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    const VkDescriptorImageInfo info{sampler, view, layout};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set; write.dstBinding = 0; write.dstArrayElement = place; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &info;
    vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
}

// The images and sets of the post effects, made the first time a view uses one.
bool EnsurePost(Target& t, std::string& err) {
    if (t.presentSet) return true;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h), bw = (std::max)(w / 2, 1u), bh = (std::max)(h / 2, 1u);
    const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
    auto level = [](uint32_t size, int i) { return (std::max)(size >> (i + 1), 1u); };
    auto made = [&](Shared& image, VkFramebuffer& fb, uint32_t iw, uint32_t ih) { return MakeImage(image, iw, ih, 1, half, err) && MakeFramebuffer(S.scatterPass, {image.view}, iw, ih, fb, err); };
    const State::HandoffPasses& last = S.handoff[t.handoff];   // (deeper than 8 bits, or dithered: the picture before the last step is kept in 16-bit float)
    if (!MakeImage(t.hdr, w, h, 1, half, err) || !MakeImage(t.ldr, w, h, 1, t.handoff == kHandoff8 ? kFormats[0] : half, err) || !made(t.half_, t.fbHalf, bw, bh) || !made(t.bright, t.fbBright, bw, bh) || !made(t.glow, t.fbGlow, bw, bh) ||
        !MakeFramebuffer(S.hdrPass, {t.hdr.view, t.img[1].view}, w, h, t.fbHdr, err) || !MakeFramebuffer(last.ldrPass, {t.ldr.view}, w, h, t.fbLdr, err) || !MakeFramebuffer(last.presentPass, {t.img[0].view}, w, h, t.fbPresent, err)) return false;
    for (int i = 0; i < 5; ++i)
        if (!made(t.blurAcross[i], t.fbAcross[i], level(bw, i), level(bh, i)) || !made(t.blurDown[i], t.fbDown[i], level(bw, i), level(bh, i))) return false;
    auto set = [&](VkDescriptorSet& out, std::initializer_list<VkImageView> views) -> bool {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, &out));
        for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(out, i, S.linearClamp, S.textures[0].view);
        uint32_t i = 0;
        for (VkImageView v : views) SetInput(out, i++, S.linearClamp, v);
        return true;
    };
    if (!set(t.halfSet, {t.hdr.view}) || !set(t.brightSet, {t.hdr.view}) || !set(t.glowSet, {t.blurDown[0].view, t.blurDown[1].view, t.blurDown[2].view, t.blurDown[3].view, t.blurDown[4].view}) ||
        !set(t.compositeSet, {t.hdr.view, t.half_.view}) || !set(t.presentSet, {t.ldr.view})) return false;
    for (int i = 0; i < 5; ++i)
        if (!set(t.acrossSet[i], {i ? t.blurDown[i - 1].view : t.bright.view}) || !set(t.downSet[i], {t.blurAcross[i].view})) return false;
    SetInput(t.compositeSet, 4, S.linearClamp, t.glow.view);
    return true;
}

// The images and sets of motion blur (the post effects' images must be there).
bool EnsureMotion(Target& t, std::string& err) {
    if (t.motionBackSet) return true;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
    if (!MakeImage(t.velocity, w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err) || !MakeImage(t.velocityDepth, w, h, 1, kDepthFormat, err) || !MakeImage(t.motionPic, w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err) ||
        !MakeFramebuffer(S.velocityPass, {t.velocity.view, t.velocityDepth.view}, w, h, t.fbVelocity, err) || !MakeFramebuffer(S.scatterPass, {t.motionPic.view}, w, h, t.fbMotionPic, err) ||
        !MakeImage(t.velocityH, w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err) || !MakeImage(t.velocityMax, w, h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err) ||
        !MakeFramebuffer(S.scatterPass, {t.velocityH.view}, w, h, t.fbVelocityH, err) || !MakeFramebuffer(S.scatterPass, {t.velocityMax.view}, w, h, t.fbVelocityMax, err)) return false;
    if (!t.fbResolve && !MakeFramebuffer(S.scatterPass, {t.hdr.view}, w, h, t.fbResolve, err)) return false;   // the blurred picture goes back into hdr through it
    for (VkDescriptorSet* out : {&t.motionSet, &t.motionBackSet, &t.dilateSetH, &t.dilateSetV}) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, out));
        for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(*out, i, S.linearClamp, S.textures[0].view);
    }
    SetInput(t.motionSet, 0, S.linearClamp, t.hdr.view);
    SetInput(t.motionSet, 2, S.pointSampler, t.depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    SetInput(t.motionSet, 4, S.pointSampler, t.velocity.view);
    SetInput(t.motionSet, 5, S.pointSampler, t.velocityMax.view);
    SetInput(t.dilateSetH, 4, S.pointSampler, t.velocity.view);
    SetInput(t.dilateSetV, 4, S.pointSampler, t.velocityH.view);
    SetInput(t.motionBackSet, 0, S.linearClamp, t.motionPic.view);
    return true;
}

// The images and sets of one view's average (the post effects' images must be there).
bool EnsureHistory(Target& t, History& h, std::string& err) {
    if (h.resolve[1]) return true;
    const uint32_t w = uint32_t(t.w), height = uint32_t(t.h);
    if (!t.fbResolve && !MakeFramebuffer(S.scatterPass, {t.hdr.view}, w, height, t.fbResolve, err)) return false;
    for (int k = 0; k < 2; ++k) {
        for (Shared& s : h.image[k]) if (!MakeImage(s, w, height, 1, VK_FORMAT_R16G16B16A16_SFLOAT, err)) return false;
        if (!MakeFramebuffer(S.accumulatePass, {h.image[k][0].view, h.image[k][1].view}, w, height, h.fb[k], err)) return false;
    }
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
    for (int k = 0; k < 2; ++k)
        for (VkDescriptorSet* set : {&h.add[k], &h.resolve[k]}) {
            VKCHECK(vkAllocateDescriptorSets(S.device, &da, set));
            for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(*set, i, S.pointSampler, S.textures[0].view);
        }
    for (int k = 0; k < 2; ++k) {
        SetInput(h.add[k], 0, S.pointSampler, t.hdr.view);
        for (int i = 0; i < 2; ++i) { SetInput(h.add[k], 1 + i, S.pointSampler, h.image[1 - k][i].view); SetInput(h.resolve[k], i, S.pointSampler, h.image[k][i].view); }
    }
    return true;
}

// The images and sets of temporal anti-aliasing (the view's average must be there): the depth beside each pair and the blend writing
// each pair from the other; and the target's pass that draws the host's depth again without the shift.
bool EnsureTemporal(Target& t, History& h, std::string& err) {
    const uint32_t w = uint32_t(t.w), height = uint32_t(t.h);
    if (!t.fbUnshifted && (!MakeImage(t.unshiftedDepth, w, height, 1, kDepthFormat, err) ||
                           !MakeFramebuffer(S.unshiftedPass, {t.img[1].view, t.unshiftedDepth.view}, w, height, t.fbUnshifted, err))) return false;
    if (h.blend[1]) return true;
    for (int k = 0; k < 2; ++k)
        if (!MakeImage(h.depth[k], w, height, 1, VK_FORMAT_R32_SFLOAT, err) ||
            !MakeFramebuffer(S.blendPass, {h.image[k][0].view, h.image[k][1].view, h.depth[k].view}, w, height, h.blendFb[k], err)) return false;
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
    for (int k = 0; k < 2; ++k) {
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, &h.blend[k]));
        for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(h.blend[k], i, S.pointSampler, S.textures[0].view);
        SetInput(h.blend[k], 0, S.pointSampler, t.hdr.view);
        for (int i = 0; i < 2; ++i) SetInput(h.blend[k], 1 + i, S.linearClamp, h.image[1 - k][i].view);   // (filtered: the average is read between its pixels)
        SetInput(h.blend[k], 3, S.pointSampler, t.depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        SetInput(h.blend[k], 4, S.pointSampler, h.depth[1 - k].view);
    }
    h.deep = false;   // (new: nothing written beside the pairs yet)
    return true;
}

// The bounce light denoiser's images and sets: the target's (made the first time one of its views denoises) and the view's.
// Made before a frame is recorded, so they start cleared and readable.
bool EnsureDenoise(Target& t, History& h, std::string& err) {
    const uint32_t hw = (std::max)(uint32_t(t.w) / 2, 1u), hh = (std::max)(uint32_t(t.h) / 2, 1u);
    const VkFormat light = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!t.denoiseSet[3]) {
        for (int k = 0; k < 2; ++k)
            if (!MakeImage(t.spread[k], hw, hh, 1, light, err) || !MakeFramebuffer(S.denoiseSpacePass, {(k ? t.bounce : t.bounceTemp).view, t.spread[k].view}, hw, hh, t.fbSpread[k], err)) return false;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
        for (VkDescriptorSet& set : t.denoiseSet) {
            VKCHECK(vkAllocateDescriptorSets(S.device, &da, &set));
            for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(set, i, S.pointSampler, S.textures[0].view);
        }
        const VkImageLayout depthRead = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        SetInput(t.denoiseSet[0], 0, S.pointSampler, t.bounce.view);   // the traced light
        SetInput(t.denoiseSet[0], 1, S.pointSampler, t.depth.view, depthRead);
        for (int k = 1; k < 4; ++k) SetInput(t.denoiseSet[k], 3, S.pointSampler, t.depth.view, depthRead);
        SetInput(t.denoiseSet[1], 4, S.pointSampler, t.bounce.view);
        for (int k = 0; k < 2; ++k) { SetInput(t.denoiseSet[2 + k], 0, S.pointSampler, (k ? t.bounce : t.bounceTemp).view); SetInput(t.denoiseSet[2 + k], 1, S.pointSampler, t.spread[k].view); }
    }
    if (h.fbKept[1]) return true;
    for (int k = 0; k < 2; ++k) {
        for (Shared& s : h.kept[k]) if (!MakeImage(s, hw, hh, 1, light, err)) return false;
        if (!MakeFramebuffer(S.denoiseTimePass, {h.kept[k][0].view, h.kept[k][1].view, h.kept[k][2].view}, hw, hh, h.fbKept[k], err)) return false;
    }
    h.keptValid = false;
    return true;
}

// What a frame is made from: when this is what it was, the picture is still.
unsigned long long Signature(const ViewFrame& f, const std::vector<DrawItem>& items) {
    unsigned long long h = 1469598103934665603ull;
    auto mix = [&](const void* data, size_t bytes) {   // eight bytes at a time: every frame hashes the whole scene
        const uint8_t* b = static_cast<const uint8_t*>(data);
        size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
            uint64_t w;
            std::memcpy(&w, b + i, 8);
            h = (h ^ w) * 0x9E3779B97F4A7C15ull;
            h ^= h >> 29;
        }
        for (; i < bytes; ++i) h = (h ^ b[i]) * 1099511628211ull;
    };
    // (the frame's bytes but those of its list of lights, which say where the lights are kept; then the lights themselves)
    const size_t lights = offsetof(ViewFrame, lights), after = lights + sizeof f.lights;
    mix(&f, lights);
    mix(reinterpret_cast<const uint8_t*>(&f) + after, sizeof f - after);
    if (!f.lights.empty()) mix(f.lights.data(), f.lights.size() * sizeof(SceneLight));
    if (!items.empty()) mix(items.data(), items.size() * sizeof(DrawItem));
    mix(&S.content, sizeof S.content);
    return h;
}

// The i-th of a sequence spread evenly over 0..1.
float Spread(int i, int base) {
    float f = 1.0f, r = 0.0f;
    for (; i > 0; i /= base) { f /= float(base); r += f * float(i % base); }
    return r;
}

void DestroyHandoff(int k) {
    if (k == kHandoff8) return;   // (the device's own passes, which go with it)
    State::HandoffPasses& h = S.handoff[k];
    for (VkPipeline p : {h.final, h.tracedFinal, h.composite, h.present}) if (p) vkDestroyPipeline(S.device, p, nullptr);
    for (VkRenderPass p : {h.pass, h.ldrPass, h.presentPass}) if (p) vkDestroyRenderPass(S.device, p, nullptr);
    h = State::HandoffPasses{};
}

// The passes ending in the shared colour image in handoff format k, made the first time a view asks for it: the last pass (without post
// effects), the step before the last one into a 16-bit float picture, and the last step. The last pass and the last step dither by the
// format's step (specialization constants 0 and 1, see dither.glsl).
bool EnsureHandoff(int k, std::string& err) {
    State::HandoffPasses& h = S.handoff[k];
    if (h.present) return true;
    const HandoffFormat& f = kHandoffFormats[k];
    const float steps[2] = {f.ditherColour, f.ditherAlpha};
    const VkSpecializationMapEntry entries[2] = {{0, 0, sizeof(float)}, {1, sizeof(float), sizeof(float)}};
    const VkSpecializationInfo dither{2, entries, sizeof steps, steps};
    const VkImageLayout readable = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (!MakePass({{f.vk, VK_IMAGE_LAYOUT_GENERAL}, {kFormats[1], VK_IMAGE_LAYOUT_GENERAL}}, {}, h.pass, err) || !MakePass({{VK_FORMAT_R16G16B16A16_SFLOAT, readable}}, {}, h.ldrPass, err) ||
        !MakePass({{f.vk, VK_IMAGE_LAYOUT_GENERAL}}, {}, h.presentPass, err) ||
        !BuildPipeline({Code(k_fullscreen_vert), Code(k_final_frag), S.postPipelineLayout, h.pass, false, 2, DepthNone, false, &h.final, false, &dither}, err) ||
        (S.rays && !BuildPipeline({Code(k_fullscreen_vert), Code(k_final_rt_frag), S.rayPipelineLayout, h.pass, false, 2, DepthNone, false, &h.tracedFinal, false, &dither}, err)) ||
        !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_composite_frag), S.fxPipelineLayout, h.ldrPass, false, 1, DepthNone, false, &h.composite}, err) ||
        !BuildPipeline({Code(k_fullscreen_vert), Code(k_fx_present_frag), S.fxPipelineLayout, h.presentPass, false, 1, DepthNone, false, &h.present, false, &dither}, err)) {
        DestroyHandoff(k);
        return false;
    }
    return true;
}

// Whether the shared colour image can be made in handoff format k here (8 bits always can). Vulkan draws into it, reads it and exports
// its memory (shared memory) or copies it out (host copy); OpenGL makes a texture of that format. Asked once; a format that still
// fails when a target is made is marked as not taken too (GetTarget).
bool HandoffSupported(int k, std::string& why) {
    why.clear();
    if (k == kHandoff8 || k == kHandoffDither8) return true;
    if (S.handoffSupport[k]) { why = S.handoffWhy[k]; return S.handoffSupport[k] > 0; }
    const HandoffFormat& f = kHandoffFormats[k];
    const bool hostCopy = UseHostCopy();
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | (hostCopy ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    if (hostCopy) {
        const auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceImageFormatProperties>(vkGetInstanceProcAddr_(S.instance, "vkGetPhysicalDeviceImageFormatProperties"));
        VkImageFormatProperties p{};
        if (!get || get(S.physical, f.vk, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &p) != VK_SUCCESS) why = "Vulkan cannot draw into it and copy it out";
    } else {
        const auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceImageFormatProperties2>(vkGetInstanceProcAddr_(S.instance, "vkGetPhysicalDeviceImageFormatProperties2"));
        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &external};
        info.format = f.vk; info.type = VK_IMAGE_TYPE_2D; info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage;
        VkExternalImageFormatProperties shared{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 props{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &shared};
        if (!get) why = "Vulkan cannot say whether it shares it (no vkGetPhysicalDeviceImageFormatProperties2)";
        else if (get(S.physical, &info, &props) != VK_SUCCESS) why = "Vulkan cannot draw into it and share it";
        else if (!(shared.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)) why = "Vulkan cannot export its memory";
    }
    if (why.empty()) {   // OpenGL: 16-bit float textures from 3.0 (before it, ARB_texture_float with half floats); 10 bits from 1.1
        while (glGetError() != GL_NO_ERROR) {}
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if (glGetError() != GL_NO_ERROR) major = minor = 0;   // (no such query before 3.0)
        const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        auto has = [&](const char* e) { return extensions && std::strstr(extensions, e); };
        if (k == kHandoffHalf && major < 3 && !(has("GL_ARB_texture_float") && has("GL_ARB_half_float_pixel"))) why = "OpenGL has no 16-bit float textures";
        typedef void(APIENTRY * QueryFormat)(GLenum, GLenum, GLenum, GLsizei, GLint*);   // OpenGL 4.3, ARB_internalformat_query2
        const intptr_t entry = reinterpret_cast<intptr_t>(wglGetProcAddress("glGetInternalformativ"));
        if (why.empty() && (major > 4 || (major == 4 && minor >= 3) || has("GL_ARB_internalformat_query2")) && (entry < -1 || entry > 3)) {
            GLint supported = GL_TRUE;
            reinterpret_cast<QueryFormat>(entry)(GL_TEXTURE_2D, f.gl, GL_INTERNALFORMAT_SUPPORTED, 1, &supported);
            if (glGetError() == GL_NO_ERROR && supported == GL_FALSE) why = "OpenGL does not make textures of it";
        }
        while (glGetError() != GL_NO_ERROR) {}
    }
    S.handoffSupport[k] = why.empty() ? 1 : -1;
    S.handoffWhy[k] = why;
    Trace(std::string("colour handoff: ") + f.name + (why.empty() ? " can be used" : " cannot be used, " + why));
    return why.empty();
}

// The handoff format for a view's setting (ViewFrame::colourPrecision), and why (S.handoffNote). Automatic: 16-bit float where the picture
// stays in video memory (a few more bytes a pixel, read and written on the card), 8-bit dithered on the host copy path (16-bit float adds
// half again to what goes through system memory each frame, and on the host's 8-bit framebuffer it shows what the dithered 8 bits show).
int ChooseHandoff(int setting) {
    const bool hostCopy = UseHostCopy();
    int k = kHandoff8;
    std::string how;
    if (setting == 1) { k = hostCopy ? kHandoffDither8 : kHandoffHalf; how = hostCopy ? "automatic: the host copy path, the same bytes as before" : "automatic: the picture stays in video memory"; }
    else if (setting == 2) k = kHandoffDither8;
    else if (setting == 3) k = kHandoff10;
    else if (setting == 4) k = kHandoffHalf;
    std::string why;
    if (!HandoffSupported(k, why)) { how = std::string(kHandoffFormats[k].name) + " cannot be used: " + why; k = kHandoffDither8; }
    S.handoffNote = std::string(kHandoffFormats[k].name) + (how.empty() ? "" : " (" + how + ")");
    return k;
}

// One target per (context, size): several viewports of different sizes keep their images instead of rebuilding each redraw. Another colour
// precision (handoff format) makes the size's target again.
Target* GetTarget(int w, int h, int handoff, std::string& err) {
    const HGLRC ctx = wglGetCurrentContext();
    for (size_t i = 0; i < S.targets.size(); ++i) {
        Target& t = *S.targets[i];
        if (t.context != ctx || t.w != w || t.h != h) continue;
        if (t.handoff == handoff) return &t;
        Trace(std::string("colour handoff: ") + kHandoffFormats[t.handoff].name + " -> " + kHandoffFormats[handoff].name + ", the images are made again");
        DestroyTarget(t);   // (the views' averages start over)
        S.targets.erase(S.targets.begin() + ptrdiff_t(i));
        break;
    }
    while (S.targets.size() >= 8) {   // drop the least recently used one (an old size from resizing)
        size_t old = 0;
        for (size_t i = 1; i < S.targets.size(); ++i) if (S.targets[i]->lastUse < S.targets[old]->lastUse) old = i;
        DestroyTarget(*S.targets[old]);
        S.targets.erase(S.targets.begin() + old);
    }
    auto t = std::make_unique<Target>();
    t->context = ctx; t->w = w; t->h = h; t->handoff = handoff;
    auto build = [&]() -> bool {
        if (!EnsureHandoff(handoff, err)) return false;
        for (int i = 0; i < 2; ++i) if (!BuildImage(*t, i, err)) return false;
        const uint32_t uw = uint32_t(w), uh = uint32_t(h);
        const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
        if (!MakeImage(t->depth, uw, uh, 1, kDepthFormat, err) || !MakeImage(t->occlusion, uw, uh, 1, VK_FORMAT_R8G8B8A8_UNORM, err) || !MakeImage(t->blurred, uw, uh, 1, VK_FORMAT_R8G8B8A8_UNORM, err) ||
            !MakeImage(t->lit, uw, uh, 1, half, err) || !MakeImage(t->reflect, uw, uh, 1, half, err) || !MakeImage(t->normals, uw, uh, 1, half, err) || !MakeImage(t->hostDepth, uw, uh, 1, VK_FORMAT_R32_SFLOAT, err)) return false;
        if (!MakeFramebuffer(S.depthPass, {t->depth.view}, uw, uh, t->fbDepth, err) || !MakeFramebuffer(S.occlusionPass, {t->occlusion.view}, uw, uh, t->fbOcclusion, err) ||
            !MakeFramebuffer(S.occlusionPass, {t->blurred.view}, uw, uh, t->fbBlur, err) ||
            !MakeFramebuffer(S.meshPass, {t->lit.view, t->reflect.view, t->normals.view, t->hostDepth.view, t->depth.view}, uw, uh, t->fbMesh, err) ||
            !MakeFramebuffer(S.handoff[t->handoff].pass, {t->img[0].view, t->img[1].view}, uw, uh, t->framebuffer, err)) return false;
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = S.pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
        VKCHECK(vkAllocateCommandBuffers(S.device, &ca, &t->cmd));
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT};
        VKCHECK(vkCreateFence(S.device, &fc, nullptr, &t->fence));
        const LightBlock empty{};
        if (!Fill(t->lightBuffer, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &empty, sizeof empty, err)) return false;
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.lightLayout;
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t->lightSet));
        const VkDescriptorBufferInfo info{t->lightBuffer.buffer, 0, sizeof(LightBlock)};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = t->lightSet; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; write.pBufferInfo = &info;
        vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
        Sampled(t->lightSet, 4, S.shadowSampler, S.shadowMaps.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        Sampled(t->lightSet, 14, S.shadowSampler, S.pointShadowMaps.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        da.pSetLayouts = &S.postLayout;
        VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t->postSet));
        const VkImageView views[6] = {t->depth.view, t->occlusion.view, t->lit.view, t->reflect.view, t->normals.view, t->hostDepth.view};
        for (uint32_t i = 0; i < 6; ++i) Sampled(t->postSet, i, S.pointSampler, views[i], i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (S.rays) {
            const uint32_t hw = (std::max)(uw / 2, 1u), hh = (std::max)(uh / 2, 1u);
            if (!MakeImage(t->bounce, hw, hh, 1, half, err) || !MakeImage(t->bounceTemp, hw, hh, 1, half, err) ||
                !MakeFramebuffer(S.bouncePass, {t->bounce.view}, hw, hh, t->fbBounce, err) || !MakeFramebuffer(S.bouncePass, {t->bounceTemp.view}, hw, hh, t->fbBounceTemp, err)) return false;
            da.pSetLayouts = &S.postLayout;
            for (int pass = 0; pass < 2; ++pass) {
                VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t->blurSet[pass]));
                for (uint32_t i = 0; i < 6; ++i)
                    Sampled(t->blurSet[pass], i, S.pointSampler, i == 1 ? (pass ? t->bounceTemp.view : t->bounce.view) : views[i], i ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            }
            da.pSetLayouts = &S.rayLayout;
            VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t->raySet));
        }
        if (!UseGlSemaphores()) return true;   // (CPU ordering: no semaphores are made)
        return BuildSemaphore(t->vkDone, t->glVkDone, err) && BuildSemaphore(t->glDone, t->glGlDone, err);
    };
    if (!build()) {
        DestroyTarget(*t);
        if (handoff != kHandoff10 && handoff != kHandoffHalf) return nullptr;
        S.handoffSupport[handoff] = -1;   // not taken after all: 8-bit dithered from now on
        S.handoffWhy[handoff] = err;
        S.handoffNote = std::string(kHandoffFormats[kHandoffDither8].name) + " (" + kHandoffFormats[handoff].name + " cannot be used: " + err + ")";
        Trace("colour handoff: " + S.handoffNote);
        err.clear();
        return GetTarget(w, h, kHandoffDither8, err);
    }
    S.targets.push_back(std::move(t));
    return S.targets.back().get();
}

GLuint CompositeProgram(std::string& err) {
    const HGLRC ctx = wglGetCurrentContext();
    for (auto& p : S.programs) if (p.first == ctx) return p.second;
    // GLSL 1.20: works in the legacy / compatibility context the host creates. A picture finer than the host's framebuffer is dithered
    // to its steps (uLevels: 255 for 8 bits; 0 not), with a triangular noise fixed to the pixel, as dither.glsl does on the Vulkan side.
    // A coverage under half a step of 8 bits leaves the pixel to the host, as it did when the picture always came in 8 bits.
    const char* vsSrc = "#version 120\nvarying vec2 uv; void main() { uv = gl_Vertex.xy * 0.5 + 0.5; gl_Position = gl_Vertex; }\n";
    const char* fsSrc = "#version 120\nuniform sampler2D uColor; uniform sampler2D uDepth; uniform int uLevels; varying vec2 uv;\n"
                        "vec3 hash(vec2 p) { vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yxz + 33.33); return fract((q.xxy + q.yzz) * q.zyx); }\n"
                        "void main() { vec4 c = texture2D(uColor, uv); if (c.a < 0.5 / 255.0) discard;\n"
                        "    if (uLevels > 0) { vec2 p = floor(gl_FragCoord.xy); c.rgb = clamp(c.rgb + (hash(p) + hash(p + vec2(1913.0, 2731.0)) - 1.0) / float(uLevels), 0.0, 1.0); }\n"
                        "    gl_FragColor = c; gl_FragDepth = texture2D(uDepth, uv).r; }\n";
    GLuint sh[2] = {glCreateShader(GL_VERTEX_SHADER), glCreateShader(GL_FRAGMENT_SHADER)};
    const char* src[2] = {vsSrc, fsSrc};
    const GLuint prog = glCreateProgram();
    for (int i = 0; i < 2; ++i) {
        glShaderSource(sh[i], 1, &src[i], nullptr);
        glCompileShader(sh[i]);
        GLint ok = 0; glGetShaderiv(sh[i], GL_COMPILE_STATUS, &ok);
        if (!ok) { char log[1024] = {}; glGetShaderInfoLog(sh[i], sizeof log, nullptr, log); err = std::string("composite shader: ") + log; return 0; }
        glAttachShader(prog, sh[i]);
    }
    glLinkProgram(prog);
    for (GLuint s : sh) glDeleteShader(s);
    GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { err = "composite program failed to link"; return 0; }
    S.programs.push_back({ctx, prog});
    return prog;
}

// Saves the state the plugin touches and puts it back when it goes out of scope.
struct GlStateGuard {
    GLint program = 0, activeTexture = GL_TEXTURE0, samplers[2] = {0, 0};
    GlStateGuard() {
        glPushAttrib(GL_ALL_ATTRIB_BITS);   // includes the texture bindings of every unit
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int i = 0; i < 2 && glBindSampler; ++i) { glActiveTexture(GL_TEXTURE0 + i); glGetIntegerv(GL_SAMPLER_BINDING, &samplers[i]); glBindSampler(i, 0); }
    }
    ~GlStateGuard() {
        for (int i = 0; i < 2 && glBindSampler; ++i) glBindSampler(i, samplers[i]);
        glUseProgram(program);
        glPopAttrib();
        glActiveTexture(activeTexture);
    }
};

// c = a * b, column major
void Multiply(const float a[16], const float b[16], float c[16]) {
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) { float v = 0; for (int k = 0; k < 4; ++k) v += a[k * 4 + row] * b[col * 4 + k]; c[col * 4 + row] = v; }
}

// Columns of the inverse transpose (up to its scale) of the upper 3x3 of m: the cofactors.
void NormalMatrix(const float m[16], float n[3][4]) {
    const float* c[3] = {m, m + 4, m + 8};
    for (int i = 0; i < 3; ++i) {
        const float* a = c[(i + 1) % 3];
        const float* b = c[(i + 2) % 3];
        n[i][0] = a[1] * b[2] - a[2] * b[1]; n[i][1] = a[2] * b[0] - a[0] * b[2]; n[i][2] = a[0] * b[1] - a[1] * b[0]; n[i][3] = 0;
    }
}

// General 4x4 inverse (cofactors); the layout order does not matter.
bool Inverse(const float m[16], float out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[pivot][c])) pivot = r;
        if (std::fabs(a[pivot][c]) < 1e-30) return false;
        for (int k = 0; k < 8; ++k) std::swap(a[c][k], a[pivot][k]);
        const double d = a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] /= d;
        for (int r = 0; r < 4; ++r) if (r != c) { const double f = a[r][c]; for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) out[r * 4 + c] = float(a[r][c + 4]);
    return true;
}

// Instanced items (DrawItem::instances): their places, or none when they are not known.
const PlaceSet* PlacesOf(const DrawItem& d) {
    if (!d.instances) return nullptr;
    const auto found = S.placeSets.find(d.instances);
    return found == S.placeSets.end() ? nullptr : &found->second;
}
// How many times an item is drawn: once, or at each of its places.
uint32_t Copies(const DrawItem& d) {
    if (!d.instances) return 1;
    const PlaceSet* p = PlacesOf(d);
    return p ? p->count : 0;
}

// The box an item's mesh fills in the item's own space: the mesh's bounds, or the box around all of an instanced item's places (each
// takes the mesh's box to the box around it: its middle placed, its half sides by the absolute values of the matrix), kept until the
// mesh or the places change. False when it has nothing to draw.
bool ItemBox(const DrawItem& d, const Mesh& m, float low[3], float high[3]) {
    if (!d.instances) {
        for (int k = 0; k < 3; ++k) { low[k] = m.low[k]; high[k] = m.high[k]; }
        return true;
    }
    const auto found = S.placeSets.find(d.instances);
    if (found == S.placeSets.end() || !found->second.count) return false;
    PlaceSet& p = found->second;
    PlaceBox& b = p.boxes[d.mesh];
    if (b.mesh != m.version || b.places != p.version) {
        float middle[3], half[3];
        for (int k = 0; k < 3; ++k) { middle[k] = (m.low[k] + m.high[k]) * 0.5f; half[k] = (m.high[k] - m.low[k]) * 0.5f; b.low[k] = 1e30f; b.high[k] = -1e30f; }
        for (uint32_t i = 0; i < p.count; ++i)
            for (int k = 0; k < 3; ++k) {
                const float* row = &p.rows[size_t(i) * 12 + size_t(k) * 4];
                const float c = row[0] * middle[0] + row[1] * middle[1] + row[2] * middle[2] + row[3];
                const float e = std::fabs(row[0]) * half[0] + std::fabs(row[1]) * half[1] + std::fabs(row[2]) * half[2];
                b.low[k] = (std::min)(b.low[k], c - e); b.high[k] = (std::max)(b.high[k], c + e);
            }
        b.mesh = m.version; b.places = p.version;
    }
    for (int k = 0; k < 3; ++k) { low[k] = b.low[k]; high[k] = b.high[k]; }
    return true;
}

// Where an instanced item's places begin among the frame's (the first instance of its draws); 0 for any other item.
uint32_t FirstPlace(const DrawItem& d) {
    if (!d.instances || !S.placeItems) return 0;
    const size_t n = size_t(&d - S.placeItems);
    return n < S.firstPlace.size() ? S.firstPlace[n] : 0;
}

#include "raytrace.inc"
#include "gpu_split.inc"

// ---- shadow cameras (after ISX's): a box around the scene for an infinite light, the cone of a spot, a cube for a point light
void LookAt(const float eye[3], const float forward[3], const float up[3], float m[16]) {
    auto normalise = [](float v[3]) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); for (int k = 0; k < 3 && l > 1e-20f; ++k) v[k] /= l; };
    auto cross = [](const float a[3], const float b[3], float c[3]) { c[0] = a[1] * b[2] - a[2] * b[1]; c[1] = a[2] * b[0] - a[0] * b[2]; c[2] = a[0] * b[1] - a[1] * b[0]; };
    float f[3] = {forward[0], forward[1], forward[2]}, s[3], u[3];
    normalise(f); cross(f, up, s); normalise(s); cross(s, f, u);
    const float out[16] = {s[0], u[0], -f[0], 0, s[1], u[1], -f[1], 0, s[2], u[2], -f[2], 0,
                           -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]), -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]), f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2], 1};
    std::memcpy(m, out, sizeof out);
}
void Orthographic(float half, float nearZ, float farZ, float m[16]) {
    const float out[16] = {1 / half, 0, 0, 0, 0, 1 / half, 0, 0, 0, 0, -2 / (farZ - nearZ), 0, 0, 0, -(farZ + nearZ) / (farZ - nearZ), 1};
    std::memcpy(m, out, sizeof out);
}
void Perspective(float fov, float nearZ, float farZ, float m[16]) {
    const float t = 1.0f / std::tan(fov * 0.5f);
    const float out[16] = {t, 0, 0, 0, 0, t, 0, 0, 0, 0, -(farZ + nearZ) / (farZ - nearZ), -1, 0, 0, -2 * farZ * nearZ / (farZ - nearZ), 0};
    std::memcpy(m, out, sizeof out);
}

constexpr size_t kMaxVolumes = 4, kVolumeVec4 = 12;

// The sphere around everything that is drawn; with `volumes`, around the volume boxes too (the shadow maps must reach through
// them: a point of a volume beyond a map's far plane would count as lit, and its shadows would stop short).
void SceneBounds(const std::vector<DrawItem>& items, float centre[3], float& radius, bool volumes = false) {
    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
    auto add = [&](const float model[16], const float boxLow[3], const float boxHigh[3]) {
        for (int corner = 0; corner < 8; ++corner) {
            const float p[3] = {corner & 1 ? boxHigh[0] : boxLow[0], corner & 2 ? boxHigh[1] : boxLow[1], corner & 4 ? boxHigh[2] : boxLow[2]};
            for (int r = 0; r < 3; ++r) {
                const float w = model[r] * p[0] + model[4 + r] * p[1] + model[8 + r] * p[2] + model[12 + r];
                low[r] = (std::min)(low[r], w); high[r] = (std::max)(high[r], w);
            }
        }
    };
    for (const DrawItem& d : items) {
        const auto m = S.meshes.find(d.mesh);
        float boxLow[3], boxHigh[3];
        if (m == S.meshes.end() || !m->second.indexCount || !ItemBox(d, m->second, boxLow, boxHigh)) continue;
        add(d.model, boxLow, boxHigh);
    }
    if (volumes)
        for (size_t k = 0; k < (std::min)(S.volumes.size(), kMaxVolumes); ++k) add(S.volumes[k].model, S.volumes[k].low, S.volumes[k].high);
    radius = 0;
    for (int r = 0; r < 3; ++r) { centre[r] = low[r] <= high[r] ? (low[r] + high[r]) * 0.5f : 0.0f; if (low[r] <= high[r]) radius += (high[r] - low[r]) * (high[r] - low[r]); }
    radius = (std::max)(std::sqrt(radius) * 0.5f, 1e-3f);
}

struct ShadowPlan { int flat = 0, point = 0; float world[kShadowLayers][16]; };   // layers used of the two arrays   // projection * view of every map, from world space

// The view's block: camera, lights in view space, the maps the first lights cast their shadows into. `all` gets every light
// (the block holds the first kPlainLights of them).
void FillScene(const ViewFrame& f, const std::vector<DrawItem>& items, LightBlock& block, ShadowPlan& plan, std::vector<GpuLight>& all) {
    block = LightBlock{};
    plan.flat = plan.point = 0;
    all.clear();
    std::memcpy(block.projection, f.projection, sizeof block.projection);
    std::memcpy(block.view, f.view, sizeof block.view);
    if (!Inverse(f.projection, block.inverseProjection)) return;   // no lights then: the headlight
    float centre[3], radius;
    SceneBounds(items, centre, radius);
    const int count = int((std::min)(f.lights.size(), size_t(kMaxLights)));
    all.resize(size_t(count));
    block.info[0] = float(f.width); block.info[1] = float(f.height); block.info[2] = float(count);
    block.info[3] = f.projection[15] > 0.5f ? 1.0f : 0.0f;
    block.debug[0] = float(f.debugView > 0 && f.debugView < kDebugViews ? f.debugView : 0);
    const float* v = f.view;
    Inverse(f.view, block.inverseView);
    const bool lit = S.environmentLevels > 0;
    block.environment[0] = lit ? 1.0f : 0.0f; block.environment[1] = f.environmentIntensity; block.environment[2] = f.environmentRotation;
    block.environment[3] = lit ? float(S.environmentLevels - 1) : 0.0f;
    block.exposure[0] = std::pow(2.0f, f.exposure);
    for (int i = 0; i < 9; ++i) for (int k = 0; k < 3; ++k) block.harmonics[i][k] = S.harmonics[i * 3 + k];
    block.exposure[1] = f.backgroundBlur < 0.0f ? 0.0f : f.backgroundBlur > 1.0f ? 1.0f : f.backgroundBlur;
    for (int i = 0; i < count; ++i) {
        const SceneLight& in = f.lights[i];
        GpuLight& out = all[i];
        float length = 0;
        for (int r = 0; r < 3; ++r) {
            out.positionType[r] = v[r] * in.position[0] + v[4 + r] * in.position[1] + v[8 + r] * in.position[2] + v[12 + r];
            out.directionCone[r] = v[r] * in.direction[0] + v[4 + r] * in.direction[1] + v[8 + r] * in.direction[2];
            length += out.directionCone[r] * out.directionCone[r];
            out.color[r] = in.color[r];
        }
        length = std::sqrt(length);
        for (int r = 0; r < 3 && length > 1e-12f; ++r) out.directionCone[r] /= length;
        out.positionType[3] = float(in.type);
        out.directionCone[3] = in.cosHalfCone;
        out.color[3] = -1.0f;
        out.shape[0] = in.physical ? 1.0f : 0.0f; out.shape[1] = in.blend; out.shape[2] = in.spreadTan; out.shape[3] = in.spreadScale;
        for (int r = 0; r < 3; ++r) {
            out.axisU[r] = v[r] * in.axisU[0] + v[4 + r] * in.axisU[1] + v[8 + r] * in.axisU[2];
            out.axisV[r] = v[r] * in.axisV[0] + v[4 + r] * in.axisV[1] + v[8 + r] * in.axisV[2];
        }
        out.axisU[3] = in.radius; out.axisV[3] = in.area;
        if (in.physical && in.ies > 0 && (in.type == 0 || in.type == 2)) {   // a point or spot light has no sides: they carry its IES profile's axes
            for (int r = 0; r < 3; ++r) {
                out.axisU[r] = v[r] * in.axisU[0] + v[4 + r] * in.axisU[1] + v[8 + r] * in.axisU[2];
                out.axisV[r] = v[r] * in.axisV[0] + v[4 + r] * in.axisV[1] + v[8 + r] * in.axisV[2];
            }
            out.axisV[3] = float(in.ies);
        }
        if (!in.physical && in.falloff) {   // a plain light has no sides: they carry its falloff (scene.glsl)
            out.axisU[0] = float(in.falloff); out.axisU[1] = in.falloffStart; out.axisU[2] = in.falloffEnd; out.axisU[3] = in.falloffExponent;
        }
    }
    // what the effects need to know
    block.effects[0] = f.occlusion ? 1.0f : 0.0f; block.effects[1] = f.reflections ? 1.0f : 0.0f;
    block.effects[2] = f.groundShadow ? 1.0f : 0.0f; block.effects[3] = f.groundHeight;
    block.sizes[0] = radius; block.sizes[1] = (std::max)(f.occlusionRadius, 0.0f) * radius; block.sizes[2] = f.occlusionStrength; block.sizes[3] = f.occlusion ? f.occlusionOnDirect : 0.0f;
    block.shadowing[0] = (std::max)(f.shadowSoftness, 0.0f); block.shadowing[1] = f.shadowStrength; block.shadowing[2] = float(kShadowSize);
    block.exposure[2] = f.showBackground && lit && f.projection[15] < 0.5f ? 1.0f : 0.0f;   // an orthographic view has no sky to look at
    // the shadow maps cover the surfaces and the volumes (debug views draw no volumes)
    float shadowCentre[3], shadowRadius = radius;
    std::copy(centre, centre + 3, shadowCentre);
    if (!S.volumes.empty() && !f.debugView) SceneBounds(items, shadowCentre, shadowRadius, true);
    const float reach = shadowRadius * (f.groundShadow ? 2.0f : 1.05f);   // shadows on the ground fall outside the scene itself
    // shadows by rays instead: the shadow casting lights take no maps (and a point light takes no more room than any other)
    const bool traced = S.rays && f.rayShadows;
    if (traced) {
        block.shadowRays[0] = float((std::min)((std::max)(f.rayShadowRays, 1), 16));
        block.shadowRays[1] = std::tan((std::min)((std::max)(f.rayShadowSize, 0.0f), 90.0f) * 0.5f * 3.14159265f / 180.0f);
    }
    int casting = 0, points = 0;   // how many point lights take maps sets the size of theirs
    for (int i = 0; i < count && i < int(f.lights.size()) && casting + points < f.shadowLights && !items.empty() && !traced; ++i) {
        if (f.lights[i].type == 0) { if ((points + 1) * 6 <= kPointLayers) ++points; }
        else if (casting < kFlatLayers) ++casting;
    }
    const float pointSize = float(points > 1 ? kShadowSize / 2 : kShadowSize);
    casting = 0;
    for (int i = 0; i < count && casting < f.shadowLights && !items.empty(); ++i) {
        const SceneLight& in = f.lights[i];
        if (traced) { all[i].color[3] = -2.0f; ++casting; continue; }
        const int layers = in.type == 0 ? 6 : 1;
        if (in.type == 0 ? plan.point + layers > kPointLayers : plan.flat + layers > kFlatLayers) continue;
        const int first = in.type == 0 ? kFlatLayers + plan.point : plan.flat;
        float direction[3] = {in.direction[0], in.direction[1], in.direction[2]};
        const float length = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
        for (int k = 0; k < 3 && length > 1e-12f; ++k) direction[k] /= length;
        float apart = 0;
        for (int k = 0; k < 3; ++k) apart += (in.position[k] - shadowCentre[k]) * (in.position[k] - shadowCentre[k]);
        apart = std::sqrt(apart);
        const float farZ = apart + reach * 1.5f, nearZ = (std::max)((std::max)(apart - reach * 1.5f, farZ * 0.001f), 1e-4f);
        all[i].color[3] = float(first);
        for (int face = 0; face < layers; ++face) {
            float view[16], projection[16], texel = 0, grows = 0;
            const int layer = first + face;
            const float up[3] = {0, 1, 0}, side[3] = {1, 0, 0};
            if (in.type == 0) {
                static const float axes[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                static const float ups[6][3] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
                const float fov = 92.0f * 3.14159265f / 180.0f;
                LookAt(in.position, axes[face], ups[face], view); Perspective(fov, (std::max)(shadowRadius * 0.01f, 1e-4f), farZ, projection);
                texel = 2.0f * std::tan(fov * 0.5f) / pointSize; grows = 1;
            } else if (in.type == 2 || in.type == 3) {   // an area light casts its shadows from its middle, over a wide cone
                const float half = std::acos((std::max)(-1.0f, (std::min)(1.0f, in.cosHalfCone)));
                const float fov = in.type == 3 ? 2.4f : (std::max)(0.35f, (std::min)(2.6f, 2.0f * half + 0.1f));
                LookAt(in.position, direction, std::fabs(direction[1]) > 0.99f ? side : up, view); Perspective(fov, nearZ, farZ, projection);
                texel = 2.0f * std::tan(fov * 0.5f) / kShadowSize; grows = 1;
            } else {
                const float eye[3] = {shadowCentre[0] - direction[0] * reach * 2.0f, shadowCentre[1] - direction[1] * reach * 2.0f, shadowCentre[2] - direction[2] * reach * 2.0f};
                LookAt(eye, direction, std::fabs(direction[1]) > 0.99f ? side : up, view); Orthographic(reach, 0.0f, reach * 4.0f, projection);
                texel = 2.0f * reach / kShadowSize;
            }
            Multiply(projection, view, plan.world[layer]);
            Multiply(plan.world[layer], block.inverseView, block.shadows[layer]);
            block.shadowInfo[layer][0] = texel; block.shadowInfo[layer][1] = grows;
            ++(in.type == 0 ? plan.point : plan.flat);
        }
        ++casting;
    }
    std::copy(all.begin(), all.begin() + (std::min)(count, kPlainLights), block.lights);
}

// More than kPlainLights lights: which of them may reach each tile of the screen, `size` pixels square, into `out`. First the
// number of lights that reach everywhere and their indices, then the first entry and count of each tile's list (row by row, as
// gl_FragCoord.xy / size counts them), then the lists. Infinite lights and those without falloff reach everywhere. Any other
// is left out beyond the distance where it falls below `cut` (ViewFrame::lightCutoff over the exposure; scene.glsl takes that
// much off it, so that it fades to nothing there instead of stopping at an edge), and the box around that sphere, projected,
// gives its tiles. One covering a quarter of the screen or more is listed with those that reach everywhere. The tiles have no
// depth range: a list holds for any point along a pixel's ray (glass, the ground shadow, volumes and the far side of thin
// parts are lit along it too), and nothing waits for the depth pass. On the processor this takes well under a millisecond
// for a thousand lights.
void CullLights(const std::vector<GpuLight>& lights, const float projection[16], int width, int height, int size, float cut, std::vector<uint32_t>& out) {
    const int across = (width + size - 1) / size, down = (height + size - 1) / size, tiles = across * down;
    struct Span { int x0, y0, x1, y1; };
    std::vector<Span> spans(lights.size(), Span{0, 0, -1, -1});
    std::vector<uint32_t> everywhere, counts(size_t(tiles), 0);
    const float* p = projection;
    for (size_t i = 0; i < lights.size(); ++i) {
        const GpuLight& l = lights[i];
        const float level = (std::max)(std::fabs(l.color[0]), (std::max)(std::fabs(l.color[1]), std::fabs(l.color[2])));
        if (level <= 0.0f) continue;   // gives no light
        const int type = int(l.positionType[3] + 0.5f);
        const bool ends = l.shape[0] < 0.5f && l.axisU[0] > 0.5f && (type == 0 || type == 2);   // a plain light with Light Falloff
        if (!ends && (l.shape[0] < 0.5f || (type != 0 && type != 2 && type != 3))) { everywhere.push_back(uint32_t(i)); continue; }
        // (an area light gives at most what a point light of its colour gives from the nearest point of the rectangle, divided by pi)
        float radius = ends ? l.axisU[2] : std::sqrt(level / cut);
        if (type == 3) {
            float half = 0.0f;
            for (int k = 0; k < 3; ++k) half += l.axisU[k] * l.axisU[k] + l.axisV[k] * l.axisV[k];
            radius += std::sqrt(half);
        }
        float low[2] = {1e30f, 1e30f}, high[2] = {-1e30f, -1e30f};
        bool whole = false;   // the box reaches behind the eye: the whole screen
        for (int k = 0; k < 8 && !whole; ++k) {
            const float c[3] = {l.positionType[0] + (k & 1 ? radius : -radius), l.positionType[1] + (k & 2 ? radius : -radius), l.positionType[2] + (k & 4 ? radius : -radius)};
            const float w = p[3] * c[0] + p[7] * c[1] + p[11] * c[2] + p[15];
            if (w <= 1e-6f) { whole = true; break; }
            for (int r = 0; r < 2; ++r) {
                const float at = (p[r] * c[0] + p[4 + r] * c[1] + p[8 + r] * c[2] + p[12 + r]) / w;
                low[r] = (std::min)(low[r], at); high[r] = (std::max)(high[r], at);
            }
        }
        Span s{0, 0, across - 1, down - 1};
        if (!whole) {   // to pixels, a pixel wider, to tiles
            auto tile = [&](float ndc, int pixels, int last) { return int((std::min)((std::max)(std::floor(((ndc * 0.5f + 0.5f) * float(pixels)) / float(size)), -1.0f), float(last + 1))); };
            s.x0 = tile(low[0] - 2.0f / float(width), width, across - 1); s.x1 = tile(high[0] + 2.0f / float(width), width, across - 1);
            s.y0 = tile(low[1] - 2.0f / float(height), height, down - 1); s.y1 = tile(high[1] + 2.0f / float(height), height, down - 1);
            if (s.x1 < 0 || s.y1 < 0 || s.x0 > across - 1 || s.y0 > down - 1) continue;   // off the screen
            s.x0 = (std::max)(s.x0, 0); s.y0 = (std::max)(s.y0, 0); s.x1 = (std::min)(s.x1, across - 1); s.y1 = (std::min)(s.y1, down - 1);
        }
        if (4 * (s.x1 - s.x0 + 1) * (s.y1 - s.y0 + 1) >= tiles) { everywhere.push_back(uint32_t(i)); continue; }
        spans[i] = s;
        for (int y = s.y0; y <= s.y1; ++y)
            for (int x = s.x0; x <= s.x1; ++x) ++counts[size_t(y) * across + x];
    }
    const size_t table = 1 + everywhere.size(), lists = table + 2 * size_t(tiles);
    size_t entries = 0;
    for (uint32_t c : counts) entries += c;
    out.resize(lists + entries);
    out[0] = uint32_t(everywhere.size());
    std::copy(everywhere.begin(), everywhere.end(), out.begin() + 1);
    size_t next = lists;
    for (int t = 0; t < tiles; ++t) {
        out[table + 2 * size_t(t)] = uint32_t(next); out[table + 2 * size_t(t) + 1] = counts[size_t(t)];
        counts[size_t(t)] = uint32_t(next);   // from here on: where the tile's next entry goes
        next += out[table + 2 * size_t(t) + 1];
    }
    for (size_t i = 0; i < lights.size(); ++i) {
        const Span& s = spans[i];
        for (int y = s.y0; y <= s.y1; ++y)
            for (int x = s.x0; x <= s.x1; ++x) out[counts[size_t(y) * across + x]++] = uint32_t(i);
    }
}

// A 64-bit key over the bytes given (8 at a time), for keys that say whether something drawn before is still the same.
struct Hasher {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    void Word(uint64_t w) { h ^= w + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 31; }
    void Add(const void* data, size_t size) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        for (; size >= 8; p += 8, size -= 8) { uint64_t w; std::memcpy(&w, p, 8); Word(w); }
        if (size) { uint64_t w = 0; std::memcpy(&w, p, size); Word(w ^ (uint64_t(size) << 56)); }
    }
    template <class T> void Of(const T& v) { Add(&v, sizeof v); }
};

// What drawing this item into a shadow map layer depends on: everything DrawDepth reads (0: DrawDepth leaves it out).
uint64_t CasterKey(const DrawItem& d) {
    const auto found = S.meshes.find(d.mesh);
    if (found == S.meshes.end() || !found->second.indexCount) return 0;
    const Mesh& m = found->second;
    Hasher k;
    k.Of(d.mesh); k.Of(m.version); k.Of(m.vertexCount); k.Of(m.indexCount); k.Of(m.vertices.buffer); k.Of(m.indices.buffer);
    k.Of(d.firstIndex); k.Of(d.indexCount);
    k.Add(d.model, sizeof d.model);
    if (d.instances) {   // all of an instanced item's places are one caster
        const PlaceSet* p = PlacesOf(d);
        k.Of(d.instances); k.Of(p ? p->version : uint64_t(0));
    }
    if (Masks(d) || Blends(d)) {   // the picture whose alpha cuts it out (or lets light through), and how
        k.Of(d.alphaMode); k.Of(d.alphaMap); k.Of(d.texture); k.Of(d.alphaGrey); k.Of(d.alpha); k.Of(d.alphaCutoff);
        k.Add(d.tile, sizeof d.tile);
        k.Of(S.textureVersion);
    }
    return k.h ? k.h : 1;
}

// What a shadow map layer drawn with `world` (the light's projection * view) from casters with these keys holds (never 0, the key of a
// layer that holds nothing known).
uint64_t ShadowKey(const float world[16], const std::vector<uint64_t>& casters) {
    Hasher k;
    k.Add(world, 16 * sizeof(float));
    for (uint64_t c : casters) if (c) k.Word(c);
    k.Word(casters.size());
    return k.h ? k.h : 1;
}

// Whether an item's mesh, placed by its model, may be seen through `clip` (a matrix from world space to clip space, as drawn: -w to w on
// every axis, as OpenGL's, which mesh.vert turns into Vulkan's depth). Its box (the mesh's bounds) is tested against the six planes:
// it is left out only when all eight corners lie beyond one of them, so a box that is in doubt is kept. False for an item with
// nothing to draw (which the passes leave out anyway).
bool MayShow(const float clip[16], const DrawItem& d) {
    const auto found = S.meshes.find(d.mesh);
    float low[3], high[3];   // (an instanced item: the box around all of its places, tested as one)
    if (found == S.meshes.end() || !found->second.indexCount || !ItemBox(d, found->second, low, high)) return false;
    float to[16];
    Multiply(clip, d.model, to);
    int beyond[6] = {};
    for (int corner = 0; corner < 8; ++corner) {
        const float p[3] = {corner & 1 ? high[0] : low[0], corner & 2 ? high[1] : low[1], corner & 4 ? high[2] : low[2]};
        float c[4];
        for (int r = 0; r < 4; ++r) c[r] = to[r] * p[0] + to[4 + r] * p[1] + to[8 + r] * p[2] + to[12 + r];
        beyond[0] += c[0] < -c[3]; beyond[1] += c[0] > c[3];
        beyond[2] += c[1] < -c[3]; beyond[3] += c[1] > c[3];
        beyond[4] += c[2] < -c[3]; beyond[5] += c[2] > c[3];
    }
    for (int k = 0; k < 6; ++k) if (beyond[k] == 8) return false;
    return true;
}

// Positions only, for the depth passes: one item, with `mvp` taking its mesh to the pass's clip space (with `masked`, the alpha masked
// pipeline is bound and the item's picture cuts it out).
void DepthItem(VkCommandBuffer c, const DrawItem& d, const float mvp[16], bool masked) {
    const auto found = S.meshes.find(d.mesh);
    if (found == S.meshes.end() || !found->second.indexCount || !Copies(d)) return;
    const Mesh& m = found->second;
    const uint32_t count = d.indexCount ? d.indexCount : m.indexCount;
    if (d.firstIndex > m.indexCount || count > m.indexCount - d.firstIndex) return;
    Push pc{};
    std::memcpy(pc.mvp, mvp, sizeof pc.mvp);
    if (masked) {   // the base picture's alpha decides
        const VkDescriptorSet maps = MaterialSet({d.alphaMap ? d.alphaMap : d.texture});
        if (!maps) return;
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &maps, 0, nullptr);
        pc.normal[0][3] = Blends(d) ? -1.0f : d.alphaCutoff; pc.normal[1][3] = d.alpha; pc.normal[2][3] = d.alphaGrey ? 1.0f : 0.0f;
        // (a plain material's alpha picture has its tiling baked in; d.tile is its colour picture's)
        const float whole[4] = {1.0f, 1.0f, 0.0f, 0.0f};
        const float* tile = d.pbr ? d.tile : whole;
        for (int k = 0; k < 3; ++k) pc.normal[0][k] = tile[k];
        pc.normal[1][0] = tile[3];
    }
    vkCmdPushConstants(c, S.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    const VkBuffer both[2] = {m.vertices.buffer, VertexColours(m)};
    const VkDeviceSize zeros[2] = {0, 0};
    vkCmdBindVertexBuffers(c, 0, 2, both, zeros);
    vkCmdBindIndexBuffer(c, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(c, count, Copies(d), d.firstIndex, 0, FirstPlace(d));
}

// `blended`: alpha blended surfaces too (the shadow maps, where they are cut out in part; see depth_mask.frag).
bool AnyMasked(const std::vector<const DrawItem*>& items, bool blended = false) {
    for (const DrawItem* d : items) if (Masks(*d) || (blended && Blends(*d))) return true;
    return false;
}

// Draws the items of a list with `pipeline` (`draw(k)` draws the k-th, if it is one the pass wants): those drawn once, then the
// instanced ones with its instanced version (EnsurePlaced) and the frame's places.
template <class Draw> void DrawBoth(VkCommandBuffer c, VkPipeline pipeline, const std::vector<const DrawItem*>& list, const Draw& draw) {
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    bool placed = false;
    for (size_t k = 0; k < list.size(); ++k) {
        if (list[k]->instances) placed = true;
        else draw(k);
    }
    const auto variant = S.placed.find(pipeline);
    if (!placed || variant == S.placed.end() || !S.placeSet) return;
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, variant->second);
    const bool traced = pipeline == S.rayShadowPipeline || pipeline == S.rayShadowScatterPipeline;   // (their places are at set 3)
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, traced ? S.meshRayLayout : S.layout, traced ? 3 : 2, 1, &S.placeSet, 0, nullptr);
    for (size_t k = 0; k < list.size(); ++k) if (list[k]->instances) draw(k);
}

// The items of a list that are (or, with `masked`, are not) alpha masked, with `pipeline`; `to` takes world space to the pass's clip space.
void DrawDepth(VkCommandBuffer c, const std::vector<const DrawItem*>& items, const float to[16], VkPipeline pipeline, bool masked = false, bool blended = false) {
    DrawBoth(c, pipeline, items, [&](size_t k) {
        const DrawItem* d = items[k];
        if ((Masks(*d) || (blended && Blends(*d))) != masked) return;
        float mvp[16];
        Multiply(to, d->model, mvp);
        DepthItem(c, *d, mvp, masked);
    });
}

void BeginPass(VkCommandBuffer c, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t w, uint32_t h, const VkClearValue* clear, uint32_t clears) {
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = pass; rb.framebuffer = framebuffer; rb.renderArea = {{0, 0}, {w, h}}; rb.clearValueCount = clears; rb.pClearValues = clear;
    vkCmdBeginRenderPass(c, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, float(w), float(h), 0.0f, 1.0f};
    const VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetViewport(c, 0, 1, &vp);
    vkCmdSetScissor(c, 0, 1, &sc);
}

// ---- the FX graph in the viewport (docs/PLAN_FXTREE.md): images and passes for fx_graph.cpp -------------------------------------

void FxPass(Target& t, VkRenderPass render, VkFramebuffer fb, uint32_t pw, uint32_t ph, VkPipeline pipeline, VkDescriptorSet inputs, const FxValues& values) {
    const VkClearValue clear{};
    BeginPass(t.cmd, render, fb, pw, ph, &clear, 1);
    vkCmdBindPipeline(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet sets[2] = {inputs, t.lightSet};
    vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.fxPipelineLayout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(t.cmd, S.fxPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof values, &values);
    vkCmdDraw(t.cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(t.cmd);
}

// what one pass can hold (fx_pixel.frag keeps 16 registers: the inputs, one per node, one for black)
const fx::PlanLimits kFxLimits{4, 11};

FxPictureLoader g_pictureLoader = nullptr;
struct FxImage { Shared img; VkFramebuffer fb{}; VkDescriptorSet set{}; uint32_t w = 0, h = 0; bool own = true; };

// The Backend of the evaluator: images are RGBA16F, an operation is a pass over the full picture. Step 1 knows one program,
// a chain of Exposure and Gamma steps (fx_pixel.frag); anything else is left as the first input (and noted in `note`).
struct FxState : fx::Backend {
    Target* t = nullptr;
    int w = 0, h = 0;
    std::vector<FxImage> images;      // by handle; 0 is the viewport's own picture (not owned)
    std::unique_ptr<fx::Evaluator> evaluator;
    fx::Graph graph;
    fx::Plan plan;
    const fx::Graph* fromGraph = nullptr;
    unsigned long long version = 0;
    float stops = 1e9f, gamma = 1e9f;
    bool failed = false;
    bool flatten = false;             // the result's alpha comes from an extract: shown over black
    bool usesViewport = true;         // false: the plan never reads the viewport picture (the picture then stays as it is)
    std::string note;

    bool AllocSet(VkDescriptorSet& out, VkImageView view) {
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.fxLayout;
        if (vkAllocateDescriptorSets(S.device, &da, &out) != VK_SUCCESS) return false;
        for (uint32_t i = 0; i < kFxInputs; ++i) SetInput(out, i, S.linearClamp, S.textures[0].view);
        SetInput(out, 0, S.linearClamp, view);
        return true;
    }
    void Free(FxImage& im) {
        if (im.fb) vkDestroyFramebuffer(S.device, im.fb, nullptr);
        if (im.set) vkFreeDescriptorSets(S.device, S.descriptors, 1, &im.set);
        if (im.own) DestroyImage(im.img);
        im = FxImage{};
        im.own = false;
    }
    int Create(int iw, int ih) override {
        FxImage im;
        im.w = uint32_t(iw); im.h = uint32_t(ih);
        std::string e;
        if (!MakeImage(im.img, im.w, im.h, 1, VK_FORMAT_R16G16B16A16_SFLOAT, e) || !MakeFramebuffer(S.scatterPass, {im.img.view}, im.w, im.h, im.fb, e) || !AllocSet(im.set, im.img.view)) {
            failed = true;
            note = e.empty() ? "no memory for an FX image" : e;
            Free(im);
            return 0;      // the viewport's picture stands in; Run does nothing once failed
        }
        images.push_back(im);
        return int(images.size()) - 1;
    }
    void Destroy(int i) override { if (i > 0 && i < int(images.size())) Free(images[i]); }
    void Clear(int i, const float c[4]) override {
        if (failed || i <= 0) return;
        VkClearValue clear{};
        for (int k = 0; k < 4; ++k) clear.color.float32[k] = c[k];
        BeginPass(t->cmd, S.scatterPass, images[i].fb, images[i].w, images[i].h, &clear, 1);
        vkCmdEndRenderPass(t->cmd);
    }
    // The program of a run (fx_graph.cpp GpuProgramStep, shaders/fx_pixel.frag): registers 0.. are the inputs, then one per node.
    std::vector<VkDescriptorSet> runSets;      // for runs with several inputs, reused frame after frame
    size_t runCursor = 0;
    uint32_t programAt = 0;                    // vec4s of the buffer used so far this frame
    static constexpr uint32_t kProgramVec4 = 16384;

    int tempImage = 0;                         // between the two passes of a filter
    int displayImage = 0;                      // the tone mapped picture, when the tree works on that
    VkDescriptorSet displaySet{};

    // The pictures of the tree's image clips, by file: a texture each (as stored: display values), an FX image handle each. A file that cannot be read is black.
    std::map<std::string, int> pictures;
    std::vector<Texture> pictureTextures;
    int PictureImage(const std::string& file) {
        const auto found = pictures.find(file);
        if (found != pictures.end()) return found->second;
        std::vector<uint8_t> rgba;
        int pw = 0, ph = 0;
        std::wstring wide;
        for (unsigned char c : file) wide.push_back(wchar_t(c));      // narrowed names are ASCII or the active code page
        {
            const int n = MultiByteToWideChar(CP_ACP, 0, file.c_str(), -1, nullptr, 0);
            if (n > 1) { wide.assign(size_t(n) - 1, L' '); MultiByteToWideChar(CP_ACP, 0, file.c_str(), -1, &wide[0], n); }
        }
        if (!g_pictureLoader || !g_pictureLoader(wide, rgba, pw, ph) || pw <= 0 || ph <= 0 || rgba.size() < size_t(pw) * ph * 4) { rgba.assign(4, 0); rgba[3] = 255; pw = ph = 1; }
        // The picture keeps its own size on the tree's 1920 x 1080 frame, in the bottom left corner (as the FX Viewer shows it); the rest is empty
        // (alpha 0). Inside the picture the alpha is at least 1/255, so an empty pixel can be told from a transparent one (Obey Matte: outside = no mask).
        const int cw = 1920, ch = 1080;
        std::vector<uint8_t> top(size_t(cw) * ch * 4, 0);
        for (int y = 0; y < (std::min)(ph, ch); ++y)
            for (int x = 0; x < (std::min)(pw, cw); ++x) {
                const uint8_t* from = &rgba[(size_t(y) * pw + x) * 4];
                uint8_t* to = &top[(size_t(y) * cw + x) * 4];
                to[0] = from[0]; to[1] = from[1]; to[2] = from[2]; to[3] = (std::max)(from[3], uint8_t(1));
            }
        pw = cw; ph = ch;
        Texture tex;
        Buffer staging;
        std::string e;
        const bool ok = BuildTexture(tex, staging, top.data(), pw, ph, e);
        DestroyBuffer(staging);
        if (!ok) { DestroyTexture(tex); failed = true; note = e.empty() ? "no memory for an FX picture" : e; return pictures[file] = 0; }
        FxImage im;
        im.own = false; im.w = uint32_t(pw); im.h = uint32_t(ph);
        im.img.view = tex.view;
        if (!AllocSet(im.set, tex.view)) { DestroyTexture(tex); failed = true; return pictures[file] = 0; }
        pictureTextures.push_back(tex);
        images.push_back(im);
        return pictures[file] = int(images.size()) - 1;
    }

    // The viewport's picture as it is shown (the tone map of the view), made into an image of its own; 0 when that is not possible.
    int MakeDisplay(float toneMap) {
        if (displayImage <= 0 || displayImage >= int(images.size()) || images[displayImage].w != uint32_t(w) || images[displayImage].h != uint32_t(h)) {
            if (displayImage > 0 && displayImage < int(images.size())) Free(images[displayImage]);
            displayImage = Create(w, h);
            if (failed || displayImage <= 0) return 0;
        }
        if (!displaySet && !AllocSet(displaySet, images[0].img.view)) { failed = true; return 0; }
        SetInput(displaySet, 0, S.linearClamp, images[0].img.view);
        SetInput(displaySet, 5, S.linearClamp, S.hasColourTable ? S.colourTable.view : S.textures[0].view);
        FxValues v{};
        v.p[0][0] = float(w); v.p[0][1] = float(h); v.p[0][2] = toneMap;
        FxPass(*t, S.scatterPass, images[displayImage].fb, uint32_t(w), uint32_t(h), S.fxDisplayPipeline, displaySet, v);
        return displayImage;
    }

    VkDescriptorSet NextRunSet(int first) {
        if (runCursor >= runSets.size()) {
            VkDescriptorSet set{};
            if (!AllocSet(set, images[first].img.view)) { failed = true; note = "no descriptor set for an FX run"; return VK_NULL_HANDLE; }
            runSets.push_back(set);
        }
        return runSets[runCursor++];
    }
    void FilterPass(const fx::FilterPass& f, float sharpen, VkDescriptorSet inputs, int to, bool high = false, float highBias = 0.0f) {
        FxValues v{};
        v.p[0][0] = float(w); v.p[0][1] = float(h); v.p[0][2] = f.dx; v.p[0][3] = f.dy;
        v.p[1][0] = float(f.kind); v.p[1][1] = f.radius; v.p[1][2] = f.sigma; v.p[1][3] = f.stride;
        v.p[2][0] = sharpen; v.p[2][1] = high ? 1.0f : 0.0f; v.p[2][2] = highBias;
        FxPass(*t, S.scatterPass, images[to].fb, uint32_t(w), uint32_t(h), S.fxFilterPipeline, inputs, v);
    }
    void RunDof(const fx::DofParams& d, int in, int out) {
        if (out <= 0) return;
        VkDescriptorSet set = NextRunSet(in);
        if (!set) return;
        SetInput(set, 0, S.linearClamp, images[in].img.view);
        SetInput(set, 2, S.pointSampler, t->depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        FxValues v{};
        v.p[0][0] = float(w); v.p[0][1] = float(h);
        v.p[1][0] = d.nearFocus; v.p[1][1] = d.farFocus; v.p[1][2] = d.strength * (std::max)(float(h) / 1080.0f, 0.5f); v.p[1][3] = d.maxRadius;
        FxPass(*t, S.scatterPass, images[out].fb, uint32_t(w), uint32_t(h), S.fxDofPipeline, set, v);
    }
    void RunFilter(const fx::FilterPlan& plan, int in, int out) {
        if (out <= 0) return;
        if (plan.passes == 0) {            // nothing to do (a sharpen of zero): copy
            fx::FilterPass none;
            FilterPass(none, 0.0f, images[in].set, out);
            return;
        }
        if (plan.passes == 1) { FilterPass(plan.pass[0], 0.0f, images[in].set, out); return; }
        if (tempImage <= 0 || tempImage >= int(images.size()) || images[tempImage].w != uint32_t(w) || images[tempImage].h != uint32_t(h)) {
            if (tempImage > 0 && tempImage < int(images.size())) Free(images[tempImage]);
            tempImage = Create(w, h);
            if (failed || tempImage <= 0) return;
        }
        FilterPass(plan.pass[0], 0.0f, images[in].set, tempImage);
        VkDescriptorSet second = images[tempImage].set;
        if (plan.sharpen != 0.0f) {
            second = NextRunSet(in);
            if (!second) return;
            SetInput(second, 0, S.linearClamp, images[tempImage].img.view);
            SetInput(second, 1, S.linearClamp, images[in].img.view);
        }
        FilterPass(plan.pass[1], plan.sharpen, second, out, plan.high, plan.highBias);
    }

    void Run(const fx::Graph& g, const fx::Operation& op, const std::vector<int>& in, const std::vector<int>& out) override {
        if (failed || out.empty() || out[0] <= 0 || in.empty() || !t->fxProgram.mapped) return;
        if (op.nodes.size() == 1) {
            fx::FilterPlan fp;
            if (fx::GpuFilter(g.nodes[op.nodes[0]], fp)) { RunFilter(fp, in[0], out[0]); return; }
            fx::DofParams dof;
            if (fx::GpuDepthOfField(g.nodes[op.nodes[0]], dof)) { RunDof(dof, in[0], out[0]); return; }
            fx::GeoParams geo;
            if (fx::GpuGeometry(g.nodes[op.nodes[0]], geo) && out[0] > 0) {
                FxValues v{};
                v.p[0][0] = float(w); v.p[0][1] = float(h); v.p[0][2] = float(w) / float(h);
                v.p[1][0] = float(geo.kind);
                for (int r = 0; r < 2; ++r) for (int c = 0; c < 4; ++c) v.p[2 + r][c] = geo.v[r][c];
                for (int c = 0; c < 3; ++c) { v.p[4][c] = geo.fill[c]; v.p[5][c] = geo.v[2][c]; }
                VkDescriptorSet set = images[in[0]].set;
                if (geo.kind >= 5 && in.size() >= 2) {         // bump and turbulence operators read a second picture
                    set = NextRunSet(in[0]);
                    if (!set) return;
                    SetInput(set, 0, S.linearClamp, images[in[0]].img.view);
                    SetInput(set, 1, S.linearClamp, images[in[1]].img.view);
                }
                FxPass(*t, S.scatterPass, images[out[0]].fb, uint32_t(w), uint32_t(h), S.fxGeometryPipeline, set, v);
                return;
            }
        }
        std::vector<float> program(4, 0.0f);       // the first vec4: steps, inputs
        const int nIn = int(op.inputs.size()), count = int(op.nodes.size());
        bool known = nIn <= 6 && nIn + count <= 15;
        auto reg = [&](int node) {
            if (node >= 0) for (int k = 0; k < count; ++k) if (op.nodes[k] == node) return nIn + k;
            for (int i = 0; i < nIn; ++i) if (op.inputs[i] == node) return i;
            return 0;
        };
        int steps = 0;
        for (int k = 0; known && k < count; ++k) {
            float step[4 * 600] = {};
            const int vec4s = fx::GpuProgramStep(g.nodes[op.nodes[k]], step, 600);
            if (vec4s <= 0) { known = false; break; }
            const std::vector<int>& ports = op.nodeInputs[k];
            step[1] = float(nIn + k);
            step[2] = float(ports.size() > 0 ? reg(ports[0]) : 0);
            step[3] = float(ports.size() > 1 ? reg(ports[1]) : 0);
            if (const fx::OpDef* def = fx::FindOp(g.nodes[op.nodes[k]].type)) {      // Obey Matte: the register of the matte + 1, times 100, added to the kind
                if (int(ports.size()) > def->inputs && ports[def->inputs] >= 0) step[0] += (fx::MatteIsAlpha(g, ports[def->inputs]) ? 100000.0f : 0.0f) + 100.0f * float(reg(ports[def->inputs]) + 1);
            }
            if (std::fmod(step[0], 100.0f) == 5.0f && ports.size() > 2 && ports[2] >= 0) step[6] = float(reg(ports[2]) + 1);     // Composite's Matte port: its register + 1 in the settings (0: none)
            program.insert(program.end(), step, step + 4 * vec4s);
            ++steps;
        }
        if (!known) {      // not an operation the viewport can run: the first input stands in
            note = "an FX operation the viewport cannot run yet was left out";
            program.assign(4, 0.0f);
            steps = 0;
        }
        program[0] = float(steps); program[1] = float(nIn);
        const uint32_t vec4s = uint32_t(program.size() / 4);
        if (programAt + vec4s > kProgramVec4) { note = "FX programs too large for one frame"; return; }
        std::memcpy(static_cast<float*>(t->fxProgram.mapped) + 4 * programAt, program.data(), program.size() * sizeof(float));
        VkDescriptorSet inputs = images[in[0]].set;
        if (in.size() > 1) {
            if (runCursor >= runSets.size()) {
                VkDescriptorSet set{};
                if (!AllocSet(set, images[in[0]].img.view)) { failed = true; note = "no descriptor set for an FX run"; return; }
                runSets.push_back(set);
            }
            inputs = runSets[runCursor++];
            for (size_t i = 0; i < in.size() && i < kFxInputs; ++i) SetInput(inputs, uint32_t(i), S.linearClamp, images[in[i]].img.view);
        }
        for (size_t o = 0; o < out.size(); ++o) {
            if (out[o] <= 0) continue;
            FxValues v{};
            v.p[0][0] = float(w); v.p[0][1] = float(h); v.p[0][2] = float(programAt);
            v.p[0][3] = float(known ? reg(op.outputs[o]) : 0);
            FxPass(*t, S.scatterPass, images[out[o]].fb, uint32_t(w), uint32_t(h), S.fxPixelPipeline, inputs, v);
        }
        programAt += vec4s;
    }
    void Shutdown() {
        if (evaluator) evaluator->Trim();
        evaluator.reset();
        for (FxImage& im : images) Free(im);
        images.clear();
        for (VkDescriptorSet set : runSets) vkFreeDescriptorSets(S.device, S.descriptors, 1, &set);
        runSets.clear();
        if (displaySet) vkFreeDescriptorSets(S.device, S.descriptors, 1, &displaySet);
        displaySet = VK_NULL_HANDLE;
        if (!pictureTextures.empty()) Idle();
        for (Texture& tx : pictureTextures) DestroyTexture(tx);
        pictureTextures.clear();
        pictures.clear();
    }
};

void FxDestroy(Target& t) {
    if (!t.fx) return;
    t.fx->Shutdown();
    delete t.fx;
    t.fx = nullptr;
}

// Runs the graph on the finished picture; returns the view of the result (the picture itself when something is wrong).
// The FX programs' buffer, binding 9 of the view's light set. Made before the frame's commands begin: the shading pass has bound the
// light set by the time the FX tree runs, and a set must not change while a command buffer that bound it is being recorded.
bool EnsureFxProgram(Target& t, std::string& err) {
    if (t.fxProgram.mapped) return true;
    std::vector<float> zero(4 * FxState::kProgramVec4, 0.0f);
    if (!Fill(t.fxProgram, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, zero.data(), zero.size() * sizeof(float), err)) return false;
    const VkDescriptorBufferInfo info{t.fxProgram.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = t.lightSet; write.dstBinding = 9; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo = &info;
    vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
    return true;
}

VkImageView FxRun(Target& t, const PostEffects& p, bool& displayReferred) {
    displayReferred = false;
    if (t.fx && (t.fx->w != t.w || t.fx->h != t.h)) FxDestroy(t);
    if (!t.fx) {
        t.fx = new FxState();
        FxState& n = *t.fx;
        n.t = &t; n.w = t.w; n.h = t.h;
        FxImage own;
        own.own = false; own.img = t.hdr; own.fb = VK_NULL_HANDLE; own.w = uint32_t(t.w); own.h = uint32_t(t.h);
        if (!n.AllocSet(own.set, t.hdr.view)) return t.hdr.view;
        n.images.push_back(own);
        n.evaluator.reset(new fx::Evaluator(n));
    }
    FxState& s = *t.fx;
    if (!t.fxProgram.mapped) return t.hdr.view;   // EnsureFxProgram failed before the frame began
    s.runCursor = 0; s.programAt = 0;
    if (p.fxGraph) {       // the caller's graph (the FX Tree): compiled again when its version moves
        if (s.fromGraph != p.fxGraph || s.version != p.fxVersion) {
            s.fromGraph = p.fxGraph; s.version = p.fxVersion; s.stops = s.gamma = 1e9f;
            s.graph = *p.fxGraph;
            s.plan = fx::Compile(s.graph, kFxLimits);
            s.usesViewport = false;
            s.flatten = fx::MatteIsAlpha(s.graph, s.plan.result);
            auto isViewport = [&](int n) { return n >= 0 && s.graph.nodes[n].type == "Viewport"; };
            if (isViewport(s.plan.result)) s.usesViewport = true;
            for (const fx::Operation& op : s.plan.operations) for (int u : op.inputs) if (isViewport(u)) s.usesViewport = true;
        }
        if (!s.usesViewport || !s.plan.error.empty()) return t.hdr.view;    // nothing of the scene reaches the result: do not blank the view
    } else {
        const float stops = p.fxExposure, gamma = p.fxGamma > 0 ? p.fxGamma : 1.0f;
        if (s.fromGraph || stops != s.stops || gamma != s.gamma) {
            s.fromGraph = nullptr; s.stops = stops; s.gamma = gamma;
            s.graph = fx::Graph();
            const int vp = s.graph.Add("Viewport");
            const int e = s.graph.Add("Exposure", {vp}, {{"stops", stops}});
            s.graph.output = s.graph.Add("Gamma", {e}, {{"gamma", gamma}});
            s.plan = fx::Compile(s.graph, kFxLimits);
        }
    }
    std::map<int, int> sources;
    int source = 0;
    if (p.fxGraph && p.fxDisplay) {       // the tree works on the picture as it is shown
        source = s.MakeDisplay(float(p.toneMap == 3 && !S.hasColourTable ? 2 : p.toneMap));
        if (source <= 0) return t.hdr.view;
        displayReferred = true;
    }
    for (size_t i = 0; i < s.graph.nodes.size(); ++i) {
        if (s.graph.nodes[i].type == "Viewport") sources[int(i)] = source;
        else if (s.graph.nodes[i].type == "ImageInput") sources[int(i)] = s.PictureImage(s.graph.nodes[i].file);
    }
    const fx::Result r = s.evaluator->Run(s.graph, s.plan, sources, t.w, t.h);
    if (r.image < 0 || s.failed) return t.hdr.view;
    const VkImageView view = s.images[r.image].img.view;
    s.evaluator->Release(r);
    return view;
}

// The effect passes: from the linear picture to the shared one.
void RecordPost(Target& t, const ViewFrame& f, bool glass) {
    const PostEffects& p = f.post;
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h), bw = (std::max)(w / 2, 1u), bh = (std::max)(h / 2, 1u);
    auto pass = [&](VkRenderPass render, VkFramebuffer fb, uint32_t pw, uint32_t ph, VkPipeline pipeline, VkDescriptorSet inputs, const FxValues& values) {
        FxPass(t, render, fb, pw, ph, pipeline, inputs, values);
    };
    if (f.motionBlur > 0.0f && t.motionSet) {   // motion blur works on the linear picture, which is put back where the rest of the effects expect it
        auto values = [&](float mode) { return FxValues{{{float(w), float(h), mode, 0.0f}, {f.motionBlur, f.motionLongest, float((std::min)((std::max)(f.motionSamples, 4), 48)), -0.5f * f.motionPosition}}}; };
        pass(S.scatterPass, t.fbVelocityH, w, h, S.motionPipeline, t.dilateSetH, values(2.0f));   // the widest velocity near each pixel, so what lies beside a moving object blurs too
        pass(S.scatterPass, t.fbVelocityMax, w, h, S.motionPipeline, t.dilateSetV, values(3.0f));
        const FxValues blur = values(1.0f);
        pass(S.scatterPass, t.fbMotionPic, w, h, S.motionPipeline, t.motionSet, blur);
        const FxValues copy{{{float(w), float(h), 0.0f, 0.0f}}};
        pass(S.scatterPass, t.fbResolve, w, h, S.motionPipeline, t.motionBackSet, copy);
    }
    // the FX graph, when there is one, makes the picture the effects below work on
    bool displayReferred = false;
    const VkImageView picture = (p.fxTest || p.fxGraph) ? FxRun(t, p, displayReferred) : t.hdr.view;
    for (VkDescriptorSet set : {t.halfSet, t.brightSet, t.compositeSet}) SetInput(set, 0, S.linearClamp, picture);
    const bool glow = p.bloom > 0 || p.flare > 0, depth = p.depthOfField > 0 && !(f.projection[15] > 0.5f);   // no depth of field in orthographic views
    if (glow) {
        const FxValues bright{{{float(bw), float(bh), 1.0f / w, 1.0f / h}, {p.bloom > 0 ? p.bloomThreshold : p.flareThreshold, 0, 0, 0}}};
        pass(S.scatterPass, t.fbBright, bw, bh, S.brightPipeline, t.brightSet, bright);
        const float kernel[5] = {6, 10, 14, 18, 22};
        for (int i = 0; i < 5; ++i) {
            const uint32_t lw = (std::max)(bw >> (i + 1), 1u), lh = (std::max)(bh >> (i + 1), 1u);
            const FxValues across{{{float(lw), float(lh), 1, 0}, {kernel[i], 0, 0, 0}}}, down{{{float(lw), float(lh), 0, 1}, {kernel[i], 0, 0, 0}}};
            pass(S.scatterPass, t.fbAcross[i], lw, lh, S.acrossPipeline, t.acrossSet[i], across);
            pass(S.scatterPass, t.fbDown[i], lw, lh, S.acrossPipeline, t.downSet[i], down);
        }
        const FxValues sum{{{float(bw), float(bh), 0, 0}, {p.bloom, p.bloomRadius, 0, 0}, {p.flare, p.flareStreak, float(w) / float(h), 0}}};
        pass(S.scatterPass, t.fbGlow, bw, bh, S.glowPipeline, t.glowSet, sum);
    }
    if (depth) {
        const FxValues half{{{float(bw), float(bh), 1.0f / w, 1.0f / h}}};
        pass(S.scatterPass, t.fbHalf, bw, bh, S.halfPipeline, t.halfSet, half);
    }
    const FxValues composite{{{float(w), float(h), displayReferred ? (t.fx && t.fx->flatten ? 5.0f : 4.0f) : float(p.toneMap == 3 && !S.hasColourTable ? 2 : p.toneMap), glow ? 1.0f : 0.0f},
                              {depth ? p.depthOfField : 0.0f, p.focusDistance, p.bokeh ? 1.0f : 0.0f, p.bokeh ? std::floor(p.bokehBlades + 0.5f) : 0.0f},
                              {p.bokehHighlights, p.colourCorrect ? 1.0f : 0.0f, glass ? 1.0f : 0.0f, p.hue * 3.14159265f / 180.0f},
                              {p.brightness, p.contrast, p.gamma, p.saturation},
                              {p.vibrance, p.temperature, p.tint, 0},
                              {p.gain[0], p.gain[1], p.gain[2], 0}}};
    SetInput(t.compositeSet, 5, S.linearClamp, S.hasColourTable ? S.colourTable.view : S.textures[0].view);
    const State::HandoffPasses& last = S.handoff[t.handoff];
    pass(last.ldrPass, t.fbLdr, w, h, last.composite, t.compositeSet, composite);
    const FxValues present{{{float(w), float(h), p.antiAliasing ? 1.0f : 0.0f, p.chromaticAberration * 0.02f}, {p.vignette, (std::min)(p.vignetteSize, 0.95f), 0, 0}}};
    pass(last.presentPass, t.fbPresent, w, h, last.present, t.presentSet, present);
}

// `source` replaces the post set (the bounce light blurs); `traced` adds the ray tracing set.
void FullScreen(VkCommandBuffer c, const Target& t, VkRenderPass pass, VkFramebuffer framebuffer, VkPipeline pipeline, VkDescriptorSet source = VK_NULL_HANDLE, bool traced = false, bool upperHalf = false) {   // upperHalf: half size, rounded up, in a full size image
    const VkClearValue clear[2] = {};
    const bool halved = pass == S.bouncePass;
    BeginPass(c, pass, framebuffer, uint32_t(upperHalf ? (t.w + 1) / 2 : halved ? (std::max)(t.w / 2, 1) : t.w), uint32_t(upperHalf ? (t.h + 1) / 2 : halved ? (std::max)(t.h / 2, 1) : t.h), clear, pass == S.handoff[t.handoff].pass || pass == S.hdrPass ? 2u : 1u);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet sets[3] = {source ? source : t.postSet, t.lightSet, t.raySet};
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, traced ? S.rayPipelineLayout : S.postPipelineLayout, 0, traced ? 3u : 2u, sets, 0, nullptr);
    vkCmdDraw(c, 3, 1, 0, 0);
    vkCmdEndRenderPass(c);
}

// One pass of the bounce light's denoiser, at the traced light's half resolution, with the post effects' layout and values.
void DenoisePass(VkCommandBuffer c, const Target& t, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t colours, VkPipeline pipeline, VkDescriptorSet inputs, const FxValues& values) {
    const VkClearValue clear[3] = {};
    BeginPass(c, pass, framebuffer, uint32_t((std::max)(t.w / 2, 1)), uint32_t((std::max)(t.h / 2, 1)), clear, colours);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkDescriptorSet sets[2] = {inputs, t.lightSet};
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, S.fxPipelineLayout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(c, S.fxPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof values, &values);
    vkCmdDraw(c, 3, 1, 0, 0);
    vkCmdEndRenderPass(c);
}

// ---- volumes: the boxes (binding 10, rebuilt for each frame as the view moves) and their density grids (binding 11) ----

bool PackVolumeGrids(std::string& err) {
    Idle();
    size_t total = 16;
    for (auto& g : S.volumeGrids) {
        State::VolumeGrid& v = g.second;
        v.offset = uint32_t(total); total += v.data.size();
        v.colourOffset = v.colour.empty() ? 0 : uint32_t(total); total += v.colour.size();
        v.emissionOffset = v.emission.empty() ? 0 : uint32_t(total); total += v.emission.size();
        v.absorbedOffset = v.absorbed.empty() ? 0 : uint32_t(total); total += v.absorbed.size();
    }
    std::vector<float> all(total, 1.0f);
    for (auto& g : S.volumeGrids) {
        const State::VolumeGrid& v = g.second;
        std::memcpy(all.data() + v.offset, v.data.data(), v.data.size() * sizeof(float));
        if (!v.colour.empty()) std::memcpy(all.data() + v.colourOffset, v.colour.data(), v.colour.size() * sizeof(float));
        if (!v.emission.empty()) std::memcpy(all.data() + v.emissionOffset, v.emission.data(), v.emission.size() * sizeof(float));
        if (!v.absorbed.empty()) std::memcpy(all.data() + v.absorbedOffset, v.absorbed.data(), v.absorbed.size() * sizeof(float));
    }
    return Fill(S.volumeData, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, all.data(), all.size() * sizeof(float), err);
}

// Writes this frame's volumes for the view and points the descriptors at them.
bool WriteVolumes(Target& t, const ViewFrame& f, std::string& err) {
    if (!S.volumeData.buffer && !PackVolumeGrids(err)) return false;
    const size_t count = f.debugView ? 0 : (std::min)(S.volumes.size(), kMaxVolumes);   // a debug view shows the surfaces alone
    std::vector<float> header((1 + kMaxVolumes * kVolumeVec4) * 4, 0.0f);
    header[0] = float(count);
    header[1] = float(S.volumeSteps);
    for (size_t k = 0; k < count; ++k) {
        const VolumeItem& v = S.volumes[k];
        float mv[16], local[16], unit[16] = {};
        Multiply(f.view, v.model, mv);
        if (!Inverse(mv, local)) { header[0] = float(k); break; }
        float size[3];
        for (int i = 0; i < 3; ++i) size[i] = (std::max)(v.high[i] - v.low[i], 1e-6f);
        for (int i = 0; i < 3; ++i) { unit[i * 5] = 1.0f / size[i]; unit[12 + i] = -v.low[i] / size[i]; }
        unit[15] = 1.0f;
        float* h = header.data() + (1 + k * kVolumeVec4) * 4;
        Multiply(unit, local, h);   // view space -> the box's unit cube
        h[16] = v.colour[0]; h[17] = v.colour[1]; h[18] = v.colour[2]; h[19] = v.density;
        h[20] = v.emission[0] * v.emissionStrength; h[21] = v.emission[1] * v.emissionStrength; h[22] = v.emission[2] * v.emissionStrength; h[23] = 0.0f;
        const auto grid = S.volumeGrids.find(v.grid);
        h[24] = v.anisotropy;
        if (grid != S.volumeGrids.end()) { h[25] = float(grid->second.offset); h[26] = float(grid->second.nx); h[27] = float(grid->second.ny); h[28] = float(grid->second.nz); }
        else { h[25] = 0.0f; h[26] = h[27] = h[28] = 0.0f; }   // an even density of 1 (the first values of the grid buffer)
        h[29] = size[0]; h[30] = size[1]; h[31] = size[2];
        h[32] = grid != S.volumeGrids.end() ? float(grid->second.colourOffset) : 0.0f;     // 0: the shader's own colour
        h[33] = grid != S.volumeGrids.end() ? float(grid->second.emissionOffset) : 0.0f;
        h[34] = grid != S.volumeGrids.end() ? float(grid->second.absorbedOffset) : 0.0f;
        for (int i = 0; i < 3; ++i) h[44 + i] = v.absorbed[i];
        // Cycles: extinction = density * (colour + max(1 - colour, 0) * max(1 - sqrt(absorption colour), 0)); the second is made here
        for (int i = 0; i < 3; ++i) { h[36 + i] = (std::max)(1.0f - std::sqrt((std::max)(v.absorptionColour[i], 0.0f)), 0.0f); h[40 + i] = v.blackbody[i]; }
    }
    if (!Fill(t.volumeHeader, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, header.data(), header.size() * sizeof(float), err)) return false;
    const VkDescriptorBufferInfo infos[2] = {{t.volumeHeader.buffer, 0, VK_WHOLE_SIZE}, {S.volumeData.buffer, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (int i = 0; i < 2; ++i) {
        writes[i].dstSet = t.lightSet; writes[i].dstBinding = 10 + i; writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[i].pBufferInfo = &infos[i];
    }
    vkUpdateDescriptorSets(S.device, 2, writes, 0, nullptr);
    return true;
}

// ---- GPU timing (XsiVkStats): a timestamp after each pass of a frame, read once the frame's fence has passed ----
constexpr uint32_t kTimestamps = 32;

bool MakeQueries(Target& t) {
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = kTimestamps;
    return vkCreateQueryPool(S.device, &qi, nullptr, &t.queries) == VK_SUCCESS;
}

// The target's fence has passed: the timestamps of its last frame are there to be added up.
void CollectTimes(Target& t) {
    if (t.stamped.empty() || !t.queries) return;
    const uint32_t n = uint32_t(t.stamped.size()) + 1;
    uint64_t ticks[kTimestamps] = {};
    if (S.timing && vkGetQueryPoolResults(S.device, t.queries, 0, n, sizeof ticks, ticks, sizeof ticks[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const uint64_t mask = S.timestampBits >= 64 ? ~0ull : (1ull << S.timestampBits) - 1;
        const double ms = double(S.timestampPeriod) * 1e-6;
        for (uint32_t i = 1; i < n; ++i) {
            State::PassTime& pass = S.passTimes[t.stamped[i - 1]];
            if (!pass.frames) pass.order = int(i);
            pass.ms += double((ticks[i] - ticks[i - 1]) & mask) * ms;
            ++pass.frames;
        }
        S.timedTotal += double((ticks[n - 1] - ticks[0]) & mask) * ms;
        ++S.timedFrames;
    }
    t.stamped.clear();
}

// Temporal anti-aliasing: the shifts go through eight parts of a pixel (Halton 2, 3, as the refinement's); a frame's share of the blend.
constexpr int kTemporalPhases = 8;
constexpr float kTemporalShare = 0.1f;

// What a view's temporal average depends on besides the camera, the lights and the scene, which it follows by itself (it is moved to
// where it is seen now and held to the colours of the frame): a changed setting starts it over.
unsigned long long TemporalSettings(const ViewFrame& f) {
    uint8_t s[sizeof(ViewFrame)];   // its bytes, with those left out cleared
    std::memcpy(s, &f, sizeof s);
    std::memset(s + offsetof(ViewFrame, view), 0, sizeof f.view); std::memset(s + offsetof(ViewFrame, projection), 0, sizeof f.projection);
    std::memset(s + offsetof(ViewFrame, viewLater), 0, sizeof f.viewLater); std::memset(s + offsetof(ViewFrame, lights), 0, sizeof f.lights);
    Hasher k;
    k.Add(s, sizeof s);
    return k.h;
}

// Instanced items: the pipelines that draw meshes, made again the first time a frame has one, each vertex placed by its instance's
// place first (mesh_placed.vert, velocity_placed.vert); by the pipeline each stands in for (DrawBoth).
bool EnsurePlaced(std::string& err) {
    if (!S.placed.empty()) return true;
    const ShaderCode placed = Code(k_mesh_placed_vert);
    //                     vertex shader                fragment shader              layout    pass               vertices colours depth bias        stands in for
    struct Variant { PipelineSpec spec; VkPipeline of; };
    const ShaderCode placedRays = Code(k_mesh_placed_rt_vert);
    const Variant variants[16] = {
        {{placed,     Code(k_mesh_layer_back_frag),     S.layout,        S.layerPass, true, 1, DepthTest, false, nullptr, false, nullptr, true}, S.layerPipeline[0]},
        {{placed,     Code(k_mesh_layer_front_frag),    S.layout,        S.layerPass, true, 1, DepthTest, false, nullptr, false, nullptr, true}, S.layerPipeline[1]},
        {{placedRays, Code(k_mesh_layer_back_rt_frag),  S.meshRayLayout, S.layerPass, true, 1, DepthTest, false, nullptr, false, nullptr, true}, S.rayLayerPipeline[0]},
        {{placedRays, Code(k_mesh_layer_front_rt_frag), S.meshRayLayout, S.layerPass, true, 1, DepthTest, false, nullptr, false, nullptr, true}, S.rayLayerPipeline[1]},
        {{placedRays,                   Code(k_mesh_rt_frag),        S.meshRayLayout, S.meshPass,        true, 4, DepthTest, false, nullptr}, S.rayShadowPipeline},
        {{placedRays,                   Code(k_mesh_rt_frag),        S.meshRayLayout, S.meshScatterPass, true, 7, DepthTest, false, nullptr}, S.rayShadowScatterPipeline},
        {{placed,                       {},                          S.layout, S.depthPass,       true, 0, DepthFarthest, false, nullptr}, S.backPipeline},
        {{placed,                       Code(k_mesh_frag),           S.layout, S.meshScatterPass, true, 7, DepthTest,     false, nullptr}, S.meshScatterPipeline},
        {{placed,                       Code(k_mesh_frag),           S.layout, S.meshPass,        true, 4, DepthTest,     false, nullptr}, S.pipeline},
        {{placed,                       {},                          S.layout, S.depthPass,       true, 0, DepthWrite,    false, nullptr}, S.depthPipeline},
        {{placed,                       {},                          S.layout, S.depthPass,       true, 0, DepthWrite,    true,  nullptr}, S.shadowPipeline},
        {{placed,                       Code(k_depth_mask_frag),     S.layout, S.depthPass,       true, 0, DepthWrite,    false, nullptr}, S.depthMaskPipeline},
        {{placed,                       Code(k_depth_mask_frag),     S.layout, S.depthPass,       true, 0, DepthWrite,    true,  nullptr}, S.shadowMaskPipeline},
        {{placed,                       Code(k_host_depth_frag),     S.layout, S.unshiftedPass,   true, 1, DepthWrite,    false, nullptr}, S.unshiftedPipeline},
        {{placed,                       Code(k_host_depth_mask_frag), S.layout, S.unshiftedPass,  true, 1, DepthWrite,    false, nullptr}, S.unshiftedMaskPipeline},
        {{Code(k_velocity_placed_vert), Code(k_velocity_frag),       S.layout, S.velocityPass,    true, 1, DepthWrite,    false, nullptr, true}, S.velocityPipeline}};
    for (Variant v : variants) {
        if (!v.of) continue;
        VkPipeline made{};
        v.spec.out = &made;
        if (!BuildPipeline(v.spec, err)) {   // (none is in use yet)
            for (const auto& p : S.placed) vkDestroyPipeline(S.device, p.second, nullptr);
            S.placed.clear();
            return false;
        }
        S.placed[v.of] = made;
    }
    return true;
}

bool RenderVulkan(Target& t, const ViewFrame& asked, const std::vector<DrawItem>& items, std::string& err) {
    S.recording = false;
    VKCHECK(vkWaitForFences(S.device, 1, &t.fence, VK_TRUE, 2000000000ull));
    CollectTimes(t);
    FreeRetired(false);   // (before the reset: this target's fence still says its last frame is over)
    VKCHECK(vkResetFences(S.device, 1, &t.fence));
    // a still view takes a new sample each frame: its rays turn, and the picture moves by a part of a pixel
    ViewFrame f = asked;
    const bool refining = asked.refineSamples > 1 && !items.empty();
    // (the bounce light's denoiser keeps what it averaged in the view's history too)
    const bool denoising = asked.denoise && S.rays && !items.empty() && (asked.bounceRays > 0 || asked.skyShadows > 0);
    const bool temporal = asked.temporalAA && !items.empty();
    History* history = nullptr;
    unsigned long long signature = 0;
    int sample = 0;
    if (refining || temporal || denoising) {
        while (t.histories.size() >= 8 && !t.histories.count(asked.viewKey)) {   // views come and go
            auto old = t.histories.begin();
            for (auto it = t.histories.begin(); it != t.histories.end(); ++it) if (it->second.lastUse < old->second.lastUse) old = it;
            vkDeviceWaitIdle(S.device);
            DestroyHistory(old->second);
            t.histories.erase(old);
        }
        history = &t.histories[asked.viewKey];
        history->lastUse = t.lastUse;
    }
    if (refining || temporal) {
        signature = Signature(asked, items);
    }
    if (refining) {
        if (signature != history->signature) history->count = 0;
        sample = (std::min)(history->count, asked.refineSamples - 1);
        if (sample > 0) {
            const float dx = (Spread(sample, 2) - 0.5f) * 2.0f / float(t.w), dy = (Spread(sample, 3) - 0.5f) * 2.0f / float(t.h);
            for (int c = 0; c < 4; ++c) { f.projection[c * 4] += dx * f.projection[c * 4 + 3]; f.projection[c * 4 + 1] += dy * f.projection[c * 4 + 3]; }
        }
    }
    // temporal anti-aliasing: a frame that is not part of a still view's average (the view or the scene moved, or there is no refinement)
    // is shifted by the next of eight parts of a pixel, from the same sequence, and blended into the average after the last pass. A still
    // view's average then starts from that blend, as its first frame: its own shifts take over, without one of these on top.
    const bool taa = temporal && sample == 0;
    float shift[2] = {0.0f, 0.0f};
    if (taa) {
        if (!refining) history->steady = signature == history->signature ? history->steady + 1 : 0;
        history->phase = (history->phase + 1) % kTemporalPhases;
        shift[0] = (Spread(history->phase + 1, 2) - 0.5f) * 2.0f / float(t.w); shift[1] = (Spread(history->phase + 1, 3) - 0.5f) * 2.0f / float(t.h);
        for (int c = 0; c < 4; ++c) { f.projection[c * 4] += shift[0] * f.projection[c * 4 + 3]; f.projection[c * 4 + 1] += shift[1] * f.projection[c * 4 + 3]; }
        f.post.antiAliasing = 0;   // the blend smooths the edges: FXAA would only soften the picture more
    }
    LightBlock lights;
    ShadowPlan plan;
    FillScene(f, items, lights, plan, t.allLights);
    if (!FitPointShadows(plan.point, err)) return false;
    lights.skyInfo[3] = float(sample);
    // lights shadowed by rays (FillScene): while temporal anti-aliasing blends the frames their rays turn from frame to frame (a refined
    // still view's frames turn them already, see noise() in scene.glsl)
    bool rayShadows = false;
    for (const GpuLight& l : t.allLights) rayShadows = rayShadows || l.color[3] < -1.5f;
    if (rayShadows && taa) lights.shadowRays[2] = std::fmod(float(S.frame % 4096u) * 0.7548777f, 1.0f);
    // many lights: all of them in a storage buffer, and when culled, the lists of those that may reach each tile of the screen
    const bool many = t.allLights.size() > size_t(kPlainLights), culled = many && f.lightCulling;
    t.tileLists.assign(1, 0u);
    if (culled) {
        int size = 16;   // (no more than 8192 tiles)
        while (((t.w + size - 1) / size) * ((t.h + size - 1) / size) > 8192) size *= 2;
        const float cut = (std::max)(f.lightCutoff, 1e-6f) / (std::max)(lights.exposure[0], 1.0f);   // (Phong materials take physical lights without the exposure)
        CullLights(t.allLights, lights.projection, t.w, t.h, size, cut, t.tileLists);
        lights.tiling[1] = 1.0f; lights.tiling[2] = float(size); lights.tiling[3] = cut;
    }
    lights.tiling[0] = many ? 1.0f : 0.0f;
    const bool bounce = S.rays && f.bounceRays > 0 && !items.empty(), mirrors = S.rays && f.reflectionRays > 0 && !items.empty();
    const bool skyShadows = S.rays && f.skyShadows > 0 && !items.empty() && S.environmentLevels > 0 && S.skyLampCount > 0;
    const bool around = bounce || skyShadows;   // the pass that traces what surrounds each point
    if (skyShadows) {
        lights.skyInfo[0] = float(S.skyLampCount); lights.skyInfo[1] = S.skyThreshold;
        for (int i = 0; i < S.skyLampCount; ++i) for (int k = 0; k < 8; ++k) lights.skyLamps[2 * i + k / 4][k % 4] = S.skyLamps[i * 8 + k];
        for (int i = 0; i < 9; ++i) for (int k = 0; k < 3; ++k) lights.harmonics[i][k] = S.restHarmonics[i * 3 + k];
    }
    lights.trace[0] = bounce ? 1.0f : 0.0f; lights.trace[1] = mirrors ? 1.0f : 0.0f;
    lights.trace[2] = float((std::min)((std::max)(f.bounceRays, 0), 64)); lights.trace[3] = float((std::min)((std::max)(f.reflectionRays, 0), 64));
    lights.trace2[0] = f.bounceStrength;
    // contact shadows: for the sky's sun (the brightest of the lights made of it, with those right beside it) and the
    // first two lights that cast shadows
    lights.contact[1] = lights.contact[2] = -1.0f;
    if (skyShadows) {
        auto light = [](int i) { const float* c = &S.skyLamps[i * 8 + 4]; return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; };
        int brightest = 0;
        float all = 0.0f, sun = 0.0f, toward[3] = {};
        for (int i = 0; i < S.skyLampCount; ++i) { all += light(i); if (light(i) > light(brightest)) brightest = i; }
        for (int i = 0; i < S.skyLampCount; ++i) {
            const float* d = &S.skyLamps[i * 8];
            const float* b = &S.skyLamps[brightest * 8];
            if (d[0] * b[0] + d[1] * b[1] + d[2] * b[2] < 0.995f) continue;
            sun += light(i);
            for (int k = 0; k < 3; ++k) toward[k] += d[k] * light(i);
        }
        const float length = std::sqrt(toward[0] * toward[0] + toward[1] * toward[1] + toward[2] * toward[2]);
        if (all > 0.0f && length > 0.0f && sun > 0.15f * all) {   // an evenly bright sky has none
            for (int k = 0; k < 3; ++k) lights.sun[k] = toward[k] / length;
            lights.sun[3] = sun / all;
        }
    }
    int contacts = 0;
    for (int i = 0; i < int(lights.info[2]) && contacts < 2; ++i)
        if (t.allLights[i].color[3] >= 0.0f) lights.contact[++contacts] = float(i);
    const bool contact = f.contactShadows != 0 && !items.empty() && (contacts > 0 || lights.sun[3] > 0.0f);
    lights.contact[0] = contact ? 1.0f : 0.0f;
    if (!contact) lights.sun[3] = 0.0f;
    const bool screen = f.occlusion || contact;   // the pass over the depth
    const bool motion = f.motionBlur > 0.0f && !items.empty() && f.projection[15] < 0.5f;   // not in orthographic views (nothing to reproject there)
    const bool post = PostOn(f.post) || refining || motion || taa;   // the average is made of the linear picture
    lights.shadowing[3] = post ? 1.0f : 0.0f;
    // see-through surfaces leave the opaque passes; they are drawn after them
    // (`opaque` casts the shadows, so it holds every opaque item; the camera's passes draw those of `seen` and `seenClear`, the items
    // that may be in view: frustum culling. Ray tracing keeps every item, as reflections and bounce light see what the view does not.)
    std::vector<const DrawItem*> opaque, clear_, seen, seenClear;
    std::vector<uint32_t> seenNumber, seenClearNumber;
    float viewProjection[16];
    Multiply(f.projection, f.view, viewProjection);
    for (size_t i = 0; i < items.size(); ++i) {
        const bool through = !f.debugView && (Blends(items[i]) || (f.refraction && Transmits(items[i])));   // (a debug view draws every surface as opaque)
        (through ? clear_ : opaque).push_back(&items[i]);
        if (!MayShow(viewProjection, items[i])) { ++S.viewCulled; continue; }
        ++S.viewDraws;
        if (items[i].instances) { ++S.placedDraws; S.placedCopies += Copies(items[i]); }
        (through ? seenClear : seen).push_back(&items[i]);
        (through ? seenClearNumber : seenNumber).push_back(uint32_t(i));
    }
    const bool glass = !clear_.empty(), bent = glass && S.rays && f.refractionRays > 0;
    // (2: PBR surfaces among the see-through ones, so the layers are mixed as light and not in screen colours)
    const bool asLight = std::any_of(clear_.begin(), clear_.end(), [](const DrawItem* d) { return d->pbr != 0; });
    lights.trace2[1] = glass ? (asLight ? 2.0f : 1.0f) : 0.0f; lights.trace2[2] = bent ? 1.0f : 0.0f; lights.trace2[3] = float((std::min)((std::max)(f.refractionRays, 0), 16));
    const bool smoothed = mirrors && f.smoothReflections;
    const bool halfMirrored = mirrors && f.halfReflections;
    const bool apart = smoothed || halfMirrored;   // the reflections are traced into an image of their own
    if (apart && !EnsureMirrored(t, err)) return false;
    lights.skyInfo[2] = halfMirrored ? 2.0f : smoothed ? 1.0f : 0.0f;
    // the bounce light's denoiser: each frame's traced light is added to what the view kept (written into its set after the
    // latest), then filtered across the picture. While a still view is refined its average takes over: from the view's second
    // still frame on, the denoised light gives way to the traced light blurred as it is without the denoiser, all of it by
    // the eighth, so the finished average is the same as without the denoiser (`handover`: how far that has gone).
    const bool denoised = denoising && around;
    const float handover = refining ? (std::min)(float(sample) / 8.0f, 1.0f) : 0.0f;
    unsigned long long denoiseKey = 1469598103934665603ull;
    bool continues = false;
    if (denoised) {
        if (!EnsureDenoise(t, *history, err)) return false;
        // what the kept light was traced with; when that changes it starts again (a moved light or object is followed instead)
        const float traced[6] = {f.bounceStrength, f.environmentIntensity, f.environmentRotation, bounce ? 1.0f : 0.0f, skyShadows ? float(S.skyLampCount) : 0.0f, lights.info[3]};
        for (float v : traced) { uint32_t b; std::memcpy(&b, &v, 4); denoiseKey = (denoiseKey ^ b) * 1099511628211ull; }
        continues = history->keptValid && history->keptKey == denoiseKey;
        // the rays turn from frame to frame (a refined still view's frames turn them already, see noise() in scene.glsl)
        lights.denoise[1] = sample > 0 ? 0.0f : std::fmod(float(history->keptFrames % 4096u) * 0.7548777f, 1.0f);
        const int latest = history->keptLatest, next = 1 - latest;
        for (uint32_t i = 0; i < 3; ++i) {
            SetInput(t.denoiseSet[0], 2 + i, S.pointSampler, history->kept[latest][i].view);
            SetInput(t.denoiseSet[1], i, S.pointSampler, history->kept[next][i].view);
        }
        for (int k = 2; k < 4; ++k) SetInput(t.denoiseSet[k], 2, S.pointSampler, history->kept[next][2].view);
    }
    std::memcpy(t.lightBuffer.mapped, &lights, sizeof lights);   // the GPU has finished with this view's last frame
    const bool sky = S.environmentLevels > 0;
    const VkImageLayout readable = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    Sampled(t.lightSet, 1, S.environmentSampler, sky ? S.environment.view : S.black.view, readable);
    Sampled(t.lightSet, 2, S.environmentSampler, sky ? S.background.view : S.black.view, readable);
    Sampled(t.lightSet, 16, S.pointSampler, S.iesCount ? S.iesMap.view : S.textures[0].view, readable);
    Sampled(t.lightSet, 3, S.pointSampler, screen ? t.blurred.view : S.textures[0].view, readable);
    Sampled(t.lightSet, 5, S.environmentSampler, around ? t.bounce.view : S.textures[0].view, readable);
    Sampled(t.lightSet, 8, S.pointSampler, apart ? t.mirrored[smoothed ? 1 : 0].view : S.textures[0].view, readable);
    // the extra material values, one per item, found by the instance index
    std::vector<GpuExtra> extras((std::max)(items.size(), size_t(1)));
    bool scatters = false;
    for (size_t i = 0; i < items.size(); ++i) {
        const DrawItem& d = items[i];
        GpuExtra& e = extras[i];
        for (int k = 0; k < 3; ++k) { e.scatter[k] = d.subsurfaceColor[k]; e.radius[k] = d.subsurfaceRadius[k]; e.emission[k] = d.emission[k]; }
        e.scatter[3] = d.subsurface; e.radius[3] = d.specularBias;
        const bool blends = Blends(d), through = blends || (f.refraction && Transmits(d));
        e.glass[0] = through ? (blends ? 1.0f : d.transmission) : 0.0f;
        e.glass[1] = blends ? (f.refraction && Refracts(d) ? d.ior : 1.0f) : d.ior < 1.0f ? 1.45f : d.ior;
        e.glass[2] = blends ? 2.0f : Masks(d) ? 1.0f : 0.0f; e.glass[3] = d.alphaCutoff;   // alpha mode and cutoff
        e.maps[3] = d.alpha;
        e.coat[0] = d.coat; e.coat[1] = d.coatRoughness; e.coat[2] = d.coatIor; e.coat[3] = d.bumpSlope;
        e.sheen[0] = d.sheen; e.sheen[1] = d.sheenRoughness; e.sheen[2] = d.anisotropy; e.sheen[3] = d.anisotropyRotation;
        for (int k = 0; k < 3; ++k) { e.coatTint[k] = d.coatTint[k]; e.sheenTint[k] = d.sheenTint[k]; }
        e.coatTint[3] = e.sheenTint[3] = 0.0f;
        for (int k = 0; k < 3; ++k) e.edge[k] = d.edgeTint[k];
        e.edge[3] = d.diffuseShare;
        e.sheenTint[3] = float(d.sheenKind);
        std::memcpy(e.toon, d.toon, sizeof e.toon);
        std::memcpy(e.hair, d.hair, sizeof e.hair); std::memcpy(e.hairB, d.hairB, sizeof e.hairB); std::memcpy(e.hairC, d.hairC, sizeof e.hairC);
        std::memcpy(e.behind, d.translucent, sizeof e.behind);
        const bool angled = d.angleMap && S.textures.count(d.angleMap);
        for (int k = 0; k < 4; ++k) { e.angle[k] = angled ? d.angle[k] : 0.0f; e.angleMore[k] = angled ? d.angle[4 + k] : 0.0f; }
        if (!d.pbr) std::memcpy(e.coatTint, d.mirror, sizeof d.mirror);
        if (!d.pbr && d.snow[8] > 0.0f) {   // (the plain materials' use of these: mesh.frag)
            std::memcpy(e.scatter, d.snow, 4 * sizeof(float));
            std::memcpy(e.emission, d.snow + 4, 4 * sizeof(float));
            e.radius[0] = d.snow[8]; e.radius[1] = 1.0f;
        }   // (plain materials have no coat: its tint holds their reflectivity)
        for (int k = 0; k < 3; ++k) e.shade[k] = d.specularShade[k];
        std::memcpy(e.tile, d.tile, sizeof e.tile); std::memcpy(e.tileB, d.tileB, sizeof e.tileB); std::memcpy(e.tileMask, d.tileMask, sizeof e.tileMask);
        const bool layered = d.mask && S.textures.count(d.mask);
        auto upper = [&](uint32_t id) { return layered && id && S.textures.count(id) ? 1.0f : 0.0f; };
        e.layers[0] = layered ? 1.0f : 0.0f; e.layers[1] = upper(d.textureB); e.layers[2] = upper(d.normalB); e.layers[3] = upper(d.roughnessB);
        e.maps[0] = d.aoStrength; e.maps[1] = d.normalScale; e.maps[2] = float(d.packedMaps | (d.alphaGrey ? 8 : 0));
        scatters = scatters || (!through && d.pbr && d.subsurface > 0.0f && (d.subsurfaceRadius[0] > 0.0f || d.subsurfaceRadius[1] > 0.0f || d.subsurfaceRadius[2] > 0.0f));
    }
    if (!WriteVolumes(t, f, err)) return false;
    if (scatters && !EnsureScatter(t, err)) return false;
    if (glass && !EnsureGlass(t, err)) return false;
    SetGlassInputs(t, scatters ? t.scatteredSet : t.postSet, glass);
    if (post) {
        if (!EnsurePost(t, err)) return false;
        if ((f.post.fxTest || f.post.fxGraph) && !EnsureFxProgram(t, err)) return false;
        if (motion && !EnsureMotion(t, err)) return false;
        if (taa && (!EnsureHistory(t, *history, err) || !EnsureTemporal(t, *history, err))) return false;   // (before the frame: new images start cleared)
        SetInput(t.compositeSet, 2, S.pointSampler, t.depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        if (glass) SetInput(t.compositeSet, 3, S.pointSampler, t.glassDepth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
        else SetInput(t.compositeSet, 3, S.pointSampler, S.textures[0].view);
    }
    Sampled(t.lightSet, 7, S.pointSampler, scatters ? t.backDepth.view : S.textures[0].view, scatters ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : readable);
    if (!Fill(t.extras, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, extras.data(), extras.size() * sizeof(GpuExtra), err)) return false;
    const VkDescriptorBufferInfo extraInfo{t.extras.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet extraWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    extraWrite.dstSet = t.lightSet; extraWrite.dstBinding = 6; extraWrite.descriptorCount = 1; extraWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; extraWrite.pBufferInfo = &extraInfo;
    vkUpdateDescriptorSets(S.device, 1, &extraWrite, 0, nullptr);
    // instanced items: the places of each, one after the other with the item's number, read by the instance index from where the item's
    // begin (the first instance of its draws); a frame without one leaves this out
    S.placeItems = items.data();
    S.firstPlace.clear();
    S.placeSet = VK_NULL_HANDLE;
    if (std::any_of(items.begin(), items.end(), [](const DrawItem& d) { return d.instances != 0; })) {
        if (!EnsurePlaced(err)) return false;
        std::vector<GpuPlace> places;
        S.firstPlace.assign(items.size(), 0);
        for (size_t i = 0; i < items.size(); ++i) {
            const PlaceSet* p = PlacesOf(items[i]);
            if (!p || !p->count) continue;
            const size_t first = places.size();
            S.firstPlace[i] = uint32_t(first);
            places.resize(first + p->count);
            for (uint32_t k = 0; k < p->count; ++k) {
                GpuPlace& g = places[first + k];
                std::memcpy(g.rows, &p->rows[size_t(k) * 12], sizeof g.rows);
                std::memcpy(g.later, &(p->later.empty() ? p->rows : p->later)[size_t(k) * 12], sizeof g.later);
                g.item[0] = uint32_t(i);
            }
        }
        if (places.empty()) places.resize(1);   // (the binding holds something)
        if (!t.placeSet) {
            VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            da.descriptorPool = S.descriptors; da.descriptorSetCount = 1; da.pSetLayouts = &S.placeLayout;
            VKCHECK(vkAllocateDescriptorSets(S.device, &da, &t.placeSet));
        }
        if (!Fill(t.places, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, places.data(), places.size() * sizeof(GpuPlace), err)) return false;
        const VkDescriptorBufferInfo placeInfo{t.places.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet placeWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        placeWrite.dstSet = t.placeSet; placeWrite.dstBinding = 0; placeWrite.descriptorCount = 1; placeWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; placeWrite.pBufferInfo = &placeInfo;
        vkUpdateDescriptorSets(S.device, 1, &placeWrite, 0, nullptr);
        S.placeSet = t.placeSet;
    }
    // (a light and an entry as stand-ins when there are few lights: every pass's shaders name both buffers)
    const GpuLight none{};
    if (!Fill(t.manyLights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, many ? t.allLights.data() : &none, (many ? t.allLights.size() : 1) * sizeof(GpuLight), err) ||
        !Fill(t.lightTiles, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, t.tileLists.data(), t.tileLists.size() * sizeof(uint32_t), err)) return false;
    const VkDescriptorBufferInfo manyInfos[2] = {{t.manyLights.buffer, 0, VK_WHOLE_SIZE}, {t.lightTiles.buffer, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet manyWrites[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    for (int i = 0; i < 2; ++i) {
        manyWrites[i].dstSet = t.lightSet; manyWrites[i].dstBinding = 12 + i; manyWrites[i].descriptorCount = 1;
        manyWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; manyWrites[i].pBufferInfo = &manyInfos[i];
    }
    vkUpdateDescriptorSets(S.device, 2, manyWrites, 0, nullptr);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKCHECK(vkBeginCommandBuffer(t.cmd, &bi));
    const std::vector<VkImage> cleared = ClearNewImages(t.cmd);
    const uint64_t uploads = RecordUploads(t.cmd);   // mesh geometry on its way into the card's own memory, before any pass reads it
    S.recording = true;   // images made from here on (the FX tree's, a still view's average) are written by this frame before they are read
    // GPU timing: a timestamp at the start and one after each pass below (each says what ended there)
    const bool timed = S.timing && S.timestampBits > 0 && (t.queries || MakeQueries(t));
    t.stamped.clear();
    if (timed) {
        vkCmdResetQueryPool(t.cmd, t.queries, 0, kTimestamps);
        vkCmdWriteTimestamp(t.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, t.queries, 0);
    }
    if (vkCmdSetCheckpointNV_) vkCmdSetCheckpointNV_(t.cmd, "frame start (mesh uploads, image clears)");
    auto stamp = [&](const char* pass) {
        if (vkCmdSetCheckpointNV_) vkCmdSetCheckpointNV_(t.cmd, pass);   // (pass names are literals: the pointer stays valid)
        if (!timed || t.stamped.size() + 1 >= kTimestamps) return;
        t.stamped.push_back(pass);
        vkCmdWriteTimestamp(t.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, t.queries, uint32_t(t.stamped.size()));
    };
    const uint32_t w = uint32_t(t.w), h = uint32_t(t.h);
    VkClearValue far_{};
    far_.depthStencil.depth = 1.0f;
    bool rays = false;
    stamp("frame start: mesh uploads, image clears");
    if (around || mirrors || bent || rayShadows) {
        if (!PrepareRays(t, items, glass, rays, err)) return false;
        if (!rays) {   // nothing to trace against: the block was already written for rays, so say there are none
            std::memset(static_cast<char*>(t.lightBuffer.mapped) + offsetof(LightBlock, trace), 0, sizeof lights.trace);
            std::memset(static_cast<char*>(t.lightBuffer.mapped) + offsetof(LightBlock, trace2) + 2 * sizeof(float), 0, sizeof(float));
            Sampled(t.lightSet, 5, S.environmentSampler, S.textures[0].view, readable);
            LightBlock* mapped = static_cast<LightBlock*>(t.lightBuffer.mapped);
            mapped->skyInfo[0] = 0.0f;   // and the whole sky lights as one again
            mapped->sun[3] = 0.0f;
            mapped->skyInfo[2] = 0.0f;
            for (int i = 0; i < 9; ++i) for (int k = 0; k < 3; ++k) mapped->harmonics[i][k] = S.harmonics[i * 3 + k];
        }
        stamp("ray tracing structures");
    }
    // shadow maps: a layer is drawn only when its light or a caster in it changed since it was last drawn (by any view); the keys of the
    // layers drawn here are known once this frame is submitted, until then they hold nothing known
    uint64_t drawnKeys[kShadowLayers] = {};
    int drawnLayers = 0;
    // (each layer draws only the casters inside its light's frustum, and its key is made of those alone: an object that moves
    // outside a light's frustum leaves that light's maps as they are)
    std::vector<uint64_t> casterKeys, layerKeys;
    std::vector<const DrawItem*> inLight;
    // (see-through surfaces cast too: alpha blended ones as strongly as they are solid, glass wholly, as Cycles' shadow rays take it)
    std::vector<const DrawItem*> casters(opaque);
    casters.insert(casters.end(), clear_.begin(), clear_.end());
    if (plan.flat + plan.point) { casterKeys.reserve(casters.size()); for (const DrawItem* d : casters) casterKeys.push_back(CasterKey(*d)); }
    for (int i = 0; i < kShadowLayers; ++i) {
        if (i < kFlatLayers ? i >= plan.flat : i - kFlatLayers >= plan.point) continue;
        inLight.clear(); layerKeys.clear();
        for (size_t k = 0; k < casters.size(); ++k) {
            if (!casterKeys[k] || !MayShow(plan.world[i], *casters[k])) continue;
            inLight.push_back(casters[k]);
            layerKeys.push_back(casterKeys[k]);
        }
        const uint64_t key = ShadowKey(plan.world[i], layerKeys);
        if (key == S.shadowKey[i]) { ++S.shadowLayersKept; continue; }
        S.shadowKey[i] = 0;
        drawnKeys[i] = key;
        ++drawnLayers;
        S.shadowDraws += inLight.size();
        S.shadowCulled += casters.size() - inLight.size();
        const uint32_t side = uint32_t(i < kFlatLayers ? kShadowSize : S.pointSize);
        BeginPass(t.cmd, S.depthPass, S.shadowFramebuffer[i], side, side, &far_, 1);
        DrawDepth(t.cmd, inLight, plan.world[i], S.shadowPipeline, false, true);
        if (AnyMasked(inLight, true)) DrawDepth(t.cmd, inLight, plan.world[i], S.shadowMaskPipeline, true, true);
        vkCmdEndRenderPass(t.cmd);
    }
    S.shadowLayersDrawn += uint64_t(drawnLayers);
    if (drawnLayers) stamp("shadow maps");
    // depth only, with the same matrices as the shading pass (projection * (view * model)), so that the depths agree exactly; each
    // item's matrix is made once, for both its draws (a masked one is drawn in the second, by the masked pipeline). `farthest`: the
    // far side (the subsurface pass's back faces), which leaves masked surfaces out.
    std::vector<float> placedMvp;
    auto prepass = [&](VkFramebuffer framebuffer, const std::vector<const DrawItem*>& list, bool farthest = false) {
        VkClearValue start = far_;
        if (farthest) start.depthStencil.depth = 0.0f;
        BeginPass(t.cmd, S.depthPass, framebuffer, w, h, &start, 1);
        placedMvp.resize(list.size() * 16);
        bool masked = false;
        for (size_t k = 0; k < list.size(); ++k) {
            const DrawItem& d = *list[k];
            float modelView[16];
            Multiply(f.view, d.model, modelView);
            Multiply(f.projection, modelView, &placedMvp[k * 16]);
            if (Masks(d)) masked = true;
        }
        DrawBoth(t.cmd, farthest ? S.backPipeline : S.depthPipeline, list, [&](size_t k) { if (!Masks(*list[k])) DepthItem(t.cmd, *list[k], &placedMvp[k * 16], false); });
        if (!farthest && masked)   // alpha masked surfaces cut out by their picture's alpha
            DrawBoth(t.cmd, S.depthMaskPipeline, list, [&](size_t k) { if (Masks(*list[k])) DepthItem(t.cmd, *list[k], &placedMvp[k * 16], true); });
        vkCmdEndRenderPass(t.cmd);
    };
    prepass(t.fbDepth, seen);
    stamp("depth");
    if (motion) {   // how far each pixel moves between now and a little later; the picture is blurred along it in RecordPost
        VkClearValue starts[2] = {};
        starts[1].depthStencil.depth = 1.0f;
        BeginPass(t.cmd, S.velocityPass, t.fbVelocity, w, h, starts, 2);
        DrawBoth(t.cmd, S.velocityPipeline, seen, [&](size_t k) {   // (an instanced item: each instance from its place to its later one)
            const DrawItem& d = *seen[k];
            const auto found = S.meshes.find(d.mesh);
            if (found == S.meshes.end() || !found->second.indexCount || !Copies(d)) return;
            const Mesh& m = found->second;
            const uint32_t count = d.indexCount ? d.indexCount : m.indexCount;
            if (d.firstIndex > m.indexCount || count > m.indexCount - d.firstIndex) return;
            float pc[32], modelView[16];
            Multiply(f.view, d.model, modelView);
            Multiply(f.projection, modelView, pc);
            Multiply(f.viewLater, d.moving ? d.modelLater : d.model, modelView);
            Multiply(f.projection, modelView, pc + 16);
            vkCmdPushConstants(t.cmd, S.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
            // a deforming mesh has its points a little later too; any other mesh gives its own points again (they do not move in it)
            const VkBuffer both[2] = {m.vertices.buffer, m.laterCount == m.vertexCount && m.later.buffer ? m.later.buffer : m.vertices.buffer};
            const VkDeviceSize zeros[2] = {0, 0};
            vkCmdBindVertexBuffers(t.cmd, 0, 2, both, zeros);
            vkCmdBindIndexBuffer(t.cmd, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(t.cmd, count, Copies(d), d.firstIndex, 0, FirstPlace(d));
        });
        vkCmdEndRenderPass(t.cmd);
        stamp("motion vectors");
    }
    if (scatters) {   // the far side of the scattering surfaces
        std::vector<const DrawItem*> skins;
        for (const DrawItem* d : seen) if (d->pbr && d->subsurface > 0.0f) skins.push_back(d);
        prepass(t.fbBack, skins, true);
        stamp("subsurface: far side depth");
    }
    if (screen) {
        FullScreen(t.cmd, t, S.occlusionPass, t.fbOcclusion, S.occlusionPipeline);
        FullScreen(t.cmd, t, S.occlusionPass, t.fbBlur, S.blurPipeline);
        stamp("ambient occlusion, contact shadows");
    }
    if (rays && around && !denoised) {
        FullScreen(t.cmd, t, S.bouncePass, t.fbBounce, S.bouncePipeline, VK_NULL_HANDLE, true);
        FullScreen(t.cmd, t, S.bouncePass, t.fbBounceTemp, S.blurPipeline1, t.blurSet[0]);
        FullScreen(t.cmd, t, S.bouncePass, t.fbBounce, S.blurPipeline2, t.blurSet[1]);
        stamp("bounce light, sky shadows (rays)");
    }
    if (rays && denoised) {   // traced into bounce; over time into the view's next set; across the picture back into bounce
        FullScreen(t.cmd, t, S.bouncePass, t.fbBounce, S.bouncePipeline, VK_NULL_HANDLE, true);
        stamp("bounce light, sky shadows (rays)");
        const bool kept = handover < 1.0f;   // (once a still view's average has taken over, what the view kept stays as it is)
        if (kept) {
            FxValues before{};   // the matrices of the frame that wrote the latest set
            std::memcpy(before.p, history->keptViewProjection, sizeof history->keptViewProjection);
            std::memcpy(before.p[4], history->keptDepthRow, sizeof history->keptDepthRow);
            before.p[5][0] = continues ? 1.0f : 0.0f;
            const int next = 1 - history->keptLatest;
            DenoisePass(t.cmd, t, S.denoiseTimePass, history->fbKept[next], 3, S.denoiseTimePipeline, t.denoiseSet[0], before);
            history->keptLatest = next;
            history->keptValid = true;
            history->keptKey = denoiseKey;
            ++history->keptFrames;
            std::memcpy(history->keptViewProjection, viewProjection, sizeof viewProjection);
            for (int c = 0; c < 4; ++c) history->keptDepthRow[c] = f.view[c * 4 + 2];
        }
        if (handover > 0.0f) {   // the traced light blurred as without the denoiser, what the average takes over to
            FullScreen(t.cmd, t, S.bouncePass, t.fbBounceTemp, S.blurPipeline1, t.blurSet[0]);
            FullScreen(t.cmd, t, S.bouncePass, t.fbBounce, S.blurPipeline2, t.blurSet[1]);
        }
        if (kept) {   // steps of 1, 2, 4 and 8 pixels: the kept light (with the blurred one mixed in) -> bounceTemp -> bounce -> bounceTemp -> bounce
            const struct { int set, out; float step, traced, share; } passes[4] = {{1, 0, 1.0f, handover, 1.0f}, {2, 1, 2.0f, 0.0f, 0.0f}, {3, 0, 4.0f, 0.0f, 0.0f}, {2, 1, 8.0f, 0.0f, 0.0f}};
            for (const auto& p : passes) {
                const FxValues values{{{p.step, p.traced, 1.0f - handover, p.share}}};
                DenoisePass(t.cmd, t, S.denoiseSpacePass, t.fbSpread[p.out], 2, S.denoiseSpacePipeline, t.denoiseSet[p.set], values);
            }
        }
        stamp("bounce light denoiser");
    }
    if (!(rays && denoised)) {   // a frame of this view without the denoiser: what it kept is out of date
        const auto found = t.histories.find(asked.viewKey);
        if (found != t.histories.end()) found->second.keptValid = false;
    }
    VkClearValue clear[8] = {};
    clear[3].color.float32[0] = 1.0f;   // far depth for the host
    clear[7].depthStencil.depth = 1.0f;
    // the meshes of a list, with their materials; `numbers` are their places among all items (for the extra values). With lights
    // shadowed by rays the shading pipelines trace them, with the ray tracing set as well.
    const bool shadowRays = rays && rayShadows;
    const VkPipelineLayout shading = shadowRays ? S.meshRayLayout : S.layout;
    auto shade = [&](const std::vector<const DrawItem*>& list, const std::vector<uint32_t>& numbers, VkPipeline pipeline) {
        vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shading, 1, 1, &t.lightSet, 0, nullptr);
        if (shadowRays) vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shading, 2, 1, &t.raySet, 0, nullptr);
        DrawBoth(t.cmd, pipeline, list, [&](size_t k) {   // (an instanced item's number comes with its places)
            const DrawItem& d = *list[k];
            const auto found = S.meshes.find(d.mesh);
            if (found == S.meshes.end() || !found->second.indexCount || !Copies(d)) return;
            const Mesh& m = found->second;
            Push pc{};
            float modelView[16];
            Multiply(f.view, d.model, modelView);
            Multiply(f.projection, modelView, pc.mvp);
            NormalMatrix(modelView, pc.normal);
            std::memcpy(pc.color, d.color, sizeof pc.color);
            const uint32_t count = d.indexCount ? d.indexCount : m.indexCount;
            if (d.firstIndex > m.indexCount || count > m.indexCount - d.firstIndex) return;
            const bool bumped = d.normalMap && S.textures.count(d.normalMap) && (d.pbr || d.color[3] > 0.5f);
            const VkDescriptorSet maps = MaterialSet({d.texture, d.normalMap, d.specularMap, d.roughnessMap, d.metallicMap, d.aoMap, d.heightMap, d.emissiveMap, d.alphaMap ? d.alphaMap : d.texture,
                                                       d.mask, d.textureB, d.normalB, d.roughnessB, d.angleMap});
            if (!maps) return;
            vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shading, 0, 1, &maps, 0, nullptr);
            if (d.pbr) {
                const bool deep = d.heightMap && S.textures.count(d.heightMap);
                pc.color[3] = -(1.0f + (bumped ? 1.0f : 0.0f) + ((f.invertNormalY != 0) != (d.invertGreen != 0) ? 2.0f : 0.0f) + (deep ? 4.0f : 0.0f));
                pc.normal[0][3] = d.roughness; pc.normal[1][3] = d.metallic; pc.normal[2][3] = d.heightScale;
            } else {
                const float mode = d.color[3] <= 0.5f ? 0.0f : !bumped ? 1.0f : !d.bakedNormals && (f.invertNormalY != 0) != (d.invertGreen != 0) ? 3.0f : 2.0f;
                const float exponent = d.shininess < 0.0f ? 0.0f : d.shininess > 1000.0f ? 1000.0f : std::floor(d.shininess);
                pc.color[3] = mode + 4.0f * exponent;
                for (int c = 0; c < 3; ++c) pc.normal[c][3] = d.specular[c];
            }
            vkCmdPushConstants(t.cmd, shading, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            const VkDeviceSize zero = 0;
            const VkBuffer both[2] = {m.vertices.buffer, VertexColours(m)};
            const VkDeviceSize zeros[2] = {0, 0};
            vkCmdBindVertexBuffers(t.cmd, 0, 2, both, zeros);
            vkCmdBindIndexBuffer(t.cmd, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(t.cmd, count, Copies(d), d.firstIndex, 0, d.instances ? FirstPlace(d) : numbers[k]);
        });
    };
    if (scatters) {
        BeginPass(t.cmd, S.meshScatterPass, t.fbMeshScatter, w, h, clear, 8);
    } else {
        clear[4].depthStencil.depth = 1.0f;
        BeginPass(t.cmd, S.meshPass, t.fbMesh, w, h, clear, 5);
    }
    shade(seen, seenNumber, scatters ? (shadowRays ? S.rayShadowScatterPipeline : S.meshScatterPipeline) : (shadowRays ? S.rayShadowPipeline : S.pipeline));
    vkCmdEndRenderPass(t.cmd);
    stamp(shadowRays ? "shading, shadows by rays" : "shading");
    if (scatters) { FullScreen(t.cmd, t, S.scatterPass, t.fbScatter, S.scatterPipeline, t.scatterSet); stamp("subsurface scattering"); }
    if (glass) {
        prepass(t.fbGlassDepth, seenClear);
        VkClearValue empty[8] = {};
        empty[3].color.float32[0] = 1.0f;
        empty[7].depthStencil.depth = 1.0f;
        BeginPass(t.cmd, S.meshScatterPass, t.fbGlass, w, h, empty, 8);
        shade(seenClear, seenClearNumber, shadowRays ? S.rayShadowScatterPipeline : S.meshScatterPipeline);
        vkCmdEndRenderPass(t.cmd);
        // the alpha blended surfaces behind those, the farthest first (by their boxes' middles), their insides before their outsides
        std::vector<std::pair<float, size_t>> order;
        for (size_t k = 0; k < seenClear.size(); ++k) {
            const DrawItem& d = *seenClear[k];
            const auto found = S.meshes.find(d.mesh);
            float low[3], high[3], modelView[16];
            if (!Blends(d) || (f.refraction && Refracts(d)) || found == S.meshes.end() || !ItemBox(d, found->second, low, high)) continue;
            Multiply(f.view, d.model, modelView);
            float z = modelView[14];
            for (int a = 0; a < 3; ++a) z += modelView[a * 4 + 2] * 0.5f * (low[a] + high[a]);
            order.push_back({z, k});
        }
        std::sort(order.begin(), order.end());
        VkClearValue bare[2] = {};
        BeginPass(t.cmd, S.layerPass, t.fbLayers, w, h, bare, 2);
        for (const auto& o : order) {
            const std::vector<const DrawItem*> one{seenClear[o.second]};
            const std::vector<uint32_t> number{seenClearNumber[o.second]};
            for (int side = 0; side < 2; ++side) shade(one, number, shadowRays ? S.rayLayerPipeline[side] : S.layerPipeline[side]);
        }
        vkCmdEndRenderPass(t.cmd);
        stamp("see-through surfaces");
    }
    const VkDescriptorSet finished = scatters ? t.scatteredSet : VK_NULL_HANDLE;
    // (the ground shadow and the volumes find the shadows of lights shadowed by rays by rays too)
    const bool traced = rays && (mirrors || bent || (shadowRays && (f.groundShadow || !S.volumes.empty())));
    if (rays && apart) {   // traced into an image, then (smoothed) filtered: 0 -> 1 -> 0 -> 1
        FullScreen(t.cmd, t, S.scatterPass, t.fbMirrored[0], S.reflectPipeline, finished, true, halfMirrored);
        for (int i = 0; smoothed && i < 3; ++i) FullScreen(t.cmd, t, S.scatterPass, t.fbMirrored[(i + 1) & 1], S.smoothPipeline[i], t.mirroredSet[i & 1], false, halfMirrored);
        stamp(halfMirrored ? "traced reflections at half resolution" : "traced reflections, smoothing");
    }
    const State::HandoffPasses& last = S.handoff[t.handoff];
    FullScreen(t.cmd, t, post ? S.hdrPass : last.pass, post ? t.fbHdr : t.framebuffer, traced ? (post ? S.tracedFinalHdrPipeline : last.tracedFinal) : (post ? S.finalHdrPipeline : last.final), finished, traced);
    stamp(traced ? "last pass: traced reflections, refraction, background, volumes" : "last pass: reflections, background, volumes");
    if (taa) {   // the host draws its overlays (wireframe, selection) against the depth it is given: shifted, they would shimmer along every edge
        VkClearValue start[2] = {};
        start[0].color.float32[0] = 1.0f;   // far for the host
        start[1].depthStencil.depth = 1.0f;
        BeginPass(t.cmd, S.unshiftedPass, t.fbUnshifted, w, h, start, 2);
        std::vector<const DrawItem*> all(seen);   // (the nearest of both, as the last pass writes it)
        all.insert(all.end(), seenClear.begin(), seenClear.end());
        for (int masked = 0; masked < 2; ++masked) {
            if (masked && !AnyMasked(all)) break;
            DrawBoth(t.cmd, masked ? S.unshiftedMaskPipeline : S.unshiftedPipeline, all, [&](size_t k) {
                const DrawItem* d = all[k];
                if (Masks(*d) != (masked != 0)) return;
                float modelView[16], mvp[16];
                Multiply(asked.view, d->model, modelView);
                Multiply(asked.projection, modelView, mvp);   // (multiplied as the shading pass does)
                DepthItem(t.cmd, *d, mvp, masked != 0);
            });
        }
        vkCmdEndRenderPass(t.cmd);
        stamp("depth for the host, without the shift");
    }
    const unsigned long long settings = temporal ? TemporalSettings(asked) : 0;
    if (refining || taa) {
        if (!EnsureHistory(t, *history, err)) return false;
        const VkClearValue empty[3] = {};
        if (history->fresh) {   // brings the images into the layout they are read in
            for (int k = 0; k < 2; ++k) { BeginPass(t.cmd, S.accumulatePass, history->fb[k], w, h, empty, 2); vkCmdEndRenderPass(t.cmd); }
            history->fresh = false;
        }
        const int next = 1 - history->current;
        SetInput(history->resolve[next], 5, S.linearClamp, S.hasColourTable ? S.colourTable.view : S.textures[0].view);
        auto step = [&](VkRenderPass render, VkFramebuffer fb, uint32_t colours, VkPipeline pipeline, VkDescriptorSet inputs, const FxValues& values) {
            BeginPass(t.cmd, render, fb, w, h, empty, colours);
            vkCmdBindPipeline(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            const VkDescriptorSet sets[2] = {inputs, t.lightSet};
            vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.fxPipelineLayout, 0, 2, sets, 0, nullptr);
            vkCmdPushConstants(t.cmd, S.fxPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof values, &values);
            vkCmdDraw(t.cmd, 3, 1, 0, 0);
            vkCmdEndRenderPass(t.cmd);
        };
        if (taa) {
            // the average carries on when it is this view's from its last frame, made with the same settings (a resize, a view drawn
            // at another size in between or a changed setting starts it over)
            const auto last = S.viewFrames.find(asked.viewKey);
            bool carry = history->held && history->settings == settings && last != S.viewFrames.end() && history->written == last->second;
            // this frame's view space -> the clip space of the frame that made the average, shifted as this frame is: the average
            // lies where an unshifted frame would see it, and this frame sees everything moved by the shift
            float back[16] = {}, inverseView[16];
            if (carry && (carry = Inverse(asked.view, inverseView))) {
                Multiply(history->viewProjection, inverseView, back);
                for (int c = 0; c < 4; ++c) { back[c * 4] += shift[0] * back[c * 4 + 3]; back[c * 4 + 1] += shift[1] * back[c * 4 + 3]; }
            }
            FxValues blend{};
            std::memcpy(blend.p, back, sizeof back);
            blend.p[4][0] = float(w); blend.p[4][1] = float(h); blend.p[4][2] = carry ? kTemporalShare : 1.0f; blend.p[4][3] = carry && history->deep ? 1.0f : 0.0f;
            step(S.blendPass, history->blendFb[next], 3, S.blendPipeline, history->blend[next], blend);
        } else {
            const FxValues add{{{float(w), float(h), 1.0f / float(sample + 1), 0}}};
            step(S.accumulatePass, history->fb[next], 2, S.accumulatePipeline, history->add[next], add);
        }
        const FxValues resolve{{{float(w), float(h), float(f.post.toneMap == 3 && !S.hasColourTable ? 2 : f.post.toneMap), 0}}};
        step(S.scatterPass, t.fbResolve, 1, S.resolvePipeline, history->resolve[next], resolve);
        history->current = next;
        history->count = sample + 1;
        history->signature = signature;
        // what the next moving frame carries on from (the refinement's average too: its frames are shifted about this view)
        Multiply(asked.projection, asked.view, history->viewProjection);
        history->settings = settings;
        history->written = t.lastUse;
        history->held = true;
        history->deep = taa;
        stamp(taa ? "temporal anti-aliasing" : "refinement (average of still frames)");
    }
    if (S.viewFrames.size() >= 64 && !S.viewFrames.count(asked.viewKey)) S.viewFrames.clear();   // views come and go (a forgotten one starts over)
    S.viewFrames[asked.viewKey] = t.lastUse;
    // refinement: frames until it has as many as asked for; temporal anti-aliasing alone: a few more of an unchanged picture, one for each shift
    S.refined = refining ? history->count : taa ? history->steady + 1 : 0;
    S.wantsMore = refining ? history->count < asked.refineSamples : taa && history->steady + 1 < kTemporalPhases;
    if (post) { RecordPost(t, f, glass); stamp("post effects, motion blur, FX graph"); }
    if (UseHostCopy()) {   // the two shared images leave Vulkan through host buffers
        for (int i = 0; i < 2; ++i) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL; barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = t.img[i].image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(t.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; region.imageExtent = {uint32_t(t.w), uint32_t(t.h), 1};
            vkCmdCopyImageToBuffer(t.cmd, t.img[i].image, VK_IMAGE_LAYOUT_GENERAL, t.readback[t.writeSet][i].buffer, 1, &region);
        }
        // the copies are made visible to the host before the fence: the processor (or OpenGL, through pinned memory) reads them next
        VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(t.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
        stamp("copy for the host (AMD)");
    }
    S.recording = false;
    VKCHECK(vkEndCommandBuffer(t.cmd));
    // OpenGL reads both shared images (colour and depth) until it signals; the depth is written by an early pass (fragment tests), well before
    // colour output, so a wait at colour output alone let Vulkan start overwriting the depth while OpenGL still sampled the last frame's.
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    const bool semaphores = UseGlSemaphores();
    if (semaphores && t.glSignalled) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &t.glDone; si.pWaitDstStageMask = &stage; }
    si.commandBufferCount = 1; si.pCommandBuffers = &t.cmd; si.signalSemaphoreCount = semaphores ? 1 : 0; si.pSignalSemaphores = &t.vkDone;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, t.fence));
    t.lastSubmit = ++S.submits;
    t.glSignalled = false;
    S.inFlight = true;
    for (int i = 0; i < kShadowLayers; ++i) if (drawnKeys[i]) S.shadowKey[i] = drawnKeys[i];   // (frames after this one, of any view, read them)
    LetUploadsGo(uploads);
    for (VkImage image : cleared) Written(image);   // (a frame given up before its submit leaves them to the next one)
    return true;
}

// A frame whose picture is unchanged does no Vulkan work, but with the OpenGL semaphores the shared images still have to pass from OpenGL to
// Vulkan and back (an empty submit: waits for OpenGL's signal, gives its own), so that every signal keeps its wait.
bool SkipVulkan(Target& t, std::string& err) {
    VKCHECK(vkWaitForFences(S.device, 1, &t.fence, VK_TRUE, 2000000000ull));
    VKCHECK(vkResetFences(S.device, 1, &t.fence));
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (t.glSignalled) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &t.glDone; si.pWaitDstStageMask = &stage; }
    si.signalSemaphoreCount = 1; si.pSignalSemaphores = &t.vkDone;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, t.fence));
    t.lastSubmit = ++S.submits;
    t.glSignalled = false;
    S.inFlight = true;
    return true;
}

}  // namespace

bool InteropSetMesh(uint32_t id, const float* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount, std::string& err) {
    ++S.content;
    if (!InitVulkan(err)) return false;
    // (no Idle: frames still running read the old buffers, which Refill retires; the new contents go into other ones)
    if (indices) for (uint32_t i = 0; i < indexCount; ++i) if (indices[i] >= vertexCount) { err = "a triangle index is out of range"; return false; }
    Mesh& m = S.meshes[id];
    if (!vertexCount) { m.indexCount = 0; return true; }
    if (!indices && vertexCount != m.vertexCount) { err = "the vertex count changed without new triangles"; return false; }
    for (int k = 0; k < 3; ++k) m.low[k] = m.high[k] = vertices[k];
    for (uint32_t i = 1; i < vertexCount; ++i) for (int k = 0; k < 3; ++k) { m.low[k] = (std::min)(m.low[k], vertices[i * 8 + k]); m.high[k] = (std::max)(m.high[k], vertices[i * 8 + k]); }
    if (!Refill(m.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices, VkDeviceSize(vertexCount) * 8 * sizeof(float), err) || !EnsureWhite(vertexCount, err)) { m.indexCount = 0; return false; }
    m.vertexCount = vertexCount;
    m.version = ++S.meshVersion;
    if (indices) {
        if (indexCount && !Refill(m.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices, VkDeviceSize(indexCount) * sizeof(uint32_t), err)) { m.indexCount = 0; return false; }
        m.indexCount = indexCount;
    }
    return true;
}

bool InteropCanDisplace(std::string& err) { return InitVulkan(err) && S.rays; }

bool InteropDisplaceMesh(uint32_t id, const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, const uint32_t* weld, uint32_t welds,
                         const std::vector<DisplaceRange>& ranges, const DisplaceView& view, uint32_t budget, int most, GpuDisplaced& out, std::string& err,
                         uint64_t stamp) {
    if (!InteropCanDisplace(err)) { if (err.empty()) err = "the graphics card cannot do it"; return false; }
    for (uint32_t i = 0; i < indexCount; ++i) if (indices[i] >= nodes || weld[indices[i]] >= welds) { err = "a triangle index is out of range"; return false; }
    ++S.content;
    Idle();
    Mesh& m = S.meshes[id];
    float reach = 0.0f;
    for (const DisplaceRange& r : ranges) if (r.how.on) reach = (std::max)(reach, std::fabs(r.how.scale) * (1.0f + std::fabs(r.how.midlevel) + std::fabs(r.how.height)));
    for (uint32_t i = 0; i < nodes; ++i)
        for (int k = 0; k < 3; ++k) {
            const float v = base[size_t(i) * 8 + k];
            m.low[k] = i ? (std::min)(m.low[k], v - reach) : v - reach;
            m.high[k] = i ? (std::max)(m.high[k], v + reach) : v + reach;
        }
    m.version = ++S.meshVersion;
    if (!EnsureGpuSplit(err)) return false;
    GpuInputCache& in = G.inputs[id];
    bool ready = stamp != 0 && in.stamp == stamp;
    if (!ready) ready = PrepareGpuInput(in, base, nodes, indices, indexCount, weld, welds, ranges, err);
    in.stamp = ready ? stamp : 0;
    if (!ready || !DisplaceOnCard(in, m, base, nodes, indices, indexCount, welds, ranges, view, budget, most, out, err) || !EnsureWhite(m.vertexCount, err)) { ForgetGpuInput(id); m.vertexCount = m.indexCount = 0; return false; }
    return true;
}

// Colours for the mesh's vertices (RGBA8, one per vertex, in the order of the vertex array); null takes them away again.
bool InteropSetMeshColours(uint32_t id, const uint8_t* rgba, uint32_t vertexCount, std::string& err) {
    const auto found = S.meshes.find(id);
    if (found == S.meshes.end()) return true;
    Mesh& m = found->second;
    if (!rgba || !vertexCount) { if (!m.coloured) return true; ++S.content; m.coloured = false; return true; }
    if (!InitVulkan(err)) return false;
    ++S.content;
    if (!Refill(m.colours, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, rgba, VkDeviceSize(vertexCount) * 4, err)) { m.coloured = false; return false; }
    m.colourCount = vertexCount; m.coloured = true;
    return true;
}

bool InteropSetMeshLater(uint32_t id, const float* positions, uint32_t vertexCount, std::string& err) {
    const auto found = S.meshes.find(id);
    if (found == S.meshes.end()) return true;
    Mesh& m = found->second;
    if (!positions || !vertexCount) { if (!m.laterCount) return true; ++S.content; m.laterCount = 0; return true; }
    if (!InitVulkan(err)) return false;
    ++S.content;
    std::vector<float> whole(size_t(vertexCount) * 8, 0.0f);   // the same layout as the vertices: the velocity pass reads either
    for (uint32_t i = 0; i < vertexCount; ++i) std::memcpy(&whole[size_t(i) * 8], positions + size_t(i) * 3, 3 * sizeof(float));
    if (!Refill(m.later, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, whole.data(), VkDeviceSize(whole.size() * sizeof(float)), err)) { m.laterCount = 0; return false; }
    m.laterCount = vertexCount;
    return true;
}

bool InteropSetVolumeGrid(uint32_t id, int nx, int ny, int nz, const float* density, std::string& err, const float* colour, const float* emission, const float* absorbed) {
    if (nx < 1 || ny < 1 || nz < 1 || !density) { err = "a volume grid needs values"; return false; }
    if (!InitVulkan(err)) return false;
    ++S.content;
    State::VolumeGrid& g = S.volumeGrids[id];
    g.nx = nx; g.ny = ny; g.nz = nz;
    const size_t cells = size_t(nx) * size_t(ny) * size_t(nz);
    g.data.assign(density, density + cells);
    if (colour) g.colour.assign(colour, colour + cells * 3); else g.colour.clear();
    if (emission) g.emission.assign(emission, emission + cells * 3); else g.emission.clear();
    if (absorbed) g.absorbed.assign(absorbed, absorbed + cells * 3); else g.absorbed.clear();
    return PackVolumeGrids(err);
}

void InteropRemoveVolumeGrid(uint32_t id) {
    if (!S.volumeGrids.erase(id) || !S.device) return;
    ++S.content;
    std::string err;
    PackVolumeGrids(err);
}

void InteropSetVolumeSteps(int steps) {
    steps = (std::min)((std::max)(steps, 8), 128);
    if (steps == S.volumeSteps) return;
    ++S.content;
    S.volumeSteps = steps;
}

void InteropSetVolumes(const std::vector<VolumeItem>& volumes) {
    if (volumes.size() == S.volumes.size() && (volumes.empty() || !std::memcmp(volumes.data(), S.volumes.data(), volumes.size() * sizeof(VolumeItem)))) return;
    ++S.content;
    S.volumes = volumes;
}

void InteropRemoveMesh(uint32_t id) {
    const auto found = S.meshes.find(id);
    if (found == S.meshes.end()) return;
    // (no Idle: what frames still running may read is retired, and freed when they are over)
    RetireBuffer(found->second.vertices);
    RetireBuffer(found->second.indices);
    RetireBuffer(found->second.colours);
    RetireBuffer(found->second.later);
    for (auto it = S.parts.begin(); it != S.parts.end();) {
        if (std::get<0>(it->first) != id) { ++it; continue; }
        RetireStructure(it->second);
        it = S.parts.erase(it);
    }
    S.meshes.erase(found);
    ForgetGpuInput(id);
    ++S.content;
}

// (no Vulkan needed: the places go to the card with each frame that draws them)
void InteropSetInstances(uint32_t id, const float* places, const float* later, uint32_t count) {
    if (!places) count = 0;
    std::vector<float> rows(size_t(count) * 12), after(later ? size_t(count) * 12 : 0);
    for (size_t i = 0; i < count; ++i)
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 4; ++c) {
                rows[i * 12 + r * 4 + c] = places[i * 16 + c * 4 + r];
                if (later) after[i * 12 + r * 4 + c] = later[i * 16 + c * 4 + r];
            }
    PlaceSet& p = S.placeSets[id];
    if (p.version && p.rows == rows && p.later == after) return;   // the same as before: nothing changes
    p.rows.swap(rows); p.later.swap(after);
    p.count = count;
    p.version = ++S.placeVersion;
    ++S.content;
}

void InteropRemoveInstances(uint32_t id) {
    if (S.placeSets.erase(id)) ++S.content;
}

int InteropRefined() { return S.refined; }
bool InteropWantsMore() { return S.wantsMore; }
int InteropSkippedFrames() { return g_skipped; }

void InteropClearMeshes() {
    while (!S.meshes.empty()) InteropRemoveMesh(S.meshes.begin()->first);
    if (!S.placeSets.empty()) { S.placeSets.clear(); ++S.content; }
    if (S.device) {
        FreeGpuWork();
        Idle();        // a new scene: one wait, then what the old one left is freed rather than kept for reuse
        FreeSpare();
    }
}

bool InteropSetTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err) {
    if (!id || !rgba || width < 1 || height < 1 || width > 16384 || height > 16384) { err = "not a usable image"; return false; }
    if (!InitVulkan(err)) return false;
    ++S.content;
    return UploadTexture(id, rgba, width, height, err);
}

void InteropClearTextures() {
    if (!S.device) return;
    Idle();
    ForgetMaterials();
    ++S.content;
    ++S.textureVersion;
    for (auto it = S.textures.begin(); it != S.textures.end();) {
        if (!it->first) { ++it; continue; }   // the white pixel stays
        DestroyTexture(it->second);
        it = S.textures.erase(it);
    }
}

bool InteropSetEnvironment(const EnvironmentImage* levels, int count, const float diffuse[27], const EnvironmentImage& background, std::string& err) {
    if (!levels || count < 1 || count > 16 || levels[0].width < 1 || levels[0].height < 1 || levels[0].width > 8192 || levels[0].height > 8192) { err = "not a usable environment"; return false; }
    if (!InitVulkan(err)) return false;
    if (background.width < 1 || background.height < 1 || background.width > 8192 || background.height > 8192 || !background.rgb) { err = "not a usable background image"; return false; }
    if (!BuildEnvironment(S.environment, levels, count, err) || !BuildEnvironment(S.background, &background, 1, err)) return false;
    std::memcpy(S.harmonics, diffuse, sizeof S.harmonics);
    S.environmentLevels = count;
    S.skyLampCount = 0;
    ++S.content;
    return true;
}

bool InteropSetIes(const float* values, int count, std::string& err) {
    if (count < 0 || count > kMaxIes || (count > 0 && !values)) { err = "too many IES profiles"; return false; }
    if (!count) { if (S.iesCount) ++S.content; S.iesCount = 0; return true; }
    if (!InitVulkan(err)) return false;
    std::vector<float> rgb(size_t(count) * kIesWidth * kIesHeight * 3);
    for (size_t i = 0; i < size_t(count) * kIesWidth * kIesHeight; ++i) rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = values[i];
    const EnvironmentImage image{kIesWidth, kIesHeight * count, rgb.data()};
    if (!BuildEnvironment(S.iesMap, &image, 1, err)) return false;
    S.iesCount = count;
    ++S.content;
    return true;
}

void InteropSetSkyLights(const float* lights, int count, const float rest[27], float threshold) {
    S.skyLampCount = !lights || !rest ? 0 : (std::max)((std::min)(count, 64), 0);
    if (!S.skyLampCount) return;
    std::memcpy(S.skyLamps, lights, size_t(S.skyLampCount) * 8 * sizeof(float));
    std::memcpy(S.restHarmonics, rest, sizeof S.restHarmonics);
    S.skyThreshold = threshold;
}

void InteropClearEnvironment() { if (S.environmentLevels) ++S.content; S.environmentLevels = 0; }

bool InteropSetColourTable(const float* rgb, int size, std::string& err) {
    if (!rgb || size != kColourTableSize) { err = "the colour table has the wrong size"; return false; }
    if (!InitVulkan(err)) return false;
    std::vector<float> strip(size_t(size) * size * size * 3);   // slices side by side: x = blue * size + red, y = green
    for (int b = 0; b < size; ++b)
        for (int g = 0; g < size; ++g)
            std::memcpy(&strip[(size_t(g) * size * size + size_t(b) * size) * 3], rgb + (size_t(b) * size + g) * size * 3, size_t(size) * 3 * sizeof(float));
    const EnvironmentImage image{size * size, size, strip.data()};
    if (!BuildEnvironment(S.colourTable, &image, 1, err)) return false;
    S.hasColourTable = true;
    ++S.content;
    return true;
}

namespace {
// A debug view shows what the surfaces are made of: whatever only lights them, or changes the finished picture, is left out.
ViewFrame ForDebugView(const ViewFrame& f) {
    ViewFrame d = f;
    if (d.debugView <= 0 || d.debugView >= kDebugViews) { d.debugView = 0; return d; }
    d.post = PostEffects{};   // no tone mapping, glow, depth of field, colour correction or FX graph: the values as they are
    d.refineSamples = 0;
    d.temporalAA = 0;
    d.motionBlur = 0.0f;
    d.shadowLights = 0;
    d.contactShadows = 0;
    d.groundShadow = 0;
    d.reflections = 0;
    d.bounceRays = d.reflectionRays = d.skyShadows = d.refractionRays = 0;
    d.smoothReflections = d.halfReflections = 0;
    d.refraction = 0;
    d.showBackground = 0;
    return d;
}

}  // namespace

bool InteropRender(const ViewFrame& given, const std::vector<DrawItem>& items, std::string& err) {
    const ViewFrame f = ForDebugView(given);
    if (f.width < 1 || f.height < 1) return true;
    if (!InitVulkan(err)) return false;
    GlStateGuard guard;
    ReleaseGlLeftovers();   // what targets of this context left behind while another context was current
    glActiveTexture(GL_TEXTURE0);
    const GLuint prog = CompositeProgram(err);
    if (!prog) return false;
    Target* t = GetTarget(f.width, f.height, ChooseHandoff(f.colourPrecision), err);
    if (!t) return false;
    t->lastUse = ++S.frame;
    const bool hostCopy = UseHostCopy();
    // a picture that is still (same view, same scene, refinement finished) is already in the images OpenGL draws, so nothing is rendered
    // (host copy: nor copied or uploaded). XSIVK_ALWAYS_RENDER=1 switches this off.
    static const bool alwaysRender = [] { const char* v = std::getenv("XSIVK_ALWAYS_RENDER"); return v && v[0] == '1'; }();
    const unsigned long long signature = alwaysRender ? 0 : Signature(f, items);
    const bool unchanged = !alwaysRender && t->shown && t->shownFinal && signature == t->shownSignature;
    if (unchanged) {
        S.wantsMore = false; ++g_skipped;
        if (!hostCopy && UseGlSemaphores() && !SkipVulkan(*t, err)) return false;
    } else {
        if (hostCopy) {
            t->lastWritten = t->writeSet;
            if (t->pinned && t->pinFence[t->writeSet]) {   // OpenGL must be done reading this set (the picture before the last one) before Vulkan writes it again
                const GLenum waited = glClientWaitSync(t->pinFence[t->writeSet], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
                if (waited != GL_ALREADY_SIGNALED && waited != GL_CONDITION_SATISFIED) {   // timed out or failed: OpenGL may still be reading
                    Trace(std::string("pinned memory: OpenGL's fence ") + (waited == GL_TIMEOUT_EXPIRED ? "timed out" : "failed") + ", finishing OpenGL before Vulkan writes the set");
                    glFinish();
                }
                glDeleteSync(t->pinFence[t->writeSet]);
                t->pinFence[t->writeSet] = nullptr;
            }
        }
        if (!RenderVulkan(*t, f, items, err)) return false;
        if (hostCopy) { t->setSignature[t->lastWritten] = signature; t->setFinal[t->lastWritten] = !S.wantsMore; }
        else { t->shownSignature = signature; t->shown = !alwaysRender; t->shownFinal = !S.wantsMore; }
    }
    while (glGetError() != GL_NO_ERROR) {}   // what the host left behind is not ours to stop for
    GLint levels = 0;   // a picture finer than the bound framebuffer (the host's own, or the export's) is dithered to its steps there
    if (kHandoffFormats[t->handoff].bits > 8) {
        GLint red = 0;
        glGetIntegerv(GL_RED_BITS, &red);
        if (glGetError() != GL_NO_ERROR || red <= 0) red = 8;   // (a core context has no such query: taken as 8 bits)
        if (red < kHandoffFormats[t->handoff].bits) levels = (1 << red) - 1;
    }

    const GLuint textures[2] = {t->img[0].glTexture, t->img[1].glTexture};
    const GLenum layouts[2] = {GL_LAYOUT_GENERAL_EXT, GL_LAYOUT_GENERAL_EXT};
    const bool semaphores = UseGlSemaphores();
    if (hostCopy && !unchanged) {   // put Vulkan's two pictures into the plain OpenGL textures
        int source = t->lastWritten;
        const bool lag = CopyLag() && t->hasPrev;
        if (lag) source = t->prevWritten;   // the frame before is finished (RenderVulkan waited for it): no waiting here
        else VKCHECK(vkWaitForFences(S.device, 1, &t->fence, VK_TRUE, 2000000000ull));
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glActiveTexture(GL_TEXTURE0);
        static bool firstUpload = true;
        if (t->pinned && firstUpload) Trace("pinned memory: first upload");
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            if (t->pinned) {
                glBindBuffer(GL_PIXEL_UNPACK_BUFFER, t->pinBuffer[source][i]);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, i ? GL_RED : GL_RGBA, i ? GL_FLOAT : kHandoffFormats[t->handoff].glType, nullptr);
                glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            } else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, i ? GL_RED : GL_RGBA, i ? GL_FLOAT : kHandoffFormats[t->handoff].glType, t->readback[source][i].mapped);
        }
        if (t->pinned) {
            if (t->pinFence[source]) glDeleteSync(t->pinFence[source]);
            t->pinFence[source] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            if (firstUpload) Trace("pinned memory: first upload issued");
        }
        firstUpload = false;
        glPopClientAttrib();
        t->prevWritten = t->lastWritten; t->hasPrev = true;
        if (CopyLag() || t->pinned) t->writeSet ^= 1;   // (pinned: OpenGL may still be reading this set when the next frame is written)
        t->shownSignature = t->setSignature[source]; t->shown = true; t->shownFinal = t->setFinal[source];
        if (t->shownSignature != signature) S.wantsMore = true;   // (lagging) what is shown is not this frame: the next one brings it
    } else if (hostCopy) {
    } else if (semaphores) glWaitSemaphoreEXT(t->glVkDone, 0, nullptr, 2, textures, layouts);
    else VKCHECK(vkWaitForFences(S.device, 1, &t->fence, VK_TRUE, 2000000000ull));   // Vulkan's frame is finished before OpenGL reads it

    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST);
    glDisable(GL_COLOR_LOGIC_OP); glDisable(GL_POLYGON_OFFSET_FILL);
    for (int i = 0; i < 6; ++i) glDisable(GL_CLIP_PLANE0 + i);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE); glDepthRange(0.0, 1.0);
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, textures[0]);
    glActiveTexture(GL_TEXTURE0 + 1); glBindTexture(GL_TEXTURE_2D, textures[1]);
    glUniform1i(glGetUniformLocation(prog, "uColor"), 0);
    glUniform1i(glGetUniformLocation(prog, "uDepth"), 1);
    glUniform1i(glGetUniformLocation(prog, "uLevels"), levels);
    glBegin(GL_QUADS);
    glVertex2f(-1.0f, -1.0f); glVertex2f(1.0f, -1.0f); glVertex2f(1.0f, 1.0f); glVertex2f(-1.0f, 1.0f);
    glEnd();

    if (semaphores) {
        glSignalSemaphoreEXT(t->glGlDone, 0, nullptr, 2, textures, layouts);
        glFlush();   // the signal must reach the driver before Vulkan waits on it
        t->glSignalled = true;
    } else if (!hostCopy) glFinish();   // OpenGL is done with the pictures before Vulkan draws into them again
    const GLenum e = glGetError();
    if (e != GL_NO_ERROR) { err = "OpenGL error " + std::to_string(e) + " while compositing"; return false; }
    return true;
}

void InteropSetGpuTiming(bool on) {
    S.timing = on;
    S.passTimes.clear();
    S.timedFrames = 0;
    S.timedTotal = 0.0;
    S.shadowLayersDrawn = S.shadowLayersKept = 0;
    S.partsBuilt = S.partTriangles = S.sceneBuilds = S.sceneInstances = 0;
    S.viewDraws = S.viewCulled = S.shadowDraws = S.shadowCulled = 0;
    S.placedDraws = S.placedCopies = 0;
    S.stagedBytes = 0;
    for (auto& t : S.targets) t->stamped.clear();   // (frames from before do not count)
}

bool InteropGpuTiming() { return S.timing; }

std::string InteropGpuTimes() {
    std::ostringstream o;
    if (!S.device) return "GPU time per pass: the renderer has not started\n";
    if (!S.timestampBits) return "GPU time per pass: this GPU's queue has no timestamps\n";
    if (!S.timedFrames) return "GPU time per pass: no frame was rendered (unchanged frames are not rendered)\n";
    char line[200];
    snprintf(line, sizeof line, "GPU time per pass, average ms over %d rendered frames (all passes: %.2f ms):\n", S.timedFrames, S.timedTotal / S.timedFrames);
    o << line;
    std::vector<std::pair<std::string, State::PassTime>> passes(S.passTimes.begin(), S.passTimes.end());
    std::stable_sort(passes.begin(), passes.end(), [](const auto& a, const auto& b) { return a.second.order < b.second.order; });
    for (const auto& p : passes) {
        // averaged over the frames that had the pass; a pass in only some frames says in how many
        snprintf(line, sizeof line, "  %8.3f  %s", p.second.ms / p.second.frames, p.first.c_str());
        o << line;
        if (p.second.frames != S.timedFrames) o << "  (" << p.second.frames << " of the frames)";
        o << "\n";
    }
    if (S.shadowLayersDrawn + S.shadowLayersKept) {
        snprintf(line, sizeof line, "shadow map layers: %llu drawn, %llu kept from an earlier frame (nothing in them had changed)\n",
                 (unsigned long long)S.shadowLayersDrawn, (unsigned long long)S.shadowLayersKept);
        o << line;
    }
    if (S.sceneBuilds) {
        snprintf(line, sizeof line, "ray tracing structures: %llu mesh parts built (%llu triangles), the scene's %llu times (%.0f objects on average)\n",
                 (unsigned long long)S.partsBuilt, (unsigned long long)S.partTriangles, (unsigned long long)S.sceneBuilds, double(S.sceneInstances) / double(S.sceneBuilds));
        o << line;
    }
    if (S.viewDraws + S.viewCulled) {
        snprintf(line, sizeof line, "frustum culling: %llu items drawn in the views, %llu left out as outside them\n",
                 (unsigned long long)S.viewDraws, (unsigned long long)S.viewCulled);
        o << line;
    }
    if (S.shadowDraws + S.shadowCulled) {
        snprintf(line, sizeof line, "frustum culling: %llu items drawn in shadow map layers, %llu left out as outside the light's frustum\n",
                 (unsigned long long)S.shadowDraws, (unsigned long long)S.shadowCulled);
        o << line;
    }
    if (S.placedDraws) {
        snprintf(line, sizeof line, "instancing: %llu of the items drawn in the views were instanced, %.0f instances each on average (one draw each)\n",
                 (unsigned long long)S.placedDraws, double(S.placedCopies) / double(S.placedDraws));
        o << line;
    }
    const double mb = 1.0 / (1024.0 * 1024.0);
    snprintf(line, sizeof line, "mesh buffers now: %.1f MB in video memory written directly, %.1f MB in video memory through staging (%.1f MB copied in these frames), %.1f MB in system memory\n",
             double(S.geometryBytes[0]) * mb, double(S.geometryBytes[1]) * mb, double(S.stagedBytes) * mb, double(S.geometryBytes[2]) * mb);
    o << line;
    return o.str();
}

std::string InteropDeviceName() { return S.deviceName; }

std::string InteropFaultReport() {
    if (!S.queue || !vkGetQueueCheckpointDataNV_) return "no checkpoints (VK_NV_device_diagnostic_checkpoints is not there)";
    uint32_t n = 0;
    vkGetQueueCheckpointDataNV_(S.queue, &n, nullptr);
    std::vector<VkCheckpointDataNV> data(n, VkCheckpointDataNV{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
    if (n) vkGetQueueCheckpointDataNV_(S.queue, &n, data.data());
    std::string out = "checkpoints the GPU reached (a pass named here had ended):";
    if (!n) out += " none";
    for (const VkCheckpointDataNV& c : data) {
        char line[200];
        snprintf(line, sizeof line, "\n  stage 0x%x: %s", unsigned(c.stage), c.pCheckpointMarker ? static_cast<const char*>(c.pCheckpointMarker) : "?");
        out += line;
    }
    return out;
}
void InteropSetTrace(void (*trace)(const std::string&)) { g_trace = trace; }
std::string InteropPinnedNote() { return g_pinnedNote; }
std::string InteropColourNote() { return S.handoffNote; }
void InteropRequestValidation() { g_validation.asked = true; }
std::string InteropValidationNote() { return g_validation.note; }
int InteropValidationCount(std::vector<std::string>* first) {
    std::lock_guard<std::mutex> hold(g_validation.lock);
    if (first) *first = g_validation.first;
    return g_validation.count;
}
std::string InteropSyncMode() { UseGlSemaphores(); return g_semaphoreWhy; }
bool InteropHasRayTracing() { return S.rays; }

void InteropSetPictureLoader(FxPictureLoader loader) { g_pictureLoader = loader; }

void InteropShutdown() {
    if (S.device) {
        vkDeviceWaitIdle(S.device);
        for (auto& t : S.targets) DestroyTarget(*t);
        S.targets.clear();
        ReleaseGlLeftovers();
        InteropClearMeshes();   // (frees what was retired, and the spare buffers)
        DestroyBuffer(S.white);
        DestroyBuffer(S.volumeData);
        for (State::Upload& u : S.uploads) DestroyBuffer(u.staging);   // (none should be left: every mesh buffer is gone)
        S.uploads.clear();
        FreeSpare();
        DestroyGpuSplit();
        ForgetMaterials();
        for (auto& t : S.textures) DestroyTexture(t.second);
        S.textures.clear();
        DestroyTexture(S.environment);
        DestroyTexture(S.colourTable);
        DestroyTexture(S.black);
        DestroyTexture(S.background);
        for (VkPipeline p : {S.depthPipeline, S.shadowPipeline, S.depthMaskPipeline, S.shadowMaskPipeline, S.occlusionPipeline, S.blurPipeline, S.finalPipeline}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        DestroyShadowLayers(S.pointShadowMaps, kFlatLayers, (std::max)(S.pointLayers, 2));
        S.pointLayers = 0; S.pointSize = 1;
        for (int i = 0; i < kFlatLayers; ++i) { if (S.shadowFramebuffer[i]) vkDestroyFramebuffer(S.device, S.shadowFramebuffer[i], nullptr); if (S.shadowLayer[i]) vkDestroyImageView(S.device, S.shadowLayer[i], nullptr); }
        DestroyImage(S.shadowMaps);
        for (VkRenderPass p : {S.depthPass, S.occlusionPass, S.meshPass}) if (p) vkDestroyRenderPass(S.device, p, nullptr);
        if (S.postPipelineLayout) vkDestroyPipelineLayout(S.device, S.postPipelineLayout, nullptr);
        if (S.scatterPipeline) vkDestroyPipeline(S.device, S.scatterPipeline, nullptr);
        if (S.meshScatterPipeline) vkDestroyPipeline(S.device, S.meshScatterPipeline, nullptr);
        if (S.backPipeline) vkDestroyPipeline(S.device, S.backPipeline, nullptr);
        for (VkPipeline p : {S.finalHdrPipeline, S.tracedFinalHdrPipeline, S.halfPipeline, S.brightPipeline, S.acrossPipeline, S.glowPipeline, S.compositePipeline, S.presentPipeline, S.fxPixelPipeline, S.fxFilterPipeline, S.fxDofPipeline, S.fxGeometryPipeline, S.fxDisplayPipeline}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        for (VkRenderPass p : {S.hdrPass, S.ldrPass, S.presentPass, S.accumulatePass, S.velocityPass}) if (p) vkDestroyRenderPass(S.device, p, nullptr);
        for (VkPipeline p : {S.accumulatePipeline, S.resolvePipeline, S.velocityPipeline, S.motionPipeline, S.blendPipeline, S.unshiftedPipeline, S.unshiftedMaskPipeline}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        for (VkRenderPass p : {S.blendPass, S.unshiftedPass}) if (p) vkDestroyRenderPass(S.device, p, nullptr);
        if (S.fxPipelineLayout) vkDestroyPipelineLayout(S.device, S.fxPipelineLayout, nullptr);
        if (S.fxLayout) vkDestroyDescriptorSetLayout(S.device, S.fxLayout, nullptr);
        if (S.linearClamp) vkDestroySampler(S.device, S.linearClamp, nullptr);
        if (S.meshScatterPass) vkDestroyRenderPass(S.device, S.meshScatterPass, nullptr);
        if (S.scatterPass) vkDestroyRenderPass(S.device, S.scatterPass, nullptr);
        for (VkPipeline p : {S.bouncePipeline, S.blurPipeline1, S.blurPipeline2, S.tracedFinalPipeline, S.reflectPipeline, S.smoothPipeline[0], S.smoothPipeline[1], S.smoothPipeline[2]}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        if (S.bouncePass) vkDestroyRenderPass(S.device, S.bouncePass, nullptr);
        for (VkPipeline p : {S.denoiseTimePipeline, S.denoiseSpacePipeline}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        for (VkRenderPass p : {S.denoiseTimePass, S.denoiseSpacePass}) if (p) vkDestroyRenderPass(S.device, p, nullptr);
        if (S.rayPipelineLayout) vkDestroyPipelineLayout(S.device, S.rayPipelineLayout, nullptr);
        for (VkPipeline p : {S.rayShadowPipeline, S.rayShadowScatterPipeline}) if (p) vkDestroyPipeline(S.device, p, nullptr);
        if (S.meshRayLayout) vkDestroyPipelineLayout(S.device, S.meshRayLayout, nullptr);
        if (S.rayLayout) vkDestroyDescriptorSetLayout(S.device, S.rayLayout, nullptr);
        if (S.postLayout) vkDestroyDescriptorSetLayout(S.device, S.postLayout, nullptr);
        if (S.pointSampler) vkDestroySampler(S.device, S.pointSampler, nullptr);
        if (S.shadowSampler) vkDestroySampler(S.device, S.shadowSampler, nullptr);
        if (S.environmentSampler) vkDestroySampler(S.device, S.environmentSampler, nullptr);
        if (S.sampler) vkDestroySampler(S.device, S.sampler, nullptr);
        if (S.descriptors) vkDestroyDescriptorPool(S.device, S.descriptors, nullptr);
        if (S.setLayout) vkDestroyDescriptorSetLayout(S.device, S.setLayout, nullptr);
        if (S.lightLayout) vkDestroyDescriptorSetLayout(S.device, S.lightLayout, nullptr);
        for (const auto& p : S.placed) vkDestroyPipeline(S.device, p.second, nullptr);
        if (S.placeLayout) vkDestroyDescriptorSetLayout(S.device, S.placeLayout, nullptr);
        if (S.pool) vkDestroyCommandPool(S.device, S.pool, nullptr);
        if (S.pipeline) vkDestroyPipeline(S.device, S.pipeline, nullptr);
        if (S.layout) vkDestroyPipelineLayout(S.device, S.layout, nullptr);
        if (S.pass) vkDestroyRenderPass(S.device, S.pass, nullptr);
        for (int k = 0; k < kHandoffs; ++k) DestroyHandoff(k);
        vkDestroyDevice(S.device, nullptr);
    }
    for (auto& p : S.programs) if (wglGetCurrentContext() == p.first) glDeleteProgram(p.second);
    if (S.instance && g_validation.messenger && g_validation.destroy) g_validation.destroy(S.instance, g_validation.messenger, nullptr);
    g_validation.messenger = VK_NULL_HANDLE;
    if (S.instance) vkDestroyInstance(S.instance, nullptr);
    if (S.loader) FreeLibrary(S.loader);
    S = State{};
    vkCmdSetCheckpointNV_ = nullptr; vkGetQueueCheckpointDataNV_ = nullptr;
}
