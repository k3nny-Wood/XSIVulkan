#include "displace.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

void HeightMap::Make(const uint8_t* rgba, int width, int height) {
    levels.clear();
    if (!rgba || width < 1 || height < 1) return;
    Level first;
    first.width = width;
    first.height = height;
    first.value.resize(size_t(width) * height);
    for (size_t i = 0; i < first.value.size(); ++i)
        first.value[i] = (0.2126f * rgba[i * 4] + 0.7152f * rgba[i * 4 + 1] + 0.0722f * rgba[i * 4 + 2]) / 255.0f;
    levels.push_back(std::move(first));
    while (levels.back().width > 1 || levels.back().height > 1) {
        const Level& above = levels.back();
        Level next;
        next.width = (std::max)(above.width / 2, 1);
        next.height = (std::max)(above.height / 2, 1);
        next.value.resize(size_t(next.width) * next.height);
        for (int y = 0; y < next.height; ++y) {
            const int y0 = (std::min)(y * 2, above.height - 1), y1 = (std::min)(y * 2 + 1, above.height - 1);
            for (int x = 0; x < next.width; ++x) {
                const int x0 = (std::min)(x * 2, above.width - 1), x1 = (std::min)(x * 2 + 1, above.width - 1);
                next.value[size_t(y) * next.width + x] = 0.25f * (above.value[size_t(y0) * above.width + x0] + above.value[size_t(y0) * above.width + x1]
                                                                  + above.value[size_t(y1) * above.width + x0] + above.value[size_t(y1) * above.width + x1]);
            }
        }
        levels.push_back(std::move(next));
    }
}

float HeightMap::Sample(float u, float v, int level) const {
    if (levels.empty() || !std::isfinite(u) || !std::isfinite(v)) return 0.0f;
    const Level& l = levels[size_t((std::min)((std::max)(level, 0), int(levels.size()) - 1))];
    const float x = (u - std::floor(u)) * l.width - 0.5f, y = (v - std::floor(v)) * l.height - 0.5f;
    const float left = std::floor(x), low = std::floor(y), tx = x - left, ty = y - low;
    auto wrap = [](int i, int n) { i %= n; return i < 0 ? i + n : i; };
    const int x0 = wrap(int(left), l.width), x1 = wrap(int(left) + 1, l.width), y0 = wrap(int(low), l.height), y1 = wrap(int(low) + 1, l.height);
    const float below = l.value[size_t(y0) * l.width + x0] * (1.0f - tx) + l.value[size_t(y0) * l.width + x1] * tx;
    const float above = l.value[size_t(y1) * l.width + x0] * (1.0f - tx) + l.value[size_t(y1) * l.width + x1] * tx;
    return below * (1.0f - ty) + above * ty;
}

namespace {

// The mean edge of the triangles of a range, in texels of its picture (as the side of a right triangle of the mean area).
float EdgeInTexels(const std::vector<float>& base, const std::vector<uint32_t>& indices, const DisplaceRange& range) {
    if (!range.how.map || range.how.map->levels.empty() || range.count < 3) return 0.0f;
    const HeightMap::Level& picture = range.how.map->levels[0];
    double area = 0.0;
    for (uint32_t t = range.first; t + 2 < range.first + range.count && t + 2 < indices.size(); t += 3) {
        const float* a = &base[size_t(indices[t]) * 8 + 6];
        const float* b = &base[size_t(indices[t + 1]) * 8 + 6];
        const float* c = &base[size_t(indices[t + 2]) * 8 + 6];
        area += 0.5 * std::fabs(double(b[0] - a[0]) * (c[1] - a[1]) - double(c[0] - a[0]) * (b[1] - a[1]));
    }
    area *= double(picture.width) * picture.height / double(range.count / 3);
    return std::isfinite(area) ? float(std::sqrt(2.0 * area)) : 0.0f;
}

}  // namespace

int DisplaceLevel(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<DisplaceRange>& ranges, size_t budget, int most) {
    float edge = 0.0f;
    for (const DisplaceRange& r : ranges)
        if (r.how.on && r.how.scale != 0.0f) edge = (std::max)(edge, EdgeInTexels(base, indices, r));
    size_t triangles = indices.size() / 3;
    int level = 0;
    while (level < most && edge > 2.0f && triangles && triangles * 4 <= budget) {
        triangles *= 4;
        edge *= 0.5f;
        ++level;
    }
    return level;
}

