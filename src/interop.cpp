#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include "gl_api.h"
#include <vulkan/vulkan.h>
#include "interop.h"
#include "spirv.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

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
    X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdBlitImage) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) \
    X(vkDestroySemaphore) X(vkGetMemoryWin32HandleKHR) X(vkGetSemaphoreWin32HandleKHR)

#define VK_DECL(n) PFN_##n n = nullptr;
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr_ = nullptr;
VK_GLOBAL(VK_DECL) VK_INSTANCE(VK_DECL) VK_DEVICE(VK_DECL)

struct Push { float mvp[16]; float normal[3][4]; float color[4]; };   // 128 bytes: the size every device guarantees
const VkFormat kFormats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_SFLOAT};   // colour, depth
const GLenum kGlFormats[2] = {GL_RGBA8, GL_R32F};
struct GpuLight { float positionType[4], directionCone[4], color[4]; };
struct LightBlock {   // std140, as in mesh.frag
    float inverseProjection[16], inverseView[16];
    float info[4], environment[4], exposure[4], harmonics[9][4];
    GpuLight lights[kMaxLights];
};
constexpr int kMaps = 7;   // base, normal, specular, roughness, metallic, ambient occlusion, height
constexpr uint32_t kMaterialSets = 1000;
const VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;   // Vulkan's own depth test; not shared

struct Shared { VkImage image{}; VkDeviceMemory memory{}; VkImageView view{}; GLuint glMemory = 0, glTexture = 0; };

struct Buffer { VkBuffer buffer{}; VkDeviceMemory memory{}; void* mapped = nullptr; VkDeviceSize capacity = 0; };

// everything tied to one viewport size in one GL context
struct Target {
    HGLRC context{};
    int w = 0, h = 0;
    Shared img[2];
    Shared depth;
    VkFramebuffer framebuffer{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkSemaphore vkDone{}, glDone{};
    GLuint glVkDone = 0, glGlDone = 0;
    bool glSignalled = false;   // GL has signalled glDone, so the next Vulkan submit waits for it
    unsigned long long lastUse = 0;
    Buffer lightBuffer;
    VkDescriptorSet lightSet{};
};

struct Mesh { Buffer vertices, indices; uint32_t vertexCount = 0, indexCount = 0; };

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
    VkPipeline pipeline{}, backgroundPipeline{};
    VkCommandPool pool{};
    std::string deviceName;
    std::map<uint32_t, Mesh> meshes;
    std::map<uint32_t, Texture> textures;   // 0 is the white pixel
    VkSampler sampler{}, environmentSampler{};
    std::map<std::array<uint32_t, kMaps>, VkDescriptorSet> materials;   // one set per combination of maps in use
    Texture environment, black, background;
    int environmentLevels = 0;
    float harmonics[27] = {};
    VkDescriptorSetLayout setLayout{}, lightLayout{};
    VkDescriptorPool descriptors{};
    bool inFlight = false;   // work was submitted since the queue was last idle: buffers may still be read
    std::vector<std::unique_ptr<Target>> targets;
    std::vector<std::pair<HGLRC, GLuint>> programs;   // composite program per GL context
    unsigned long long frame = 0;
} S;

#define VKCHECK(call) do { const VkResult r_ = (call); if (r_ != VK_SUCCESS) { err = std::string(#call) + " failed (" + std::to_string(r_) + ")"; return false; } } while (0)

bool UploadTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err);
struct Texture;
bool BuildEnvironment(Texture& t, const EnvironmentImage* levels, int count, std::string& err);
void ForgetMaterials();

