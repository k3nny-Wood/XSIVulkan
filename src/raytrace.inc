// Ray tracing (included by interop.cpp inside its namespace; after ISX's vk_raytrace.inc): an acceleration structure per
// drawn mesh part, rebuilt when the mesh changes, and one per view over the items of the frame, for ray queries.

struct GpuSurface {   // as in rt.glsl
    uint64_t vertices, indices;
    float color[4];
    uint32_t range[4];
    float values[4];
    float tile[4], tileB[4], tileMask[4];
};

// A buffer on the GPU only, with an address.
bool MakeDeviceBuffer(Buffer& b, VkBufferUsageFlags usage, VkDeviceSize size, std::string& err) {
    if (size <= b.capacity) return true;
    DestroyBuffer(b);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size = size; bc.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT; bc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VKCHECK(vkCreateBuffer(S.device, &bc, nullptr, &b.buffer));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(S.device, b.buffer, &req);
    VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags};
    ai.allocationSize = req.size; ai.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) { err = "no device-local memory type"; return false; }
    VKCHECK(vkAllocateMemory(S.device, &ai, nullptr, &b.memory));
    VKCHECK(vkBindBufferMemory(S.device, b.buffer, b.memory, 0));
    b.capacity = size;
    return true;
}

uint64_t AddressOf(const Buffer& b) {
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = b.buffer;
    return vkGetBufferDeviceAddress(S.device, &info);
}

void DestroyStructure(Structure& a) {
    if (a.handle) vkDestroyAccelerationStructureKHR(S.device, a.handle, nullptr);
    DestroyBuffer(a.storage);
    DestroyBuffer(a.scratch);
    a = Structure{};
}

// A structure that a frame still in flight may trace through (another view's TLAS points at it) is not destroyed at once: it waits in
// S.retired until every frame submitted before it was let go has finished. Each target waits only for its own fence, so without this a
// view growing a shared structure freed it under another view's running frame.
void RetireStructure(Structure& a) {
    if (a.handle || a.storage.buffer || a.scratch.buffer) S.retired.emplace_back(S.submits, a);
    a = Structure{};
}

// Frees what no running frame can use: a structure let go at serial r is safe when no target has a frame pending that was submitted at
// or before r (a target records only after its previous frame is over, so at most its last submit is pending). `everything`: the queue
// is known to be idle.
void FreeRetired(bool everything) {
    if (S.retired.empty()) return;
    uint64_t pendingFrom = UINT64_MAX;   // the earliest submit that may still be running
    if (!everything)
        for (const auto& t : S.targets)
            if (t->fence && t->lastSubmit && vkGetFenceStatus(S.device, t->fence) != VK_SUCCESS) pendingFrom = (std::min)(pendingFrom, t->lastSubmit);
    size_t kept = 0;
    for (auto& r : S.retired) {
        if (everything || r.first < pendingFrom) DestroyStructure(r.second);
        else S.retired[kept++] = r;
    }
    S.retired.resize(kept);
}

// Lets go of the mesh parts no view traces any more: a part whose mesh is gone, one left behind by a change of the mesh (a part is
// rebuilt before any use once its version is old, so after a round of the views, `views` frames, nobody needed it: a re-split or new
// clusters moved the ranges), and one not traced for a long while.
void PruneParts(size_t views) {
    const unsigned long long round = views ? views : 1, forgotten = 1000;
    for (auto it = S.parts.begin(); it != S.parts.end();) {
        const auto mesh = S.meshes.find(std::get<0>(it->first));
        const unsigned long long idle = S.frame - it->second.lastUse;
        const bool gone = mesh == S.meshes.end() || !mesh->second.indexCount;
        const bool stale = !gone && it->second.version != mesh->second.version && idle > round;
        if (gone || stale || idle > forgotten) { RetireStructure(it->second); it = S.parts.erase(it); }
        else ++it;
    }
}

// Records the (re)building of one structure from a geometry; the structure is made anew when it has to grow.
bool Build(VkCommandBuffer c, Structure& a, VkAccelerationStructureTypeKHR type, const VkAccelerationStructureGeometryKHR& geometry, uint32_t primitives, uint32_t offset, std::string& err) {
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    info.type = type; info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1; info.pGeometries = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(S.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &primitives, &sizes);
    if (!a.handle || sizes.accelerationStructureSize > a.storage.capacity || sizes.buildScratchSize + 256 > a.scratch.capacity) {
        RetireStructure(a);   // (another view's frame may still trace through the old one)
        if (!MakeDeviceBuffer(a.storage, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, sizes.accelerationStructureSize, err) ||
            !MakeDeviceBuffer(a.scratch, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, sizes.buildScratchSize + 256, err)) return false;
        VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        ci.buffer = a.storage.buffer; ci.size = a.storage.capacity; ci.type = type;
        VKCHECK(vkCreateAccelerationStructureKHR(S.device, &ci, nullptr, &a.handle));
        VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        ai.accelerationStructure = a.handle;
        a.address = vkGetAccelerationStructureDeviceAddressKHR(S.device, &ai);
    }
    info.dstAccelerationStructure = a.handle;
    info.scratchData.deviceAddress = (AddressOf(a.scratch) + 255) & ~uint64_t(255);
    VkAccelerationStructureBuildRangeInfoKHR range{primitives, offset, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
    vkCmdBuildAccelerationStructuresKHR(c, 1, &info, &ranges);
    return true;
}

void BuildBarrier(VkCommandBuffer c, VkPipelineStageFlags from, VkAccessFlags written, VkPipelineStageFlags to, VkAccessFlags read) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = written; b.dstAccessMask = read;
    vkCmdPipelineBarrier(c, from, to, 0, 1, &b, 0, nullptr, 0, nullptr);
}

