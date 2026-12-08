#include "displace.h"

#include <algorithm>
#include <cmath>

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

// A hash table of pairs of numbers, flat in memory: several times quicker than the standard one, and the splitting is
// mostly looking edges up. No entry is ever taken out.
template <class Value> class PairTable {
public:
    explicit PairTable(size_t expected) { Size(expected); }
    Value* find(uint64_t key) {
        for (size_t i = Slot(key);; i = (i + 1) & mask_) {
            if (keys_[i] == key) return &values_[i];
            if (keys_[i] == kEmpty) return nullptr;
        }
    }
    // the key's value, made (as `made` says) if it was not there
    Value& at(uint64_t key, bool* made = nullptr) {
        if ((count_ + 1) * 2 > keys_.size()) Grow();
        size_t i = Slot(key);
        while (keys_[i] != key && keys_[i] != kEmpty) i = (i + 1) & mask_;
        if (made) *made = keys_[i] == kEmpty;
        if (keys_[i] == kEmpty) { keys_[i] = key; ++count_; }
        return values_[i];
    }
    bool empty() const { return !count_; }
    template <class F> void each(F f) const { for (size_t i = 0; i < keys_.size(); ++i) if (keys_[i] != kEmpty) f(keys_[i], values_[i]); }

private:
    static constexpr uint64_t kEmpty = ~uint64_t(0);
    size_t Slot(uint64_t key) const { return size_t((key * 0x9E3779B97F4A7C15ull) >> 29) & mask_; }
    void Size(size_t expected) {
        size_t size = 16;
        while (size < expected * 2) size *= 2;
        keys_.assign(size, kEmpty);
        values_.assign(size, Value());
        mask_ = size - 1;
        count_ = 0;
    }
    void Grow() {
        const std::vector<uint64_t> keys = std::move(keys_);
        const std::vector<Value> values = std::move(values_);
        Size(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) if (keys[i] != kEmpty) at(keys[i]) = values[i];
    }
    std::vector<uint64_t> keys_;
    std::vector<Value> values_;
    size_t mask_ = 0, count_ = 0;
};

// an edge to be split: how much it is wanted, how many triangles are on it, and the point made in its middle
struct Edge { float want = 0.0f; uint32_t sharing = 0, point = ~0u; };

}  // namespace