bool InitVulkan(std::string& err) {
    if (S.pipeline) return true;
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
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    VKCHECK(vkCreateInstance(&ici, nullptr, &S.instance));
#define VK_LOADI(n) n = reinterpret_cast<PFN_##n>(vkGetInstanceProcAddr_(S.instance, #n)); if (!n) { err = std::string(#n) + " is missing"; return false; }
    VK_INSTANCE(VK_LOADI)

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

    vkGetPhysicalDeviceQueueFamilyProperties(S.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(S.physical, &count, families.data());
    S.family = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { S.family = i; break; }
    if (S.family == UINT32_MAX) { err = "no graphics queue"; return false; }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = S.family; qci.queueCount = 1; qci.pQueuePriorities = &priority;
    const char* exts[] = {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; dci.enabledExtensionCount = 2; dci.ppEnabledExtensionNames = exts;
    VKCHECK(vkCreateDevice(S.physical, &dci, nullptr, &S.device));
#define VK_LOADD(n) n = reinterpret_cast<PFN_##n>(vkGetDeviceProcAddr(S.device, #n)); if (!n) { err = std::string(#n) + " is missing"; return false; }
    VK_DEVICE(VK_LOADD)
    vkGetDeviceQueue(S.device, S.family, 0, &S.queue);

    VkAttachmentDescription att[3] = {};
    VkAttachmentReference ref[2] = {};
    for (uint32_t i = 0; i < 3; ++i) {
        att[i].format = i < 2 ? kFormats[i] : kDepthFormat; att[i].samples = VK_SAMPLE_COUNT_1_BIT;
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att[i].storeOp = i < 2 ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; att[i].finalLayout = i < 2 ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    for (uint32_t i = 0; i < 2; ++i) ref[i] = {i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depthRef{2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount = 2; sub.pColorAttachments = ref; sub.pDepthStencilAttachment = &depthRef;
    const VkPipelineStageFlags depthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkSubpassDependency dep[2] = {};
    dep[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | depthStages, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | depthStages,
              VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0};
    dep[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, 0};
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 3; rp.pAttachments = att; rp.subpassCount = 1; rp.pSubpasses = &sub; rp.dependencyCount = 2; rp.pDependencies = dep;
    VKCHECK(vkCreateRenderPass(S.device, &rp, nullptr, &S.pass));

    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkDescriptorSetLayoutBinding slots[kMaps];
    for (uint32_t i = 0; i < kMaps; ++i) slots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    sl.bindingCount = kMaps; sl.pBindings = slots;
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.setLayout));
    const VkDescriptorSetLayoutBinding sceneSlots[3] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
                                                        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    sl.bindingCount = 3; sl.pBindings = sceneSlots;
    VKCHECK(vkCreateDescriptorSetLayout(S.device, &sl, nullptr, &S.lightLayout));
    const VkDescriptorPoolSize poolSizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaterialSets * kMaps + 32}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16}};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; dp.maxSets = kMaterialSets + 16; dp.poolSizeCount = 2; dp.pPoolSizes = poolSizes;
    VKCHECK(vkCreateDescriptorPool(S.device, &dp, nullptr, &S.descriptors));
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; sci.maxLod = VK_LOD_CLAMP_NONE;
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.sampler));
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;   // the panorama wraps around but not over its poles
    VKCHECK(vkCreateSampler(S.device, &sci, nullptr, &S.environmentSampler));
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    const VkDescriptorSetLayout setLayouts[2] = {S.setLayout, S.lightLayout};   // a material's maps; the view's lights
    pl.setLayoutCount = 2; pl.pSetLayouts = setLayouts;
    pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &range;
    VKCHECK(vkCreatePipelineLayout(S.device, &pl, nullptr, &S.layout));

    VkShaderModule mod[2] = {};
    VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    sm.codeSize = sizeof(k_mesh_vert); sm.pCode = k_mesh_vert;
    VKCHECK(vkCreateShaderModule(S.device, &sm, nullptr, &mod[0]));
    sm.codeSize = sizeof(k_mesh_frag); sm.pCode = k_mesh_frag;
    VKCHECK(vkCreateShaderModule(S.device, &sm, nullptr, &mod[1]));
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = mod[0]; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = mod[1]; st[1].pName = "main";
    const VkVertexInputBindingDescription binding{0, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float)}, {2, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &binding; vi.vertexAttributeDescriptionCount = 3; vi.pVertexAttributeDescriptions = attributes;
    VkPipelineDepthStencilStateCreateInfo depthState{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthState.depthTestEnable = VK_TRUE; depthState.depthWriteEnable = VK_TRUE; depthState.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vs.viewportCount = 1; vs.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba[2] = {};
    ba[0].colorWriteMask = ba[1].colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 2; cb.pAttachments = ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2; ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2; gp.pStages = st; gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vs;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pColorBlendState = &cb; gp.pDynamicState = &ds; gp.pDepthStencilState = &depthState; gp.layout = S.layout; gp.renderPass = S.pass;
    const VkResult made = vkCreateGraphicsPipelines(S.device, VK_NULL_HANDLE, 1, &gp, nullptr, &S.pipeline);
    vkDestroyShaderModule(S.device, mod[0], nullptr);
    vkDestroyShaderModule(S.device, mod[1], nullptr);
    if (made != VK_SUCCESS) { err = "pipeline creation failed (" + std::to_string(made) + ")"; return false; }

    sm.codeSize = sizeof(k_background_vert); sm.pCode = k_background_vert;
    VKCHECK(vkCreateShaderModule(S.device, &sm, nullptr, &mod[0]));
    sm.codeSize = sizeof(k_background_frag); sm.pCode = k_background_frag;
    VKCHECK(vkCreateShaderModule(S.device, &sm, nullptr, &mod[1]));
    st[0].module = mod[0]; st[1].module = mod[1];
    vi.vertexBindingDescriptionCount = 0; vi.vertexAttributeDescriptionCount = 0;
    depthState.depthTestEnable = VK_FALSE; depthState.depthWriteEnable = VK_FALSE;
    const VkResult second = vkCreateGraphicsPipelines(S.device, VK_NULL_HANDLE, 1, &gp, nullptr, &S.backgroundPipeline);
    vkDestroyShaderModule(S.device, mod[0], nullptr);
    vkDestroyShaderModule(S.device, mod[1], nullptr);
    if (second != VK_SUCCESS) { err = "background pipeline creation failed (" + std::to_string(second) + ")"; return false; }

    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; cp.queueFamilyIndex = S.family;
    VKCHECK(vkCreateCommandPool(S.device, &cp, nullptr, &S.pool));
    const uint8_t white[4] = {255, 255, 255, 255};
    if (!UploadTexture(0, white, 1, 1, err)) return false;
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
bool Fill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err);

void DestroyTarget(Target& t) {
    vkDeviceWaitIdle(S.device);
    if (wglGetCurrentContext() == t.context) {   // GL names belong to their context; in any other one they are left alone
        glFinish();
        for (Shared& s : t.img) { if (s.glTexture) glDeleteTextures(1, &s.glTexture); if (s.glMemory) glDeleteMemoryObjectsEXT(1, &s.glMemory); }
        if (t.glVkDone) glDeleteSemaphoresEXT(1, &t.glVkDone);
        if (t.glGlDone) glDeleteSemaphoresEXT(1, &t.glGlDone);
    }
    if (t.framebuffer) vkDestroyFramebuffer(S.device, t.framebuffer, nullptr);
    if (t.depth.view) vkDestroyImageView(S.device, t.depth.view, nullptr);
    if (t.depth.image) vkDestroyImage(S.device, t.depth.image, nullptr);
    if (t.depth.memory) vkFreeMemory(S.device, t.depth.memory, nullptr);
    for (Shared& s : t.img) { if (s.view) vkDestroyImageView(S.device, s.view, nullptr); if (s.image) vkDestroyImage(S.device, s.image, nullptr); if (s.memory) vkFreeMemory(S.device, s.memory, nullptr); }
    if (t.lightSet) vkFreeDescriptorSets(S.device, S.descriptors, 1, &t.lightSet);
    DestroyBuffer(t.lightBuffer);
    if (t.cmd) vkFreeCommandBuffers(S.device, S.pool, 1, &t.cmd);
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

bool BuildDepth(Target& t, std::string& err) {
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = kDepthFormat; ic.extent = {uint32_t(t.w), uint32_t(t.h), 1}; ic.mipLevels = 1; ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL; ic.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VKCHECK(vkCreateImage(S.device, &ic, nullptr, &t.depth.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(S.device, t.depth.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &t.depth.memory));
    VKCHECK(vkBindImageMemory(S.device, t.depth.image, t.depth.memory, 0));
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = t.depth.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = kDepthFormat; vc.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &t.depth.view));
    return true;
}

void DestroyBuffer(Buffer& b) {
    if (b.buffer) vkDestroyBuffer(S.device, b.buffer, nullptr);
    if (b.memory) vkFreeMemory(S.device, b.memory, nullptr);   // unmaps it too
    b = Buffer{};
}

// Waits until the GPU has finished reading mesh buffers, so they can be changed or freed.
void Idle() {
    if (S.inFlight) { vkQueueWaitIdle(S.queue); S.inFlight = false; }
}

// Copies data into a host-visible buffer, growing it when needed.
bool Fill(Buffer& b, VkBufferUsageFlags usage, const void* data, VkDeviceSize size, std::string& err) {
    if (size > b.capacity) {
        DestroyBuffer(b);
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size = size; bc.usage = usage; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VKCHECK(vkCreateBuffer(S.device, &bc, nullptr, &b.buffer));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(S.device, b.buffer, &req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX) { err = "no host-visible memory type"; return false; }
        VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &b.memory));
        VKCHECK(vkBindBufferMemory(S.device, b.buffer, b.memory, 0));
        VKCHECK(vkMapMemory(S.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
        b.capacity = size;
    }
    std::memcpy(b.mapped, data, size_t(size));
    return true;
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

bool BuildImage(Target& t, int i, std::string& err) {
    Shared& s = t.img[i];
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
    ic.imageType = VK_IMAGE_TYPE_2D; ic.format = kFormats[i]; ic.extent = {uint32_t(t.w), uint32_t(t.h), 1}; ic.mipLevels = 1; ic.arrayLayers = 1;
    ic.samples = VK_SAMPLE_COUNT_1_BIT; ic.tiling = VK_IMAGE_TILING_OPTIMAL;
    ic.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exp};
    ai.allocationSize = req.size; ai.memoryTypeIndex = type;
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &s.memory));
    VKCHECK(vkBindImageMemory(S.device, s.image, s.memory, 0));
    VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vc.image = s.image; vc.viewType = VK_IMAGE_VIEW_TYPE_2D; vc.format = kFormats[i]; vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VKCHECK(vkCreateImageView(S.device, &vc, nullptr, &s.view));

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
    glTexStorageMem2DEXT(GL_TEXTURE_2D, 1, kGlFormats[i], t.w, t.h, s.glMemory, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const GLenum stored = glGetError();
    const GLenum e = imported != GL_NO_ERROR ? imported : stored;
    if (e != GL_NO_ERROR) { err = "OpenGL could not import the image (error " + std::to_string(e) + ")"; return false; }
    return true;
}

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