// Records everything the rays of this frame need and fills the view's ray tracing set. `usable` is false when there is
// nothing to trace against.
bool PrepareRays(Target& t, const std::vector<DrawItem>& items, bool seeThrough, bool& usable, std::string& err) {
    usable = false;
    const VkPipelineStageFlags build = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, shade = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    const VkAccessFlags wrote = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, reads = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<GpuSurface> surfaces;
    std::vector<VkDescriptorImageInfo> maps;
    std::map<uint32_t, uint32_t> slot;   // texture id -> place in the array
    for (const auto& tex : S.textures) {
        if (maps.size() >= kRayTextures) break;
        slot[tex.first] = uint32_t(maps.size());
        maps.push_back({S.sampler, tex.second.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    }
    while (maps.size() < kRayTextures) maps.push_back(maps[0]);   // slot 0 is the white pixel
    BuildBarrier(t.cmd, shade | build, wrote, build, reads | wrote);
    for (const DrawItem& d : items) {
        const auto found = S.meshes.find(d.mesh);
        if (found == S.meshes.end() || !found->second.indexCount) continue;
        Mesh& m = found->second;
        const uint32_t count = d.indexCount ? d.indexCount : m.indexCount;
        if (d.firstIndex > m.indexCount || count > m.indexCount - d.firstIndex || count < 3) continue;
        Structure& a = S.parts[std::make_tuple(d.mesh, d.firstIndex, count)];
        a.lastUse = S.frame;
        if (a.version != m.version) {
            VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
            g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR; g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
            VkAccelerationStructureGeometryTrianglesDataKHR& tri = g.geometry.triangles;
            tri.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; tri.vertexData.deviceAddress = AddressOf(m.vertices); tri.vertexStride = 8 * sizeof(float);
            tri.maxVertex = m.vertexCount - 1; tri.indexType = VK_INDEX_TYPE_UINT32; tri.indexData.deviceAddress = AddressOf(m.indices);
            if (!Build(t.cmd, a, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, g, count / 3, d.firstIndex * uint32_t(sizeof(uint32_t)), err)) return false;
            a.version = m.version;
        }
        VkAccelerationStructureInstanceKHR i{};
        for (int r = 0; r < 3; ++r) for (int col = 0; col < 4; ++col) i.transform.matrix[r][col] = d.model[col * 4 + r];
        const bool glass = seeThrough && Transmits(d);
        i.instanceCustomIndex = uint32_t(surfaces.size()); i.mask = glass ? 2 : 1;   // only the rays through glass see glass
        i.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
        i.accelerationStructureReference = a.address;
        instances.push_back(i);
        GpuSurface s{};
        s.vertices = AddressOf(m.vertices); s.indices = AddressOf(m.indices);
        std::memcpy(s.color, d.color, 3 * sizeof(float));
        s.color[3] = d.pbr ? 2.0f : d.color[3] > 0.5f ? 1.0f : 0.0f;
        s.range[0] = d.firstIndex; s.range[1] = slot.count(d.texture) ? slot[d.texture] : 0;
        if (slot.count(d.textureB) && slot.count(d.mask) && d.textureB && d.mask) { s.range[2] = slot[d.textureB]; s.range[3] = slot[d.mask]; }
        std::memcpy(s.tile, d.tile, sizeof s.tile); std::memcpy(s.tileB, d.tileB, sizeof s.tileB); std::memcpy(s.tileMask, d.tileMask, sizeof s.tileMask);
        s.values[0] = d.roughness; s.values[1] = d.pbr ? d.metallic : 0.0f;
        s.values[2] = d.ior < 1.0f ? 1.45f : d.ior; s.values[3] = glass ? 1.0f : 0.0f;
        surfaces.push_back(s);
    }
    PruneParts(S.targets.size());
    if (instances.empty()) return true;
    if (!Fill(t.instances, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, instances.data(), instances.size() * sizeof instances[0], err) ||
        !Fill(t.surfaces, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, surfaces.data(), surfaces.size() * sizeof surfaces[0], err)) return false;
    BuildBarrier(t.cmd, build, wrote, build, reads | wrote);
    VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR; g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    g.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    g.geometry.instances.data.deviceAddress = AddressOf(t.instances);
    if (!Build(t.cmd, t.scene, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, g, uint32_t(instances.size()), 0, err)) return false;
    BuildBarrier(t.cmd, build, wrote, shade, reads);

    VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    as.accelerationStructureCount = 1; as.pAccelerationStructures = &t.scene.handle;
    const VkDescriptorBufferInfo buffer{t.surfaces.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    w[0].pNext = &as; w[0].dstSet = t.raySet; w[0].dstBinding = 0; w[0].descriptorCount = 1; w[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    w[1].dstSet = t.raySet; w[1].dstBinding = 1; w[1].descriptorCount = 1; w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[1].pBufferInfo = &buffer;
    w[2].dstSet = t.raySet; w[2].dstBinding = 2; w[2].descriptorCount = kRayTextures; w[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[2].pImageInfo = maps.data();
    vkUpdateDescriptorSets(S.device, 3, w, 0, nullptr);
    usable = true;
    return true;
}