void Subdivide(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& weld, uint32_t welds, int level, Subdivision& out) {
    out = Subdivision();
    out.level = level;
    out.baseNodes = uint32_t(base.size() / 8);
    out.weld = weld;
    out.weld.resize(out.baseNodes, 0);
    out.welds = welds;
    out.indices = indices;

    // normals of the split mesh, only to tell which nodes of a point are on the same side of a hard edge
    std::vector<float> normals(size_t(out.baseNodes) * 3);
    for (uint32_t n = 0; n < out.baseNodes; ++n) for (int k = 0; k < 3; ++k) normals[size_t(n) * 3 + k] = base[size_t(n) * 8 + 3 + k];

    auto key = [](uint32_t a, uint32_t b) { if (a > b) std::swap(a, b); return uint64_t(a) << 32 | b; };
    for (int step = 0; step < level; ++step) {
        std::unordered_map<uint64_t, uint32_t> nodes, points;
        nodes.reserve(out.indices.size());
        points.reserve(out.indices.size());
        auto halfway = [&](uint32_t a, uint32_t b) {
            const auto made = nodes.emplace(key(a, b), uint32_t(out.weld.size()));
            if (made.second) {
                const uint32_t one = out.weld[a], two = out.weld[b];
                const auto point = points.emplace(key(one, two), out.welds);
                if (point.second) ++out.welds;
                out.parents.push_back((std::min)(a, b));
                out.parents.push_back((std::max)(a, b));
                out.weld.push_back(point.first->second);
                for (int k = 0; k < 3; ++k) normals.push_back(0.5f * (normals[size_t(a) * 3 + k] + normals[size_t(b) * 3 + k]));
            }
            return made.first->second;
        };
        std::vector<uint32_t> split;
        split.reserve(out.indices.size() * 4);
        for (size_t t = 0; t + 2 < out.indices.size(); t += 3) {
            const uint32_t a = out.indices[t], b = out.indices[t + 1], c = out.indices[t + 2];
            const uint32_t ab = halfway(a, b), bc = halfway(b, c), ca = halfway(c, a);
            const uint32_t four[12] = {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca};
            split.insert(split.end(), four, four + 12);
        }
        out.indices.swap(split);
    }

    struct Side { uint32_t point; int x, y, z; bool operator==(const Side& o) const { return point == o.point && x == o.x && y == o.y && z == o.z; } };
    struct SideHash { size_t operator()(const Side& s) const { return size_t(s.point) * 73856093u ^ size_t(s.x) * 19349663u ^ size_t(s.y) * 83492791u ^ size_t(s.z) * 2654435761u; } };
    std::unordered_map<Side, uint32_t, SideHash> sides;
    sides.reserve(out.weld.size());
    out.group.resize(out.weld.size());
    for (size_t n = 0; n < out.weld.size(); ++n) {
        const float* d = &normals[n * 3];
        const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), by = length > 1e-12f ? 100.0f / length : 0.0f;
        const Side side{out.weld[n], int(std::lround(d[0] * by)), int(std::lround(d[1] * by)), int(std::lround(d[2] * by))};
        const auto found = sides.emplace(side, out.groups);
        if (found.second) ++out.groups;
        out.group[n] = found.first->second;
    }
}

void Displace(const Subdivision& split, const std::vector<float>& base, const std::vector<DisplaceRange>& ranges, std::vector<float>& out) {
    const size_t nodes = split.weld.size();
    out.assign(nodes * 8, 0.0f);
    std::copy(base.begin(), base.begin() + (std::min)(base.size(), size_t(split.baseNodes) * 8), out.begin());
    for (size_t n = split.baseNodes; n < nodes; ++n) {
        const size_t a = split.parents[(n - split.baseNodes) * 2], b = split.parents[(n - split.baseNodes) * 2 + 1];
        for (int k = 0; k < 8; ++k) out[n * 8 + k] = 0.5f * (out[a * 8 + k] + out[b * 8 + k]);
    }

    const size_t times = size_t(1) << (2 * split.level);
    std::vector<float> amount(split.welds, 0.0f), direction(size_t(split.welds) * 3, 0.0f);
    std::vector<uint32_t> asked(split.welds, 0);
    std::vector<uint8_t> seen(nodes, 0), displaced(split.welds, 0);
    for (const DisplaceRange& r : ranges) {
        // a copy of the picture whose texels are about as far apart as the points of the split mesh: no stray spikes
        const DisplaceRange part{uint32_t(size_t(r.first) * times), uint32_t(size_t(r.count) * times), r.how};
        int mip = 0;
        if (r.how.on) for (float edge = EdgeInTexels(out, split.indices, part); edge >= 2.0f && std::isfinite(edge); edge *= 0.5f) ++mip;
        const size_t end = (std::min)(size_t(part.first) + part.count, split.indices.size());
        for (size_t i = part.first; i < end; ++i) {
            const uint32_t n = split.indices[i];
            if (seen[n]) continue;
            seen[n] = 1;
            const uint32_t w = split.weld[n];
            float move = 0.0f;
            if (r.how.on) {
                const float h = r.how.map ? r.how.map->Sample(out[size_t(n) * 8 + 6], out[size_t(n) * 8 + 7], mip) : r.how.height;
                move = (h - r.how.midlevel) * r.how.scale;
                displaced[w] = 1;
            }
            amount[w] += move;
            ++asked[w];
            const float* d = &out[size_t(n) * 8 + 3];
            for (int k = 0; k < 3; ++k) direction[size_t(w) * 3 + k] += d[k];
        }
    }
    for (size_t n = 0; n < nodes; ++n) {
        const uint32_t w = split.weld[n];
        if (!displaced[w] || !asked[w]) continue;
        const float* d = &direction[size_t(w) * 3];
        const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (length < 1e-12f) continue;
        const float move = amount[w] / float(asked[w]) / length;
        for (int k = 0; k < 3; ++k) out[n * 8 + k] += d[k] * move;
    }

    // new normals from the moved triangles, for the points that were displaced
    std::vector<float> faces(size_t(split.groups) * 3, 0.0f);
    for (size_t t = 0; t + 2 < split.indices.size(); t += 3) {
        const float* a = &out[size_t(split.indices[t]) * 8];
        const float* b = &out[size_t(split.indices[t + 1]) * 8];
        const float* c = &out[size_t(split.indices[t + 2]) * 8];
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float face[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        for (int corner = 0; corner < 3; ++corner) {
            float* sum = &faces[size_t(split.group[split.indices[t + corner]]) * 3];
            for (int k = 0; k < 3; ++k) sum[k] += face[k];
        }
    }
    for (size_t n = 0; n < nodes; ++n) {
        if (!displaced[split.weld[n]]) continue;
        const float* f = &faces[size_t(split.group[n]) * 3];
        const float length = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        if (length < 1e-20f) continue;
        float* d = &out[n * 8 + 3];
        const float by = (f[0] * d[0] + f[1] * d[1] + f[2] * d[2] < 0.0f ? -1.0f : 1.0f) / length;   // on the side the old one was
        for (int k = 0; k < 3; ++k) d[k] = f[k] * by;
    }
}