// One target per (context, size): several viewports of different sizes keep their images instead of rebuilding each redraw.
Target* GetTarget(int w, int h, std::string& err) {
    const HGLRC ctx = wglGetCurrentContext();
    for (auto& t : S.targets) if (t->context == ctx && t->w == w && t->h == h) return t.get();
    while (S.targets.size() >= 8) {   // drop the least recently used one (an old size from resizing)
        size_t old = 0;
        for (size_t i = 1; i < S.targets.size(); ++i) if (S.targets[i]->lastUse < S.targets[old]->lastUse) old = i;
        DestroyTarget(*S.targets[old]);
        S.targets.erase(S.targets.begin() + old);
    }
    auto t = std::make_unique<Target>();
    t->context = ctx; t->w = w; t->h = h;
    auto build = [&]() -> bool {
        for (int i = 0; i < 2; ++i) if (!BuildImage(*t, i, err)) return false;
        if (!BuildDepth(*t, err)) return false;
        const VkImageView views[3] = {t->img[0].view, t->img[1].view, t->depth.view};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = S.pass; fb.attachmentCount = 3; fb.pAttachments = views; fb.width = uint32_t(w); fb.height = uint32_t(h); fb.layers = 1;
        VKCHECK(vkCreateFramebuffer(S.device, &fb, nullptr, &t->framebuffer));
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
        return BuildSemaphore(t->vkDone, t->glVkDone, err) && BuildSemaphore(t->glDone, t->glGlDone, err);
    };
    if (!build()) { DestroyTarget(*t); return nullptr; }
    S.targets.push_back(std::move(t));
    return S.targets.back().get();
}

