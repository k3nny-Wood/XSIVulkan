// True displacement on the graphics card (included by interop.cpp inside its namespace): a mesh's triangles are split
// and moved by compute shaders, straight into the buffers it is drawn from. split.comp and displace.comp.

struct GpuCorner { float p[3], uv[2]; uint32_t n, d; float density; };
struct GpuTriangle { GpuCorner v[3]; uint32_t base; };
struct GpuSeam { float a[3], b[3], ownA[2], ownB[2], otherA[2], otherB[2]; uint32_t own, other; };
struct GpuBase { float u[3], v[3]; uint32_t seam[3]; float corner[3][3]; uint32_t point[3]; };
struct GpuGroups { uint32_t x, y, z, count; };
struct GpuCounts { GpuGroups list[3]; uint32_t nearest, overflow; };
// a picture of heights as it lies on the mesh
struct GpuPicture { uint64_t heights; uint32_t levels; float bias; float tile[4]; uint32_t level[16][4]; };
struct GpuMaterial { float scale, midlevel; uint32_t picture, blended; float texels[2]; uint32_t spare[2]; GpuPicture layer[3]; };   // layers: below, above, mask
struct GpuSettings { float clip[16]; float across, upward, height, pixels; uint32_t viewOn, capacity; float coarse; uint32_t spare; };   // then a GpuMaterial a range
struct GpuPush { uint64_t settings, from, to, done, counts, bases, seams, vertices, indices, moves; uint32_t list, last, first, count, material; };
static_assert(sizeof(GpuTriangle) == 100 && sizeof(GpuSeam) == 64 && sizeof(GpuBase) == 84 && sizeof(GpuPicture) == 288 && sizeof(GpuMaterial) == 896 && sizeof(GpuSettings) == 96 && sizeof(GpuPush) == 104, "as in split.glsl");
constexpr uint32_t kGpuGroup = 256;

// as Pack in split.glsl
uint32_t PackDirection(const float d[3]) {
    const float sum = (std::max)(std::fabs(d[0]) + std::fabs(d[1]) + std::fabs(d[2]), 1e-20f);
    float x = d[0] / sum, y = d[1] / sum;
    if (d[2] < 0.0f) {
        const float ox = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
        y = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = ox;
    }
    auto snorm = [](float v) { return uint32_t(uint16_t(int16_t(std::lround((std::min)((std::max)(v, -1.0f), 1.0f) * 32767.0f)))); };
    return snorm(x) | snorm(y) << 16;
}

struct GpuHeights { std::shared_ptr<const HeightMap> map; Buffer buffer; };

// What of a mesh stays while only the camera changes.
struct GpuInputCache {
    uint64_t stamp = 0;
    Buffer start, bases, seams;
    std::vector<uint32_t> from;                  // where each range's triangles begin in `start`
    std::vector<float> density;                  // per point
    struct Node { uint32_t node, point, range; };
    std::vector<Node> nodes;                     // one for each node in use: what the corners move by comes from these
    float coarse = 0.0f;                         // how the last split's budget came out; 0: not split yet
};

struct GpuSplitter {
    VkPipelineLayout layout{};
    VkPipeline split{}, displace{};
    Buffer work[2], done, counts, settings, moves, none;
    std::map<uint32_t, GpuInputCache> inputs;   // by mesh
    std::vector<GpuHeights> heights;
} G;

void ForgetGpuInput(uint32_t id) {
    const auto found = G.inputs.find(id);
    if (found == G.inputs.end()) return;
    for (Buffer* b : {&found->second.start, &found->second.bases, &found->second.seams}) DestroyBuffer(*b);
    G.inputs.erase(found);
}

// the lists and pictures used while splitting (hundreds of MB): they are made again when needed
void FreeGpuWork() {
    for (Buffer* b : {&G.work[0], &G.work[1], &G.done, &G.counts, &G.settings, &G.moves, &G.none}) DestroyBuffer(*b);
    while (!G.inputs.empty()) ForgetGpuInput(G.inputs.begin()->first);
    for (GpuHeights& h : G.heights) DestroyBuffer(h.buffer);
    G.heights.clear();
}