void Subdivide(const std::vector<float>& base, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& weld, uint32_t welds,
               const std::vector<DisplaceRange>& ranges, const DisplaceView& view, size_t budget, int most, Subdivision& out) {
    out = Subdivision();
    out.baseNodes = uint32_t(base.size() / 8);
    out.weld = weld;
    out.weld.resize(out.baseNodes, 0);
    out.welds = welds;
    out.nearest = 1e30f;

    // position and UV of every node (the splitting looks at them), and normals, only to tell which nodes of a point are
    // on the same side of a hard edge
    std::vector<float> at(size_t(out.baseNodes) * 5), normals(size_t(out.baseNodes) * 3);
    for (uint32_t n = 0; n < out.baseNodes; ++n) {
        for (int k = 0; k < 3; ++k) { at[size_t(n) * 5 + k] = base[size_t(n) * 8 + k]; normals[size_t(n) * 3 + k] = base[size_t(n) * 8 + 3 + k]; }
        at[size_t(n) * 5 + 3] = base[size_t(n) * 8 + 6]; at[size_t(n) * 5 + 4] = base[size_t(n) * 8 + 7];
    }

    // each range's triangles that may still be split, and those that are done with
    std::vector<std::vector<uint32_t>> active(ranges.size()), done(ranges.size());
    size_t triangles = 0;
    for (size_t r = 0; r < ranges.size(); ++r) {
        const size_t first = (std::min)(size_t(ranges[r].first), indices.size()), last = (std::min)(first + ranges[r].count, indices.size());
        active[r].assign(indices.begin() + first, indices.begin() + last);
        triangles += active[r].size() / 3;
    }

    const float* m = view.clip;
    const float across = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]), upward = std::sqrt(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
    auto key = [](uint32_t a, uint32_t b) { if (a > b) std::swap(a, b); return uint64_t(a) << 32 | b; };
    float pixels = (std::max)(view.pixels, 0.5f);
    // how much an edge wants to be split: above 1 it does
    auto wish = [&](uint32_t a, uint32_t b, const HeightMap& map) {
        const float* p = &at[size_t(a) * 5];
        const float* q = &at[size_t(b) * 5];
        const float du = (q[3] - p[3]) * map.levels[0].width, dv = (q[4] - p[4]) * map.levels[0].height;
        float want = std::sqrt(du * du + dv * dv) / 3.0f;   // three texels: the diagonals of a grid two apart
        if (!view.on || !(want > 1.0f)) return want;
        const float x = 0.5f * (p[0] + q[0]), y = 0.5f * (p[1] + q[1]), z = 0.5f * (p[2] + q[2]);
        const float dx = q[0] - p[0], dy = q[1] - p[1], dz = q[2] - p[2], length = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13], w = m[3] * x + m[7] * y + m[11] * z + m[15];
        const bool seen = w > -length && std::fabs(cx) < 1.2f * w + length * across && std::fabs(cy) < 1.2f * w + length * upward;
        // by the distance to the eye, not the depth: what lies beside or behind the camera is no nearer for that
        const float ex = across > 0.0f ? cx / across : 0.0f, ey = upward > 0.0f ? cy / upward : 0.0f;
        const float distance = std::sqrt(ex * ex + ey * ey + w * w);
        float size = length * upward * view.height * 0.5f / (std::max)(distance, (std::max)(length * 0.25f, 1e-4f));
        if (!seen) size /= 8.0f;   // out of sight: coarse, but there for shadows and reflections
        else out.nearest = (std::min)(out.nearest, distance);
        return (std::min)(want, size / pixels);
    };

    // more asked for than the budget holds: coarser everywhere alike, so that the far ground does not take what the near
    // ground needs. A triangle wanting `w` on its longest edge ends up as about w squared of them.
    for (int attempt = 0; view.on && attempt < 4; ++attempt) {
        double estimate = 0.0;
        for (size_t r = 0; r < ranges.size(); ++r) {
            const Displacement& how = ranges[r].how;
            const bool picture = how.on && how.scale != 0.0f && how.map && !how.map->levels.empty();
            for (size_t t = 0; t + 2 < active[r].size(); t += 3) {
                float want = 1.0f;
                if (picture) for (int k = 0; k < 3; ++k) want = (std::max)(want, wish(active[r][t + k], active[r][t + (k + 1) % 3], *how.map));
                if (std::isfinite(want)) estimate += double((std::min)(want, 256.0f)) * (std::min)(want, 256.0f);
            }
        }
        if (estimate <= double(budget) * 1.1) break;
        pixels *= float((std::min)(std::sqrt(estimate / double((std::max)(budget, size_t(1)))), 4.0));
    }

    bool full = false;
    size_t expected = 1024;   // edges to split in a pass: about twice as many each time at most
    for (int pass = 0; pass < most && !full; ++pass) {
        PairTable<Edge> edges(expected);   // by the two points
        for (size_t r = 0; r < ranges.size(); ++r) {
            const Displacement& how = ranges[r].how;
            if (!how.on || how.scale == 0.0f || !how.map || how.map->levels.empty()) continue;
            const std::vector<uint32_t>& list = active[r];
            for (size_t t = 0; t + 2 < list.size(); t += 3)
                for (int k = 0; k < 3; ++k) {
                    const uint32_t a = list[t + k], b = list[t + (k + 1) % 3];
                    const float want = wish(a, b, *how.map);
                    if (!(want > 1.0f)) continue;
                    Edge& edge = edges.at(key(out.weld[a], out.weld[b]));
                    edge.want = (std::max)(edge.want, want);
                }
        }
        if (edges.empty()) break;
        // the triangles on each wanted edge: one more for each when it is split
        size_t added = 0;
        for (size_t r = 0; r < ranges.size(); ++r)
            for (size_t t = 0; t + 2 < active[r].size(); t += 3)
                for (int k = 0; k < 3; ++k)
                    if (Edge* edge = edges.find(key(out.weld[active[r][t + k]], out.weld[active[r][t + (k + 1) % 3]]))) { ++edge->sharing; ++added; }
        if (triangles + added > budget) {   // the most wanted edges, as far as the budget goes; and that is the end of it
            std::vector<std::pair<float, uint64_t>> order;
            edges.each([&](uint64_t k, const Edge& e) { order.push_back({e.want, k}); });
            std::sort(order.begin(), order.end(), [](const std::pair<float, uint64_t>& a, const std::pair<float, uint64_t>& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
            PairTable<Edge> kept(order.size());
            size_t count = triangles;
            for (const auto& e : order) {
                const Edge edge = *edges.find(e.second);
                if (count + edge.sharing > budget) break;
                count += edge.sharing;
                kept.at(e.second) = edge;
            }
            edges = std::move(kept);
            full = true;
            if (edges.empty()) break;
        }

        PairTable<uint32_t> nodes(added);
        auto halfway = [&](uint32_t a, uint32_t b) {
            bool made = false;
            uint32_t& node = nodes.at(key(a, b), &made);
            if (made) {
                node = uint32_t(out.weld.size());
                Edge& edge = *edges.find(key(out.weld[a], out.weld[b]));
                if (edge.point == ~0u) edge.point = out.welds++;
                out.parents.push_back((std::min)(a, b));
                out.parents.push_back((std::max)(a, b));
                out.weld.push_back(edge.point);
                float middle[8];
                for (int k = 0; k < 5; ++k) middle[k] = 0.5f * (at[size_t(a) * 5 + k] + at[size_t(b) * 5 + k]);
                at.insert(at.end(), middle, middle + 5);
                for (int k = 0; k < 3; ++k) middle[k] = 0.5f * (normals[size_t(a) * 3 + k] + normals[size_t(b) * 3 + k]);
                normals.insert(normals.end(), middle, middle + 3);
            }
            return node;
        };
        expected = added;
        bool any = false;
        for (size_t r = 0; r < ranges.size(); ++r) {
            std::vector<uint32_t> next;
            next.reserve(active[r].size() * 2);
            auto add = [&](uint32_t a, uint32_t b, uint32_t c) { next.push_back(a); next.push_back(b); next.push_back(c); };
            for (size_t t = 0; t + 2 < active[r].size(); t += 3) {
                const uint32_t v[3] = {active[r][t], active[r][t + 1], active[r][t + 2]};
                int marked = 0, count = 0;
                for (int k = 0; k < 3; ++k)
                    if (edges.find(key(out.weld[v[k]], out.weld[v[(k + 1) % 3]]))) { marked |= 1 << k; ++count; }
                if (!count) { done[r].insert(done[r].end(), v, v + 3); continue; }   // its edges will not be asked for again
                any = true;
                triangles += count;
                if (count == 3) {
                    const uint32_t ab = halfway(v[0], v[1]), bc = halfway(v[1], v[2]), ca = halfway(v[2], v[0]);
                    add(v[0], ab, ca); add(ab, v[1], bc); add(ca, bc, v[2]); add(ab, bc, ca);
                } else if (count == 1) {
                    const int k = marked == 1 ? 0 : marked == 2 ? 1 : 2;
                    const uint32_t a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3], ab = halfway(a, b);
                    add(a, ab, c); add(ab, b, c);
                } else {   // two: turn it so that the edge left whole is c to a
                    const int k = !(marked & 4) ? 0 : !(marked & 1) ? 1 : 2;
                    const uint32_t a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3], ab = halfway(a, b), bc = halfway(b, c);
                    add(ab, b, bc);
                    // the four-sided rest, along its shorter diagonal
                    auto apart = [&](uint32_t i, uint32_t j) { float s = 0.0f; for (int n = 0; n < 3; ++n) { const float d = at[size_t(i) * 5 + n] - at[size_t(j) * 5 + n]; s += d * d; } return s; };
                    if (apart(a, bc) <= apart(ab, c)) { add(a, ab, bc); add(a, bc, c); }
                    else { add(a, ab, c); add(ab, bc, c); }
                }
            }
            active[r].swap(next);
        }
        if (!any) break;
        out.level = pass + 1;
    }

    out.ranges.resize(ranges.size());
    for (size_t r = 0; r < ranges.size(); ++r) {
        out.ranges[r].first = uint32_t(out.indices.size());
        out.indices.insert(out.indices.end(), done[r].begin(), done[r].end());
        out.indices.insert(out.indices.end(), active[r].begin(), active[r].end());
        out.ranges[r].count = uint32_t(out.indices.size()) - out.ranges[r].first;
    }

    // a point has a node per polygon corner, of few different normals: a short list per point finds them
    struct Side { int x, y, z; uint32_t group, next; };
    std::vector<uint32_t> first(out.welds, ~0u);
    std::vector<Side> sides;
    sides.reserve(out.welds);
    out.group.resize(out.weld.size());
    for (size_t n = 0; n < out.weld.size(); ++n) {
        const float* d = &normals[n * 3];
        const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), by = length > 1e-12f ? 100.0f / length : 0.0f;
        const int x = int(std::lround(d[0] * by)), y = int(std::lround(d[1] * by)), z = int(std::lround(d[2] * by));
        const uint32_t point = out.weld[n];
        if (point >= out.welds) { out.group[n] = out.groups++; continue; }
        uint32_t side = first[point];
        while (side != ~0u && (sides[side].x != x || sides[side].y != y || sides[side].z != z)) side = sides[side].next;
        if (side == ~0u) {
            sides.push_back({x, y, z, out.groups++, first[point]});
            side = first[point] = uint32_t(sides.size() - 1);
        }
        out.group[n] = sides[side].group;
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

    std::vector<float> amount(split.welds, 0.0f), direction(size_t(split.welds) * 3, 0.0f);
    std::vector<uint32_t> asked(split.welds, 0);
    std::vector<uint8_t> seen(nodes, 0), displaced(split.welds, 0);
    std::vector<float> spacing(nodes, 0.0f);   // the mean length of the edges at a node, in texels
    std::vector<uint32_t> edgesAt(nodes, 0);
    for (size_t r = 0; r < ranges.size() && r < split.ranges.size(); ++r) {
        const Displacement& how = ranges[r].how;
        const size_t first = split.ranges[r].first, end = (std::min)(first + split.ranges[r].count, split.indices.size());
        const bool picture = how.on && how.map && !how.map->levels.empty();
        if (picture)
            for (size_t t = first; t + 2 < end; t += 3)
                for (int k = 0; k < 3; ++k) {
                    const uint32_t a = split.indices[t + k], b = split.indices[t + (k + 1) % 3];
                    const float du = (out[size_t(b) * 8 + 6] - out[size_t(a) * 8 + 6]) * how.map->levels[0].width;
                    const float dv = (out[size_t(b) * 8 + 7] - out[size_t(a) * 8 + 7]) * how.map->levels[0].height;
                    const float length = std::sqrt(du * du + dv * dv);
                    spacing[a] += length; spacing[b] += length; ++edgesAt[a]; ++edgesAt[b];
                }
        for (size_t i = first; i < end; ++i) {
            const uint32_t n = split.indices[i];
            if (seen[n]) continue;
            seen[n] = 1;
            const uint32_t w = split.weld[n];
            float move = 0.0f;
            if (how.on) {
                float h = how.height;
                if (picture) {   // a copy of the picture whose texels are about as far apart as the points: no stray spikes
                    int mip = 0;
                    for (float e = edgesAt[n] ? spacing[n] / float(edgesAt[n]) : 0.0f; e >= 2.0f && std::isfinite(e); e *= 0.5f) ++mip;
                    h = how.map->Sample(out[size_t(n) * 8 + 6], out[size_t(n) * 8 + 7], mip);
                }
                move = (h - how.midlevel) * how.scale;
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