GLuint CompositeProgram(std::string& err) {
    const HGLRC ctx = wglGetCurrentContext();
    for (auto& p : S.programs) if (p.first == ctx) return p.second;
    // GLSL 1.20: works in the legacy / compatibility context the host creates
    const char* vsSrc = "#version 120\nvarying vec2 uv; void main() { uv = gl_Vertex.xy * 0.5 + 0.5; gl_Position = gl_Vertex; }\n";
    const char* fsSrc = "#version 120\nuniform sampler2D uColor; uniform sampler2D uDepth; varying vec2 uv;\n"
                        "void main() { vec4 c = texture2D(uColor, uv); if (c.a <= 0.0) discard; gl_FragColor = c; gl_FragDepth = texture2D(uDepth, uv).r; }\n";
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

// The lights moved into this view's space.
void FillLights(const ViewFrame& f, LightBlock& block) {
    block = LightBlock{};
    if (!Inverse(f.projection, block.inverseProjection)) return;   // no lights then: the headlight
    const int count = f.lightCount < 0 ? 0 : f.lightCount > kMaxLights ? kMaxLights : f.lightCount;
    block.info[0] = float(f.width); block.info[1] = float(f.height); block.info[2] = float(count);
    block.info[3] = f.projection[15] > 0.5f ? 1.0f : 0.0f;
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
        GpuLight& out = block.lights[i];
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
    }
}