void DestroyGpuSplit() {
    FreeGpuWork();
    if (G.split) vkDestroyPipeline(S.device, G.split, nullptr);
    if (G.displace) vkDestroyPipeline(S.device, G.displace, nullptr);
    if (G.layout) vkDestroyPipelineLayout(S.device, G.layout, nullptr);
    G = GpuSplitter{};
}

bool ComputePipeline(const uint32_t* words, size_t size, VkPipeline& out, std::string& err) {
    VkShaderModuleCreateInfo mc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mc.codeSize = size; mc.pCode = words;
    VkShaderModule module{};
    VKCHECK(vkCreateShaderModule(S.device, &mc, nullptr, &module));
    VkComputePipelineCreateInfo pc{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pc.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pc.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; pc.stage.module = module; pc.stage.pName = "main";
    pc.layout = G.layout;
    const VkResult r = vkCreateComputePipelines(S.device, VK_NULL_HANDLE, 1, &pc, nullptr, &out);
    vkDestroyShaderModule(S.device, module, nullptr);
    VKCHECK(r);
    return true;
}

bool EnsureGpuSplit(std::string& err) {
    if (G.displace) return true;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuPush)};
    VkPipelineLayoutCreateInfo lc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lc.pushConstantRangeCount = 1; lc.pPushConstantRanges = &range;
    VKCHECK(vkCreatePipelineLayout(S.device, &lc, nullptr, &G.layout));
    return ComputePipeline(k_split_comp, sizeof k_split_comp, G.split, err) && ComputePipeline(k_displace_comp, sizeof k_displace_comp, G.displace, err);
}

// A buffer the processor writes and the shaders read; on the card where it can be (see Fill).
bool GpuInput(Buffer& b, const void* data, VkDeviceSize size, std::string& err) {
    return Fill(b, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, data, size, err);
}

// `record` puts commands in; they are run and waited for.
template <class F> bool RunNow(F record, std::string& err) {
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = S.pool; ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ca.commandBufferCount = 1;
    VkCommandBuffer c{};
    VKCHECK(vkAllocateCommandBuffers(S.device, &ca, &c));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkResult r = vkBeginCommandBuffer(c, &bi);
    if (r == VK_SUCCESS) {
        record(c);
        r = vkEndCommandBuffer(c);
    }
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1; si.pCommandBuffers = &c;
    if (r == VK_SUCCESS) r = vkQueueSubmit(S.queue, 1, &si, VK_NULL_HANDLE);
    if (r == VK_SUCCESS) r = vkQueueWaitIdle(S.queue);
    vkFreeCommandBuffers(S.device, S.pool, 1, &c);
    VKCHECK(r);
    return true;
}