bool RenderVulkan(Target& t, const ViewFrame& f, const std::vector<DrawItem>& items, std::string& err) {
    VKCHECK(vkWaitForFences(S.device, 1, &t.fence, VK_TRUE, 2000000000ull));
    VKCHECK(vkResetFences(S.device, 1, &t.fence));
    LightBlock lights;
    FillLights(f, lights);
    std::memcpy(t.lightBuffer.mapped, &lights, sizeof lights);   // the GPU has finished with this view's last frame
    const VkDescriptorImageInfo panorama{S.environmentSampler, S.environmentLevels ? S.environment.view : S.black.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = t.lightSet; write.dstBinding = 1; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &panorama;
    vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
    const VkDescriptorImageInfo sharp{S.environmentSampler, S.environmentLevels ? S.background.view : S.black.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    write.dstBinding = 2; write.pImageInfo = &sharp;
    vkUpdateDescriptorSets(S.device, 1, &write, 0, nullptr);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKCHECK(vkBeginCommandBuffer(t.cmd, &bi));
    VkClearValue clear[3] = {};
    clear[1].color.float32[0] = 1.0f;   // far depth; colour alpha 0 = nothing there, keep the host's pixel
    clear[2].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = S.pass; rb.framebuffer = t.framebuffer; rb.renderArea = {{0, 0}, {uint32_t(t.w), uint32_t(t.h)}}; rb.clearValueCount = 3; rb.pClearValues = clear;
    vkCmdBeginRenderPass(t.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipeline);
    const VkViewport vp{0, 0, float(t.w), float(t.h), 0.0f, 1.0f};
    const VkRect2D sc{{0, 0}, {uint32_t(t.w), uint32_t(t.h)}};
    vkCmdSetViewport(t.cmd, 0, 1, &vp);
    vkCmdSetScissor(t.cmd, 0, 1, &sc);
    vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 1, 1, &t.lightSet, 0, nullptr);
    if (f.showBackground && S.environmentLevels && f.projection[15] < 0.5f) {   // an orthographic view has no sky to look at
        vkCmdBindPipeline(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.backgroundPipeline);
        vkCmdDraw(t.cmd, 3, 1, 0, 0);
        vkCmdBindPipeline(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipeline);
    }
    for (const DrawItem& d : items) {
        const auto found = S.meshes.find(d.mesh);
        if (found == S.meshes.end() || !found->second.indexCount) continue;
        const Mesh& m = found->second;
        Push pc{};
        float modelView[16];
        Multiply(f.view, d.model, modelView);
        Multiply(f.projection, modelView, pc.mvp);
        NormalMatrix(modelView, pc.normal);
        std::memcpy(pc.color, d.color, sizeof pc.color);
        const uint32_t count = d.indexCount ? d.indexCount : m.indexCount;
        if (d.firstIndex > m.indexCount || count > m.indexCount - d.firstIndex) continue;
        const bool bumped = d.normalMap && S.textures.count(d.normalMap) && (d.pbr || d.color[3] > 0.5f);
        const VkDescriptorSet maps = MaterialSet({d.texture, d.normalMap, d.specularMap, d.roughnessMap, d.metallicMap, d.aoMap, d.heightMap});
        if (!maps) continue;
        vkCmdBindDescriptorSets(t.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &maps, 0, nullptr);
        if (d.pbr) {
            const bool deep = d.heightMap && S.textures.count(d.heightMap);
            pc.color[3] = -(1.0f + (bumped ? 1.0f : 0.0f) + ((f.invertNormalY != 0) != (d.invertGreen != 0) ? 2.0f : 0.0f) + (deep ? 4.0f : 0.0f));
            pc.normal[0][3] = d.roughness; pc.normal[1][3] = d.metallic; pc.normal[2][3] = d.heightScale;
        } else {
            const float mode = d.color[3] <= 0.5f ? 0.0f : !bumped ? 1.0f : (f.invertNormalY != 0) != (d.invertGreen != 0) ? 3.0f : 2.0f;
            const float exponent = d.shininess < 0.0f ? 0.0f : d.shininess > 1000.0f ? 1000.0f : std::floor(d.shininess);
            pc.color[3] = mode + 4.0f * exponent;
            for (int k = 0; k < 3; ++k) pc.normal[k][3] = d.specular[k];
        }
        vkCmdPushConstants(t.cmd, S.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(t.cmd, 0, 1, &m.vertices.buffer, &zero);
        vkCmdBindIndexBuffer(t.cmd, m.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(t.cmd, count, 1, d.firstIndex, 0, 0);
    }
    vkCmdEndRenderPass(t.cmd);
    VKCHECK(vkEndCommandBuffer(t.cmd));
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (t.glSignalled) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &t.glDone; si.pWaitDstStageMask = &stage; }
    si.commandBufferCount = 1; si.pCommandBuffers = &t.cmd; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &t.vkDone;
    VKCHECK(vkQueueSubmit(S.queue, 1, &si, t.fence));
    t.glSignalled = false;
    S.inFlight = true;
    return true;
}

}  // namespace

bool InteropSetMesh(uint32_t id, const float* vertices, uint32_t vertexCount, const uint32_t* indices, uint32_t indexCount, std::string& err) {
    if (!InitVulkan(err)) return false;
    Idle();
    if (indices) for (uint32_t i = 0; i < indexCount; ++i) if (indices[i] >= vertexCount) { err = "a triangle index is out of range"; return false; }
    Mesh& m = S.meshes[id];
    if (!vertexCount) { m.indexCount = 0; return true; }
    if (!indices && vertexCount != m.vertexCount) { err = "the vertex count changed without new triangles"; return false; }
    if (!Fill(m.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertices, VkDeviceSize(vertexCount) * 8 * sizeof(float), err)) { m.indexCount = 0; return false; }
    m.vertexCount = vertexCount;
    if (indices) {
        if (indexCount && !Fill(m.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indices, VkDeviceSize(indexCount) * sizeof(uint32_t), err)) { m.indexCount = 0; return false; }
        m.indexCount = indexCount;
    }
    return true;
}

void InteropRemoveMesh(uint32_t id) {
    const auto found = S.meshes.find(id);
    if (found == S.meshes.end()) return;
    Idle();
    DestroyBuffer(found->second.vertices);
    DestroyBuffer(found->second.indices);
    S.meshes.erase(found);
}

void InteropClearMeshes() {
    while (!S.meshes.empty()) InteropRemoveMesh(S.meshes.begin()->first);
}

bool InteropSetTexture(uint32_t id, const uint8_t* rgba, int width, int height, std::string& err) {
    if (!id || !rgba || width < 1 || height < 1 || width > 16384 || height > 16384) { err = "not a usable image"; return false; }
    if (!InitVulkan(err)) return false;
    return UploadTexture(id, rgba, width, height, err);
}

void InteropClearTextures() {
    if (!S.device) return;
    Idle();
    ForgetMaterials();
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
    return true;
}

void InteropClearEnvironment() { S.environmentLevels = 0; }

bool InteropRender(const ViewFrame& f, const std::vector<DrawItem>& items, std::string& err) {
    if (f.width < 1 || f.height < 1) return true;
    if (!InitVulkan(err)) return false;
    GlStateGuard guard;
    glActiveTexture(GL_TEXTURE0);
    const GLuint prog = CompositeProgram(err);
    if (!prog) return false;
    Target* t = GetTarget(f.width, f.height, err);
    if (!t) return false;
    t->lastUse = ++S.frame;
    if (!RenderVulkan(*t, f, items, err)) return false;

    const GLuint textures[2] = {t->img[0].glTexture, t->img[1].glTexture};
    const GLenum layouts[2] = {GL_LAYOUT_GENERAL_EXT, GL_LAYOUT_GENERAL_EXT};
    glWaitSemaphoreEXT(t->glVkDone, 0, nullptr, 2, textures, layouts);

    glDisable(GL_BLEND); glDisable(GL_ALPHA_TEST); glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST);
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
    glBegin(GL_QUADS);
    glVertex2f(-1.0f, -1.0f); glVertex2f(1.0f, -1.0f); glVertex2f(1.0f, 1.0f); glVertex2f(-1.0f, 1.0f);
    glEnd();

    glSignalSemaphoreEXT(t->glGlDone, 0, nullptr, 2, textures, layouts);
    glFlush();   // the signal must reach the driver before Vulkan waits on it
    t->glSignalled = true;
    const GLenum e = glGetError();
    if (e != GL_NO_ERROR) { err = "OpenGL error " + std::to_string(e) + " while compositing"; return false; }
    return true;
}

std::string InteropDeviceName() { return S.deviceName; }

void InteropShutdown() {
    if (S.device) {
        vkDeviceWaitIdle(S.device);
        for (auto& t : S.targets) DestroyTarget(*t);
        S.targets.clear();
        InteropClearMeshes();
        ForgetMaterials();
        for (auto& t : S.textures) DestroyTexture(t.second);
        S.textures.clear();
        DestroyTexture(S.environment);
        DestroyTexture(S.black);
        DestroyTexture(S.background);
        if (S.backgroundPipeline) vkDestroyPipeline(S.device, S.backgroundPipeline, nullptr);
        if (S.environmentSampler) vkDestroySampler(S.device, S.environmentSampler, nullptr);
        if (S.sampler) vkDestroySampler(S.device, S.sampler, nullptr);
        if (S.descriptors) vkDestroyDescriptorPool(S.device, S.descriptors, nullptr);
        if (S.setLayout) vkDestroyDescriptorSetLayout(S.device, S.setLayout, nullptr);
        if (S.lightLayout) vkDestroyDescriptorSetLayout(S.device, S.lightLayout, nullptr);
        if (S.pool) vkDestroyCommandPool(S.device, S.pool, nullptr);
        if (S.pipeline) vkDestroyPipeline(S.device, S.pipeline, nullptr);
        if (S.layout) vkDestroyPipelineLayout(S.device, S.layout, nullptr);
        if (S.pass) vkDestroyRenderPass(S.device, S.pass, nullptr);
        vkDestroyDevice(S.device, nullptr);
    }
    for (auto& p : S.programs) if (wglGetCurrentContext() == p.first) glDeleteProgram(p.second);
    if (S.instance) vkDestroyInstance(S.instance, nullptr);
    if (S.loader) FreeLibrary(S.loader);
    S = State{};
}