// the parts of a mesh's preparation that do not depend on the camera
bool PrepareGpuInput(GpuInputCache& in, const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, const uint32_t* weld, uint32_t welds,
                     const std::vector<DisplaceRange>& ranges, std::string& err) {
    const uint32_t triangles = indexCount / 3;
    auto pictured = [](const Displacement& how) { return how.on && how.scale != 0.0f && how.map && !how.map->levels.empty(); };
    std::vector<uint32_t> material(triangles, ~0u);   // the range each triangle is in
    for (size_t r = 0; r < ranges.size(); ++r)
        for (uint32_t i = ranges[r].first; i + 2 < ranges[r].first + ranges[r].count && i + 2 < indexCount; i += 3) material[i / 3] = uint32_t(r);
    in.nodes.clear();

    // what each point agrees on: how many texels a unit of length is around it, and the way it moves
    std::vector<float> texels(welds, 0.0f), lengths(welds, 0.0f), direction(size_t(welds) * 3, 0.0f);
    std::vector<float>& density = in.density;
    density.assign(welds, 0.0f);
    std::vector<uint8_t> counted(nodes, 0);
    for (uint32_t t = 0; t < triangles; ++t) {
        if (material[t] == ~0u) continue;
        const Displacement& how = ranges[material[t]].how;
        for (int k = 0; k < 3; ++k) {
            const uint32_t i = indices[t * 3 + k], j = indices[t * 3 + (k + 1) % 3];
            if (!counted[i]) {
                counted[i] = 1;
                in.nodes.push_back({i, weld[i], material[t]});
                for (int c = 0; c < 3; ++c) direction[size_t(weld[i]) * 3 + c] += base[size_t(i) * 8 + 3 + c];
            }
            if (!pictured(how)) continue;
            const float* a = base + size_t(i) * 8;
            const float* b = base + size_t(j) * 8;
            float size[2];
            how.Texels(size);
            const float du = (b[6] - a[6]) * size[0], dv = (b[7] - a[7]) * size[1];
            const float length = std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
            for (uint32_t end : {weld[i], weld[j]}) { texels[end] += std::sqrt(du * du + dv * dv); lengths[end] += length; }
        }
    }
    for (uint32_t w = 0; w < welds; ++w) density[w] = lengths[w] > 0.0f ? texels[w] / lengths[w] : 0.0f;

    // each triangle's own: the slopes of u and v over it, and its corners
    std::vector<GpuBase> bases((std::max)(triangles, 1u), GpuBase{});
    for (uint32_t t = 0; t < triangles; ++t) {
        GpuBase& g = bases[t];
        const float* v[3];
        for (int k = 0; k < 3; ++k) {
            const uint32_t i = indices[t * 3 + k];
            v[k] = base + size_t(i) * 8;
            g.seam[k] = ~0u;
            for (int c = 0; c < 3; ++c) g.corner[k][c] = v[k][c];
            g.point[k] = weld[i];
        }
        float e1[3], e2[3];
        for (int k = 0; k < 3; ++k) { e1[k] = v[1][k] - v[0][k]; e2[k] = v[2][k] - v[0][k]; }
        auto cross = [](const float a[3], const float b[3], float c[3]) { c[0] = a[1] * b[2] - a[2] * b[1]; c[1] = a[2] * b[0] - a[0] * b[2]; c[2] = a[0] * b[1] - a[1] * b[0]; };
        float n[3], second[3], first[3];
        cross(e1, e2, n);
        const float square = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        if (!(square > 0.0f)) continue;
        cross(e2, n, second);   // across e2: grows along e1 alone
        cross(n, e1, first);
        const float du1 = v[1][6] - v[0][6], dv1 = v[1][7] - v[0][7], du2 = v[2][6] - v[0][6], dv2 = v[2][7] - v[0][7];
        for (int k = 0; k < 3; ++k) {
            g.u[k] = (du1 * second[k] + du2 * first[k]) / square;
            g.v[k] = (dv1 * second[k] + dv2 * first[k]) / square;
        }
    }

    // the seams: sides shared by two triangles that would move the points along them differently
    struct Side { uint64_t edge; uint32_t triangle, k; };
    std::vector<Side> sides;
    sides.reserve(size_t(triangles) * 3);
    for (uint32_t t = 0; t < triangles; ++t) {
        if (material[t] == ~0u) continue;
        for (uint32_t k = 0; k < 3; ++k) {
            uint32_t a = weld[indices[t * 3 + k]], b = weld[indices[t * 3 + (k + 1) % 3]];
            if (a > b) std::swap(a, b);
            sides.push_back({uint64_t(a) << 32 | b, t, k});
        }
    }
    std::sort(std::execution::par, sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.edge < b.edge || (a.edge == b.edge && a.triangle < b.triangle); });
    std::vector<GpuSeam> seams;
    auto ends = [&](const Side& side, uint32_t& low, uint32_t& high) {
        low = indices[side.triangle * 3 + side.k];
        high = indices[side.triangle * 3 + (side.k + 1) % 3];
        if (weld[low] > weld[high]) std::swap(low, high);
    };
    auto alike = [&](uint32_t a, uint32_t b) {   // do two ranges move a point with the same UVs alike?
        if (a == b) return true;
        const Displacement& x = ranges[a].how;
        const Displacement& y = ranges[b].how;
        return x.Same(y);
    };
    for (size_t first = 0, next = 0; first < sides.size(); first = next) {
        for (next = first + 1; next < sides.size() && sides[next].edge == sides[first].edge;) ++next;
        if (next - first < 2) continue;
        uint32_t a0, b0, a1, b1;
        ends(sides[first], a0, b0);
        ends(sides[first + 1], a1, b1);
        const uint32_t one = material[sides[first].triangle], two = material[sides[first + 1].triangle];
        auto uv = [&](uint32_t i) { return base + size_t(i) * 8 + 6; };
        if (alike(one, two) && uv(a0)[0] == uv(a1)[0] && uv(a0)[1] == uv(a1)[1] && uv(b0)[0] == uv(b1)[0] && uv(b0)[1] == uv(b1)[1]) continue;
        for (int side = 0; side < 2; ++side) {
            GpuSeam g{};
            const uint32_t ownA = side ? a1 : a0, ownB = side ? b1 : b0, otherA = side ? a0 : a1, otherB = side ? b0 : b1;
            for (int c = 0; c < 3; ++c) { g.a[c] = base[size_t(a0) * 8 + c]; g.b[c] = base[size_t(b0) * 8 + c]; }
            for (int c = 0; c < 2; ++c) { g.ownA[c] = uv(ownA)[c]; g.ownB[c] = uv(ownB)[c]; g.otherA[c] = uv(otherA)[c]; g.otherB[c] = uv(otherB)[c]; }
            g.own = side ? two : one; g.other = side ? one : two;
            const Side& at = sides[first + side];
            bases[at.triangle].seam[at.k] = uint32_t(seams.size());
            seams.push_back(g);
        }
    }
    if (seams.empty()) seams.push_back(GpuSeam{});
    // the mesh's triangles, range by range
    std::vector<GpuTriangle> start;
    std::vector<uint32_t>& from = in.from;
    from.assign(ranges.size() + 1, 0);
    start.reserve(triangles);
    for (size_t r = 0; r < ranges.size(); ++r) {
        from[r] = uint32_t(start.size());
        for (uint32_t i = ranges[r].first; i + 2 < ranges[r].first + ranges[r].count && i + 2 < indexCount; i += 3) {
            GpuTriangle t{};
            for (int k = 0; k < 3; ++k) {
                const uint32_t node = indices[i + k], w = weld[node];
                const float* v = base + size_t(node) * 8;
                for (int c = 0; c < 3; ++c) t.v[k].p[c] = v[c];
                t.v[k].uv[0] = v[6]; t.v[k].uv[1] = v[7];
                t.v[k].n = PackDirection(v + 3);
                t.v[k].d = PackDirection(&direction[size_t(w) * 3]);
                t.v[k].density = density[w];
            }
            t.base = i / 3;
            start.push_back(t);
        }
    }
    from[ranges.size()] = uint32_t(start.size());

    if (start.empty()) start.push_back(GpuTriangle{});
    return GpuInput(in.start, start.data(), start.size() * sizeof(GpuTriangle), err) && GpuInput(in.bases, bases.data(), bases.size() * sizeof(GpuBase), err)
           && GpuInput(in.seams, seams.data(), seams.size() * sizeof(GpuSeam), err);
}

bool DisplaceOnCard(GpuInputCache& in, Mesh& m, const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, uint32_t welds,
                    const std::vector<DisplaceRange>& ranges, const DisplaceView& view, uint32_t budget, int most, GpuDisplaced& out, std::string& err) {
    const uint32_t triangles = indexCount / 3;
    auto pictured = [](const Displacement& how) { return how.on && how.scale != 0.0f && how.map && !how.map->levels.empty(); };
    const std::vector<uint32_t>& from = in.from;
    const std::vector<float>& density = in.density;

    const float pixels = DisplacePixels(base, nodes, indices, indexCount, ranges, view, budget);
    const bool limited = view.on && pixels > (std::max)(view.pixels, 0.5f) * 1.001f;   // the budget sets the detail
    const float* clip = view.clip;
    const float across = std::sqrt(clip[0] * clip[0] + clip[4] * clip[4] + clip[8] * clip[8]);
    const float upward = std::sqrt(clip[1] * clip[1] + clip[5] * clip[5] + clip[9] * clip[9]);

    // what the mesh's own corners move by: the average of what the nodes there ask for (as displace.comp, `apart`)
    std::vector<float> asking(in.nodes.size(), 0.0f);
    std::vector<uint32_t> order(in.nodes.size());
    std::iota(order.begin(), order.end(), 0u);
    std::for_each(std::execution::par, order.begin(), order.end(), [&](uint32_t at) {
            const GpuInputCache::Node& node = in.nodes[at];
            const Displacement& how = ranges[node.range].how;
            const uint32_t w = node.point;
            const float* v = base + size_t(node.node) * 8;
            float move = 0.0f;
            if (pictured(how)) {
                float apart = 2.5f;
                if (view.on) {
                    const float cx = clip[0] * v[0] + clip[4] * v[1] + clip[8] * v[2] + clip[12], cy = clip[1] * v[0] + clip[5] * v[1] + clip[9] * v[2] + clip[13];
                    const float cw = clip[3] * v[0] + clip[7] * v[1] + clip[11] * v[2] + clip[15];
                    const bool seen = cw > 0.0f && std::fabs(cx) < 1.2f * cw && std::fabs(cy) < 1.2f * cw;
                    const float ex = across > 0.0f ? cx / across : 0.0f, ey = upward > 0.0f ? cy / upward : 0.0f;
                    apart = (std::max)(apart, 0.5f * pixels * std::sqrt(ex * ex + ey * ey + cw * cw) / (std::max)(upward * view.height * 0.5f, 1e-6f) * density[w] * (seen ? 1.0f : 8.0f));
                }
                move = (how.Sample(v[6], v[7], std::log2(apart)) - how.midlevel) * how.scale;
            } else if (how.on) move = (how.height - how.midlevel) * how.scale;
            asking[at] = move;
    });
    std::vector<float> amount((std::max)(welds, 1u), 0.0f);
    std::vector<uint32_t> asked(welds, 0);
    for (size_t at = 0; at < in.nodes.size(); ++at) { amount[in.nodes[at].point] += asking[at]; ++asked[in.nodes[at].point]; }
    for (uint32_t w = 0; w < welds; ++w) if (asked[w]) amount[w] /= float(asked[w]);
    if (!GpuInput(G.moves, amount.data(), amount.size() * sizeof(float), err)) return false;

    // the height pictures, kept on the card
    auto heightsOf = [&](const std::shared_ptr<const HeightMap>& map) -> Buffer* {
        for (GpuHeights& h : G.heights) if (h.map == map) return &h.buffer;
        std::vector<float> all;
        for (size_t l = 0; l < map->levels.size() && l < 16; ++l) all.insert(all.end(), map->levels[l].value.begin(), map->levels[l].value.end());
        G.heights.push_back({map, Buffer{}});
        if (!GpuInput(G.heights.back().buffer, all.data(), all.size() * sizeof(float), err)) { G.heights.pop_back(); return nullptr; }
        return &G.heights.back().buffer;
    };
    // pictures nothing else holds any more are let go of
    for (size_t h = 0; h < G.heights.size();) {
        if (G.heights[h].map.use_count() > 1) { ++h; continue; }
        DestroyBuffer(G.heights[h].buffer);
        G.heights.erase(G.heights.begin() + h);
    }
    const float zero = 0.0f;
    if (!GpuInput(G.none, &zero, sizeof zero, err)) return false;
    std::vector<uint8_t> settings(sizeof(GpuSettings) + (std::max)(ranges.size(), size_t(1)) * sizeof(GpuMaterial), 0);
    GpuSettings head{};
    std::memcpy(head.clip, view.clip, sizeof head.clip);
    head.across = across; head.upward = upward; head.height = view.height; head.pixels = pixels;
    head.viewOn = view.on ? 1 : 0;
    head.coarse = limited && in.coarse > 0.0f ? in.coarse : 1.0f;
    head.capacity = (std::max)(budget + budget / 8, triangles * 2 + 64);
    for (size_t r = 0; r < ranges.size(); ++r) {
        const Displacement& how = ranges[r].how;
        GpuMaterial g{};
        g.picture = pictured(how) ? 1 : 0;
        g.blended = g.picture && how.Blended() ? 1 : 0;
        g.scale = how.on ? how.scale : 0.0f;
        g.midlevel = g.picture ? how.midlevel : how.height - how.midlevel;   // without a picture the shader moves by midlevel * scale
        how.Texels(g.texels);
        const std::shared_ptr<const HeightMap>* pictures[3] = {&how.map, &how.mapB, &how.mask};
        const float* tiles[3] = {how.tile, how.tileB, how.tileMask};
        for (int k = 0; k < 3; ++k) {
            GpuPicture& p = g.layer[k];
            const bool used = g.picture && (k == 0 || g.blended);
            const Buffer* heights = used ? heightsOf(*pictures[k]) : &G.none;
            if (!heights) return false;
            p.heights = AddressOf(*heights);
            std::memcpy(p.tile, tiles[k], sizeof p.tile);
            if (!used) continue;
            const HeightMap& map = **pictures[k];
            p.bias = how.Bias(map, tiles[k]);
            uint32_t first = 0;
            for (size_t l = 0; l < map.levels.size() && l < 16; ++l) {
                p.level[l][0] = uint32_t(map.levels[l].width); p.level[l][1] = uint32_t(map.levels[l].height); p.level[l][2] = first;
                first += uint32_t(map.levels[l].value.size());
                p.levels = uint32_t(l + 1);
            }
        }
        std::memcpy(settings.data() + sizeof(GpuSettings) + r * sizeof(GpuMaterial), &g, sizeof g);
    }

    const uint32_t capacity = head.capacity;
    const VkDeviceSize list = VkDeviceSize(capacity) * sizeof(GpuTriangle);
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (!MakeDeviceBuffer(G.work[0], storage, list, err) || !MakeDeviceBuffer(G.work[1], storage, list, err) || !MakeDeviceBuffer(G.done, storage, list, err)) return false;

    std::vector<uint32_t> finished(ranges.size(), 0);   // how long the finished list was after each range
    GpuCounts* counts = nullptr;
    const int passes = (std::min)((std::max)(most, 0), 24);
    for (int attempt = 0; attempt < 12; ++attempt) {
        GpuCounts fresh{};
        for (GpuGroups& g : fresh.list) g = {0, 1, 1, 0};
        fresh.nearest = 0x7f7fffffu;
        if (!Fill(G.counts, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | storage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, &fresh, sizeof fresh, err)) return false;
        counts = static_cast<GpuCounts*>(G.counts.mapped);
        std::memcpy(settings.data(), &head, sizeof head);
        if (!GpuInput(G.settings, settings.data(), settings.size(), err)) return false;
        for (size_t r = 0; r < ranges.size(); ++r) {
            const uint32_t count = from[r + 1] - from[r];
            if (count) {
                counts->list[0] = {(count + kGpuGroup - 1) / kGpuGroup, 1, 1, count};
                counts->list[1] = {0, 1, 1, 0};
                const bool ran = RunNow([&](VkCommandBuffer c) {
                    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, G.split);
                    GpuPush push{};
                    push.settings = AddressOf(G.settings); push.done = AddressOf(G.done); push.counts = AddressOf(G.counts);
                    push.bases = AddressOf(in.bases); push.seams = AddressOf(in.seams); push.moves = AddressOf(G.moves);
                    const VkPipelineStageFlags compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, transfer = VK_PIPELINE_STAGE_TRANSFER_BIT, indirect = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
                    for (int pass = 0; pass <= passes; ++pass) {
                        const uint32_t read = uint32_t(pass & 1);
                        BuildBarrier(c, compute | VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, transfer, VK_ACCESS_TRANSFER_WRITE_BIT);
                        const GpuGroups empty{0, 1, 1, 0};
                        vkCmdUpdateBuffer(c, G.counts.buffer, (1 - read) * sizeof(GpuGroups), sizeof empty, &empty);
                        BuildBarrier(c, transfer | compute, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, compute | indirect,
                                     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
                        push.from = pass == 0 ? AddressOf(in.start) + uint64_t(from[r]) * sizeof(GpuTriangle) : AddressOf(G.work[(pass + 1) & 1]);
                        push.to = AddressOf(G.work[pass & 1]);
                        push.list = read;
                        push.last = pass == passes ? 1 : 0;
                        vkCmdPushConstants(c, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
                        vkCmdDispatchIndirect(c, G.counts.buffer, read * sizeof(GpuGroups));
                    }
                    BuildBarrier(c, compute, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
                }, err);
                if (!ran) return false;
            }
            finished[r] = (std::min)(counts->list[2].count, capacity);
        }
        // the estimate of what fits can be well out: aim again with what came out this time
        const float came = ranges.empty() ? 0.0f : float(finished.back()) / float((std::max)(budget, 1u));
        if (!counts->overflow) {
            const float aim = head.coarse * std::sqrt((std::max)(came, 0.05f) / 0.97f);
            const bool wasted = limited && came < 0.85f && in.coarse == 0.0f && attempt < 2;
            in.coarse = limited ? (std::min)((std::max)(aim, 0.3f), 8.0f) : 0.0f;
            if (!wasted) break;
            head.coarse = in.coarse;
            continue;
        }
        if (attempt == 11) { err = "the displaced mesh does not fit its triangle budget"; return false; }
        head.coarse *= view.on ? 1.2f : 1.4f;
    }

    const uint32_t total = ranges.empty() ? 0 : finished.back();
    out = GpuDisplaced();
    out.triangles = total;
    out.pixels = pixels * head.coarse;
    std::memcpy(&out.nearest, &counts->nearest, sizeof out.nearest);

    // the mesh's buffers, on the card only, and the corners moved into them
    DestroyBuffer(m.vertices);
    DestroyBuffer(m.indices);
    m.vertexCount = m.indexCount = 0;
    if (!total) return true;
    const VkBufferUsageFlags geometry = storage | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (!MakeDeviceBuffer(m.vertices, geometry | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VkDeviceSize(total) * 3 * 8 * sizeof(float), err) ||
        !MakeDeviceBuffer(m.indices, geometry | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, VkDeviceSize(total) * 3 * sizeof(uint32_t), err)) return false;
    if (!RunNow([&](VkCommandBuffer c) {
            vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, G.displace);
            GpuPush push{};
            push.settings = AddressOf(G.settings); push.done = AddressOf(G.done); push.counts = AddressOf(G.counts);
            push.bases = AddressOf(in.bases); push.seams = AddressOf(in.seams); push.moves = AddressOf(G.moves);
            push.vertices = AddressOf(m.vertices); push.indices = AddressOf(m.indices);
            uint32_t first = 0;
            for (size_t r = 0; r < ranges.size(); ++r) {
                push.first = first; push.count = finished[r] - first; push.material = uint32_t(r);
                first = finished[r];
                if (!push.count) continue;
                vkCmdPushConstants(c, G.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, &push);
                vkCmdDispatch(c, (push.count + kGpuGroup - 1) / kGpuGroup, 1, 1);
            }
            BuildBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
        }, err)) return false;
    uint32_t first = 0;
    for (size_t r = 0; r < ranges.size(); ++r) { out.ranges.push_back({first * 3, (finished[r] - first) * 3}); first = finished[r]; }
    m.vertexCount = m.indexCount = total * 3;
    return true;
}
