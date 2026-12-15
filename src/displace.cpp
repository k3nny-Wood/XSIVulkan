#include "displace.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <intrin.h>
#include <memory>
#include <numeric>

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

void HeightMap::MakeColour(const uint8_t* rgba, int width, int height) {
    levels.clear();
    channels = 3;
    if (!rgba || width < 1 || height < 1) return;
    Level first;
    first.width = width;
    first.height = height;
    first.value.resize(size_t(width) * height * 3);
    for (size_t i = 0; i < size_t(width) * height; ++i)
        for (int k = 0; k < 3; ++k) first.value[i * 3 + k] = rgba[i * 4 + k] / 255.0f;
    levels.push_back(std::move(first));
    while (levels.back().width > 1 || levels.back().height > 1) {
        const Level& above = levels.back();
        Level next;
        next.width = (std::max)(above.width / 2, 1);
        next.height = (std::max)(above.height / 2, 1);
        next.value.resize(size_t(next.width) * next.height * 3);
        for (int y = 0; y < next.height; ++y) {
            const int y0 = (std::min)(y * 2, above.height - 1), y1 = (std::min)(y * 2 + 1, above.height - 1);
            for (int x = 0; x < next.width; ++x) {
                const int x0 = (std::min)(x * 2, above.width - 1), x1 = (std::min)(x * 2 + 1, above.width - 1);
                for (int k = 0; k < 3; ++k)
                    next.value[(size_t(y) * next.width + x) * 3 + k] = 0.25f * (above.value[(size_t(y0) * above.width + x0) * 3 + k] + above.value[(size_t(y0) * above.width + x1) * 3 + k]
                                                                                + above.value[(size_t(y1) * above.width + x0) * 3 + k] + above.value[(size_t(y1) * above.width + x1) * 3 + k]);
            }
        }
        levels.push_back(std::move(next));
    }
}

void HeightMap::SampleColour(float u, float v, int level, float out[3]) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (levels.empty() || channels != 3 || !std::isfinite(u) || !std::isfinite(v)) return;
    const Level& l = levels[size_t((std::min)((std::max)(level, 0), int(levels.size()) - 1))];
    const float x = (u - std::floor(u)) * l.width - 0.5f, y = (v - std::floor(v)) * l.height - 0.5f;
    const float left = std::floor(x), low = std::floor(y), tx = x - left, ty = y - low;
    auto wrap = [](int i, int n) { i %= n; return i < 0 ? i + n : i; };
    const int x0 = wrap(int(left), l.width), x1 = wrap(int(left) + 1, l.width), y0 = wrap(int(low), l.height), y1 = wrap(int(low) + 1, l.height);
    for (int k = 0; k < 3; ++k) {
        const float below = l.value[(size_t(y0) * l.width + x0) * 3 + k] * (1.0f - tx) + l.value[(size_t(y0) * l.width + x1) * 3 + k] * tx;
        const float above = l.value[(size_t(y1) * l.width + x0) * 3 + k] * (1.0f - tx) + l.value[(size_t(y1) * l.width + x1) * 3 + k] * tx;
        out[k] = below * (1.0f - ty) + above * ty;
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

void Displacement::Texels(float size[2]) const {
    size[0] = size[1] = 1.0f;
    if (!map || map->levels.empty()) return;
    size[0] = map->levels[0].width * std::fabs(tile[0]);
    size[1] = map->levels[0].height * std::fabs(tile[1]);
    if (!Blended()) return;
    size[0] = (std::max)(size[0], mapB->levels[0].width * std::fabs(tileB[0]));
    size[1] = (std::max)(size[1], mapB->levels[0].height * std::fabs(tileB[1]));
}

float Displacement::Bias(const HeightMap& picture, const float tiling[4]) const {
    float size[2];
    Texels(size);
    const float own = (std::max)(picture.levels[0].width * std::fabs(tiling[0]), picture.levels[0].height * std::fabs(tiling[1]));
    const float finest = (std::max)(size[0], size[1]);
    return own > 0.0f && finest > 0.0f ? std::log2(own / finest) : 0.0f;
}

float Displacement::Sample(float u, float v, float lod) const {
    if (!map || map->levels.empty()) return height;
    auto read = [&](const HeightMap& picture, const float tiling[4]) {
        const float l = (std::min)((std::max)(lod + Bias(picture, tiling), 0.0f), float(picture.levels.size() - 1));
        const int level = int(l);
        const float x = u * tiling[0] + tiling[2], y = v * tiling[1] + tiling[3];
        float h = picture.Sample(x, y, level);
        if (l > float(level)) h += (picture.Sample(x, y, level + 1) - h) * (l - float(level));
        return h;
    };
    const float a = read(*map, tile);
    if (!Blended()) return a;
    const float where = (std::min)((std::max)(read(*mask, tileMask), 0.0f), 1.0f);
    return a + (read(*mapB, tileB) - a) * where;
}

void Displacement::SampleVector(float u, float v, float lod, float out[3]) const {
    out[0] = out[1] = out[2] = 0.0f;
    if (!map || map->levels.empty()) return;
    const float l = (std::min)((std::max)(lod + Bias(*map, tile), 0.0f), float(map->levels.size() - 1));
    const int level = int(l);
    const float x = u * tile[0] + tile[2], y = v * tile[1] + tile[3];
    float a[3], b[3];
    map->SampleColour(x, y, level, a);
    if (l > float(level)) { map->SampleColour(x, y, level + 1, b); for (int k = 0; k < 3; ++k) a[k] += (b[k] - a[k]) * (l - float(level)); }
    for (int k = 0; k < 3; ++k) out[k] = a[k];
}

bool Displacement::Same(const Displacement& o) const {
    return vector == o.vector && space == o.space && std::equal(world, world + 9, o.world) && on == o.on && map == o.map && mapB == o.mapB && mask == o.mask && scale == o.scale && midlevel == o.midlevel && height == o.height
           && std::equal(tile, tile + 4, o.tile) && std::equal(tileB, tileB + 4, o.tileB) && std::equal(tileMask, tileMask + 4, o.tileMask);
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

// an edge to be split: how much it is wanted (below nothing: the budget does not reach it), how many triangles are on it,
// and the point made in its middle
struct Edge { float want = 0.0f; uint32_t sharing = 0, point = ~0u; };

// The work is shared between the processor's cores: items are taken in pieces of a fixed size, so that what comes out
// does not depend on how many cores there are.
constexpr size_t kPiece = 4096;
size_t Pieces(size_t count) { return (count + kPiece - 1) / kPiece; }

// f(which) for each of `count` jobs, side by side
template <class F> void Together(size_t count, F f) {
    if (count < 2) { if (count) f(size_t(0)); return; }
    std::vector<uint32_t> jobs(count);
    std::iota(jobs.begin(), jobs.end(), 0u);
    std::for_each(std::execution::par, jobs.begin(), jobs.end(), [&](uint32_t job) { f(size_t(job)); });
}
// f(piece, begin, end) for the pieces of `count` items
template <class F> void InPieces(size_t count, F f) {
    Together(Pieces(count), [&](size_t piece) { f(piece, piece * kPiece, (std::min)(count, (piece + 1) * kPiece)); });
}

// The edge tables are in many parts, by bits of the key's hash that a part's own table does not use: each part can be
// filled by a core of its own.
constexpr size_t kShards = 64;
size_t Shard(uint64_t key) { return size_t((key * 0x9E3779B97F4A7C15ull) >> 58); }

// What a range's triangles have for the parts of a table, up to one item for each corner: found by many cores at once,
// kept in one piece of memory, and taken part by part in the triangles' order.
template <class Item> class Binned {
public:
    // f(triangle, give) calls give(item) for what the triangle has; Item has a `key`
    template <class F> Binned(size_t triangles, F f) : pieces_(Pieces(triangles)), items_(new Item[triangles * 3]), start_(pieces_ * (kShards + 1), 0) {
        InPieces(triangles, [&](size_t piece, size_t begin, size_t stop) {
            thread_local std::vector<Item> found;
            found.clear();
            uint32_t* start = &start_[piece * (kShards + 1)];
            for (size_t t = begin; t < stop; ++t) f(t, [&](const Item& item) { found.push_back(item); ++start[Shard(item.key) + 1]; });
            for (size_t shard = 0; shard < kShards; ++shard) start[shard + 1] += start[shard];
            uint32_t next[kShards];
            for (size_t shard = 0; shard < kShards; ++shard) next[shard] = start[shard];
            for (const Item& item : found) items_[begin * 3 + next[Shard(item.key)]++] = item;
        });
    }
    size_t count(size_t shard) const {
        size_t n = 0;
        for (size_t piece = 0; piece < pieces_; ++piece) n += start_[piece * (kShards + 1) + shard + 1] - start_[piece * (kShards + 1) + shard];
        return n;
    }
    template <class F> void each(size_t shard, F f) const {
        for (size_t piece = 0; piece < pieces_; ++piece)
            for (uint32_t i = start_[piece * (kShards + 1) + shard]; i < start_[piece * (kShards + 1) + shard + 1]; ++i) f(items_[piece * kPiece * 3 + i]);
    }

private:
    size_t pieces_;
    std::unique_ptr<Item[]> items_;
    std::vector<uint32_t> start_;
};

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
    auto wish = [&](uint32_t a, uint32_t b, const float texels[2], float& nearest) {
        const float* p = &at[size_t(a) * 5];
        const float* q = &at[size_t(b) * 5];
        const float du = (q[3] - p[3]) * texels[0], dv = (q[4] - p[4]) * texels[1];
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
        else nearest = (std::min)(nearest, distance);
        return (std::min)(want, size / pixels);
    };

    // more asked for than the budget holds: coarser everywhere alike, so that the far ground does not take what the near
    // ground needs. A triangle wanting `w` on its longest edge ends up as about w squared of them.
    auto pictured = [&](size_t r) {
        const Displacement& how = ranges[r].how;
        return how.on && how.scale != 0.0f && how.map && !how.map->levels.empty();
    };
    for (int attempt = 0; view.on && attempt < 4; ++attempt) {
        double estimate = 0.0;
        for (size_t r = 0; r < ranges.size(); ++r) {
            const std::vector<uint32_t>& list = active[r];
            const bool picture = pictured(r);
            float texels[2];
            ranges[r].how.Texels(texels);
            std::vector<double> sum(Pieces(list.size() / 3), 0.0);
            std::vector<float> nearest(sum.size(), 1e30f);
            InPieces(list.size() / 3, [&](size_t piece, size_t begin, size_t stop) {
                for (size_t t = begin * 3; t < stop * 3; t += 3) {
                    float want = 1.0f;
                    if (picture) for (int k = 0; k < 3; ++k) want = (std::max)(want, wish(list[t + k], list[t + (k + 1) % 3], texels, nearest[piece]));
                    if (std::isfinite(want)) sum[piece] += double((std::min)(want, 256.0f)) * (std::min)(want, 256.0f);
                }
            });
            for (size_t piece = 0; piece < sum.size(); ++piece) { estimate += sum[piece]; out.nearest = (std::min)(out.nearest, nearest[piece]); }
        }
        if (estimate <= double(budget) * 1.1) break;
        pixels *= float((std::min)(std::sqrt(estimate / double((std::max)(budget, size_t(1)))), 4.0));
    }

    struct Wanted { uint64_t key; float want; };
    struct Middle { uint64_t key; Edge* edge; };
    bool full = false;
    for (int pass = 0; pass < most && !full; ++pass) {
        // the edges that want splitting, by their two points
        std::vector<PairTable<Edge>> edges(kShards, PairTable<Edge>(8));
        for (size_t r = 0; r < ranges.size(); ++r) {
            if (!pictured(r)) continue;
            float texels[2];
            ranges[r].how.Texels(texels);
            const std::vector<uint32_t>& list = active[r];
            std::vector<float> nearest(Pieces(list.size() / 3), 1e30f);
            const Binned<Wanted> found(list.size() / 3, [&](size_t triangle, auto give) {
                for (int k = 0; k < 3; ++k) {
                    const uint32_t a = list[triangle * 3 + k], b = list[triangle * 3 + (k + 1) % 3];
                    const float want = wish(a, b, texels, nearest[triangle / kPiece]);
                    if (want > 1.0f) give(Wanted{key(out.weld[a], out.weld[b]), want});
                }
            });
            for (float n : nearest) out.nearest = (std::min)(out.nearest, n);
            Together(kShards, [&](size_t shard) {
                if (edges[shard].empty()) edges[shard] = PairTable<Edge>(found.count(shard) / 2 + 8);
                found.each(shard, [&](const Wanted& w) {
                    Edge& edge = edges[shard].at(w.key);
                    edge.want = (std::max)(edge.want, w.want);
                });
            });
        }
        bool none = true;
        for (const PairTable<Edge>& table : edges) none = none && table.empty();
        if (none) break;

        // each triangle's edges among them, and the triangles on each: one more for each when it is split
        std::vector<std::vector<Edge*>> on(ranges.size());
        size_t added = 0;
        for (size_t r = 0; r < ranges.size(); ++r) {
            const std::vector<uint32_t>& list = active[r];
            on[r].assign(list.size(), nullptr);
            std::vector<size_t> found(Pieces(list.size() / 3), 0);
            InPieces(list.size() / 3, [&](size_t piece, size_t begin, size_t stop) {
                for (size_t t = begin * 3; t < stop * 3; t += 3)
                    for (int k = 0; k < 3; ++k) {
                        const uint64_t at_ = key(out.weld[list[t + k]], out.weld[list[t + (k + 1) % 3]]);
                        if (Edge* edge = edges[Shard(at_)].find(at_)) {
                            _InterlockedIncrement(reinterpret_cast<volatile long*>(&edge->sharing));
                            on[r][t + k] = edge;
                            ++found[piece];
                        }
                    }
            });
            for (size_t n : found) added += n;
        }
        if (triangles + added > budget) {   // the most wanted edges, as far as the budget goes; and that is the end of it
            struct Ask { float want; uint64_t key; Edge* edge; };
            std::vector<Ask> order;
            for (PairTable<Edge>& table : edges) table.each([&](uint64_t k, const Edge& e) { order.push_back({e.want, k, table.find(k)}); });
            std::sort(std::execution::par, order.begin(), order.end(), [](const Ask& a, const Ask& b) { return a.want > b.want || (a.want == b.want && a.key < b.key); });
            size_t count = triangles, taken = 0;
            for (; taken < order.size() && count + order[taken].edge->sharing <= budget; ++taken) count += order[taken].edge->sharing;
            for (size_t i = taken; i < order.size(); ++i) order[i].edge->want = -1.0f;
            full = true;
            if (!taken) break;
        }
        auto split = [](const Edge* edge) { return edge && edge->want > 0.0f; };

        // the middle point of each edge
        uint32_t points[kShards] = {};
        Together(kShards, [&](size_t shard) {
            edges[shard].each([&](uint64_t k, const Edge& e) { if (e.want > 0.0f) edges[shard].find(k)->point = points[shard]++; });
        });
        uint32_t firstPoint[kShards];
        for (size_t shard = 0; shard < kShards; ++shard) { firstPoint[shard] = out.welds; out.welds += points[shard]; }
        Together(kShards, [&](size_t shard) {
            edges[shard].each([&](uint64_t k, const Edge& e) { if (e.want > 0.0f) edges[shard].find(k)->point += firstPoint[shard]; });
        });

        // the new nodes: one for each pair of nodes with a split edge between them (two sides of a seam have their own)
        std::vector<PairTable<uint32_t>> nodes(kShards, PairTable<uint32_t>(8));
        std::vector<std::vector<Middle>> made(kShards);
        for (size_t r = 0; r < ranges.size(); ++r) {
            const std::vector<uint32_t>& list = active[r];
            const Binned<Middle> found(list.size() / 3, [&](size_t triangle, auto give) {
                for (int k = 0; k < 3; ++k) {
                    Edge* edge = on[r][triangle * 3 + k];
                    if (split(edge)) give(Middle{key(list[triangle * 3 + k], list[triangle * 3 + (k + 1) % 3]), edge});
                }
            });
            Together(kShards, [&](size_t shard) {
                if (nodes[shard].empty()) nodes[shard] = PairTable<uint32_t>(found.count(shard) / 2 + 8);
                found.each(shard, [&](const Middle& m) {
                    bool fresh = false;
                    uint32_t& number = nodes[shard].at(m.key, &fresh);
                    if (fresh) { number = uint32_t(made[shard].size()); made[shard].push_back(m); }
                });
            });
        }
        uint32_t firstNode[kShards];
        uint32_t count = uint32_t(out.weld.size());
        for (size_t shard = 0; shard < kShards; ++shard) { firstNode[shard] = count; count += uint32_t(made[shard].size()); }
        if (count == out.weld.size()) break;
        out.parents.resize(size_t(count - out.baseNodes) * 2);
        out.weld.resize(count);
        at.resize(size_t(count) * 5);
        normals.resize(size_t(count) * 3);
        Together(kShards, [&](size_t shard) {
            for (size_t i = 0; i < made[shard].size(); ++i) {
                const size_t node = firstNode[shard] + i;
                const uint32_t a = uint32_t(made[shard][i].key >> 32), b = uint32_t(made[shard][i].key);   // the lower first
                out.parents[(node - out.baseNodes) * 2] = a;
                out.parents[(node - out.baseNodes) * 2 + 1] = b;
                out.weld[node] = made[shard][i].edge->point;
                for (int k = 0; k < 5; ++k) at[node * 5 + k] = 0.5f * (at[size_t(a) * 5 + k] + at[size_t(b) * 5 + k]);
                for (int k = 0; k < 3; ++k) normals[node * 3 + k] = 0.5f * (normals[size_t(a) * 3 + k] + normals[size_t(b) * 3 + k]);
            }
        });
        out.levels.push_back(count);
        auto halfway = [&](uint32_t a, uint32_t b) {
            const uint64_t pair = key(a, b);
            const size_t shard = Shard(pair);
            return firstNode[shard] + *nodes[shard].find(pair);
        };

        // the triangles: first how many each piece makes, then writing them into their places
        for (size_t r = 0; r < ranges.size(); ++r) {
            const std::vector<uint32_t>& list = active[r];
            const size_t pieces = Pieces(list.size() / 3);
            std::vector<size_t> more(pieces + 1, 0), rest(pieces + 1, 0);   // indices to split on, and done with
            InPieces(list.size() / 3, [&](size_t piece, size_t begin, size_t stop) {
                for (size_t t = begin * 3; t < stop * 3; t += 3) {
                    const int marked = int(split(on[r][t])) + int(split(on[r][t + 1])) + int(split(on[r][t + 2]));
                    if (marked) more[piece + 1] += size_t(marked + 1) * 3; else rest[piece + 1] += 3;
                }
            });
            for (size_t piece = 0; piece < pieces; ++piece) { more[piece + 1] += more[piece]; rest[piece + 1] += rest[piece]; }
            std::vector<uint32_t> next(more[pieces]);
            const size_t before = done[r].size();
            done[r].resize(before + rest[pieces]);
            InPieces(list.size() / 3, [&](size_t piece, size_t begin, size_t stop) {
                uint32_t* to = next.data() + more[piece];
                uint32_t* kept = done[r].data() + before + rest[piece];
                auto add = [&](uint32_t a, uint32_t b, uint32_t c) { *to++ = a; *to++ = b; *to++ = c; };
                for (size_t t = begin * 3; t < stop * 3; t += 3) {
                    const uint32_t v[3] = {list[t], list[t + 1], list[t + 2]};
                    int marked = 0, sides = 0;
                    for (int k = 0; k < 3; ++k)
                        if (split(on[r][t + k])) { marked |= 1 << k; ++sides; }
                    if (!sides) { for (int k = 0; k < 3; ++k) *kept++ = v[k]; continue; }   // its edges will not be asked for again
                    if (sides == 3) {
                        const uint32_t ab = halfway(v[0], v[1]), bc = halfway(v[1], v[2]), ca = halfway(v[2], v[0]);
                        add(v[0], ab, ca); add(ab, v[1], bc); add(ca, bc, v[2]); add(ab, bc, ca);
                    } else if (sides == 1) {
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
            });
            triangles += (next.size() + rest[pieces] - list.size()) / 3;
            active[r].swap(next);
        }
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

float DisplacePixels(const float* base, uint32_t nodes, const uint32_t* indices, uint32_t indexCount, const std::vector<DisplaceRange>& ranges,
                     const DisplaceView& view, size_t budget) {
    const float* m = view.clip;
    const float across = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]), upward = std::sqrt(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
    float pixels = (std::max)(view.pixels, 0.5f);
    for (int attempt = 0; view.on && attempt < 4; ++attempt) {
        double estimate = 0.0;
        for (const DisplaceRange& r : ranges) {
            const Displacement& how = r.how;
            const bool picture = how.on && how.scale != 0.0f && how.map && !how.map->levels.empty();
            float texels[2];
            how.Texels(texels);
            for (size_t t = r.first; t + 2 < size_t(r.first) + r.count && t + 2 < indexCount; t += 3) {
                float most = 1.0f;
                for (int k = 0; picture && k < 3; ++k) {
                    if (indices[t + k] >= nodes || indices[t + (k + 1) % 3] >= nodes) continue;
                    const float* p = base + size_t(indices[t + k]) * 8;
                    const float* q = base + size_t(indices[t + (k + 1) % 3]) * 8;
                    const float du = (q[6] - p[6]) * texels[0], dv = (q[7] - p[7]) * texels[1];
                    float want = std::sqrt(du * du + dv * dv) / 3.0f;
                    const float x = 0.5f * (p[0] + q[0]), y = 0.5f * (p[1] + q[1]), z = 0.5f * (p[2] + q[2]);
                    const float dx = q[0] - p[0], dy = q[1] - p[1], dz = q[2] - p[2], length = std::sqrt(dx * dx + dy * dy + dz * dz);
                    const float cx = m[0] * x + m[4] * y + m[8] * z + m[12], cy = m[1] * x + m[5] * y + m[9] * z + m[13], w = m[3] * x + m[7] * y + m[11] * z + m[15];
                    const bool seen = w > -length && std::fabs(cx) < 1.2f * w + length * across && std::fabs(cy) < 1.2f * w + length * upward;
                    const float ex = across > 0.0f ? cx / across : 0.0f, ey = upward > 0.0f ? cy / upward : 0.0f;
                    float size = length * upward * view.height * 0.5f / (std::max)(std::sqrt(ex * ex + ey * ey + w * w), (std::max)(length * 0.25f, 1e-4f));
                    if (!seen) size /= 8.0f;
                    most = (std::max)(most, (std::min)(want, size / pixels));
                }
                if (std::isfinite(most)) estimate += double((std::min)(most, 256.0f)) * (std::min)(most, 256.0f);
            }
        }
        if (estimate <= double(budget) * 1.1) break;
        pixels *= float((std::min)(std::sqrt(estimate / double((std::max)(budget, size_t(1)))), 4.0));
    }
    return pixels;
}

void Displace(const Subdivision& split, const std::vector<float>& base, const std::vector<DisplaceRange>& ranges, std::vector<float>& out) {
    const size_t nodes = split.weld.size();
    out.assign(nodes * 8, 0.0f);
    std::copy(base.begin(), base.begin() + (std::min)(base.size(), size_t(split.baseNodes) * 8), out.begin());
    size_t from = split.baseNodes;
    for (uint32_t upto : split.levels) {   // a pass's nodes lie between nodes of the passes before
        InPieces(upto - from, [&](size_t, size_t begin, size_t stop) {
            for (size_t n = from + begin; n < from + stop; ++n) {
                const size_t a = split.parents[(n - split.baseNodes) * 2], b = split.parents[(n - split.baseNodes) * 2 + 1];
                for (int k = 0; k < 8; ++k) out[n * 8 + k] = 0.5f * (out[a * 8 + k] + out[b * 8 + k]);
            }
        });
        from = upto;
    }

    bool vectors = false;
    for (const DisplaceRange& r : ranges) vectors = vectors || (r.how.on && r.how.vector && r.how.map && !r.how.map->levels.empty());
    std::vector<float> offset(vectors ? size_t(split.welds) * 3 : 0, 0.0f);   // what vector displacements ask for, summed per point
    std::vector<float> tangent(vectors ? nodes * 3 : 0, 0.0f), bitangent(vectors ? nodes * 3 : 0, 0.0f);   // along u and along v on the surface
    std::vector<float> amount(split.welds, 0.0f), direction(size_t(split.welds) * 3, 0.0f);
    std::vector<uint32_t> asked(split.welds, 0);
    std::vector<uint8_t> seen(nodes, 0), displaced(split.welds, 0);
    std::vector<float> spacing(nodes, 0.0f);   // the mean length of the edges at a node, in texels
    std::vector<uint32_t> edgesAt(nodes, 0), mine;
    std::vector<float> moves;
    for (size_t r = 0; r < ranges.size() && r < split.ranges.size(); ++r) {
        const Displacement& how = ranges[r].how;
        const size_t first = split.ranges[r].first, end = (std::min)(first + split.ranges[r].count, split.indices.size());
        const bool picture = how.on && how.map && !how.map->levels.empty();
        float texels[2];
        how.Texels(texels);
        if (picture)
            for (size_t t = first; t + 2 < end; t += 3)
                for (int k = 0; k < 3; ++k) {
                    const uint32_t a = split.indices[t + k], b = split.indices[t + (k + 1) % 3];
                    const float du = (out[size_t(b) * 8 + 6] - out[size_t(a) * 8 + 6]) * texels[0];
                    const float dv = (out[size_t(b) * 8 + 7] - out[size_t(a) * 8 + 7]) * texels[1];
                    const float length = std::sqrt(du * du + dv * dv);
                    spacing[a] += length; spacing[b] += length; ++edgesAt[a]; ++edgesAt[b];
                }
        // each node once, by the first range it is in
        mine.clear();
        for (size_t i = first; i < end; ++i) {
            const uint32_t n = split.indices[i];
            if (!seen[n]) { seen[n] = 1; mine.push_back(n); }
        }
        moves.assign(mine.size(), 0.0f);
        const bool vector = how.on && how.vector && picture;
        std::vector<float> asks(vector ? mine.size() * 3 : 0, 0.0f);
        if (vector && how.space == 1)   // tangent space: the surface's own directions along u and v, from the UVs of its triangles
            for (size_t t = first; t + 2 < end; t += 3) {
                const uint32_t i0 = split.indices[t], i1 = split.indices[t + 1], i2 = split.indices[t + 2];
                const float* a = &out[size_t(i0) * 8]; const float* b = &out[size_t(i1) * 8]; const float* c = &out[size_t(i2) * 8];
                float e1[3], e2[3];
                for (int k = 0; k < 3; ++k) { e1[k] = b[k] - a[k]; e2[k] = c[k] - a[k]; }
                const float du1 = b[6] - a[6], dv1 = b[7] - a[7], du2 = c[6] - a[6], dv2 = c[7] - a[7], det = du1 * dv2 - du2 * dv1;
                if (std::fabs(det) < 1e-20f) continue;
                float alongU[3], alongV[3];
                for (int k = 0; k < 3; ++k) { alongU[k] = (e1[k] * dv2 - e2[k] * dv1) / det; alongV[k] = (e2[k] * du1 - e1[k] * du2) / det; }
                const float lu = std::sqrt(alongU[0] * alongU[0] + alongU[1] * alongU[1] + alongU[2] * alongU[2]), lv = std::sqrt(alongV[0] * alongV[0] + alongV[1] * alongV[1] + alongV[2] * alongV[2]);
                if (lu < 1e-20f || lv < 1e-20f) continue;
                for (uint32_t i : {i0, i1, i2}) for (int k = 0; k < 3; ++k) { tangent[size_t(i) * 3 + k] += alongU[k] / lu; bitangent[size_t(i) * 3 + k] += alongV[k] / lv; }
            }
        if (how.on)
            InPieces(mine.size(), [&](size_t, size_t begin, size_t stop) {
                for (size_t i = begin; i < stop; ++i) {
                    const uint32_t n = mine[i];
                    float h = how.height;
                    if (picture && !vector) {   // a copy of the picture whose texels are about as far apart as the points: no stray spikes
                        int mip = 0;
                        for (float e = edgesAt[n] ? spacing[n] / float(edgesAt[n]) : 0.0f; e >= 2.0f && std::isfinite(e); e *= 0.5f) ++mip;
                        h = how.Sample(out[size_t(n) * 8 + 6], out[size_t(n) * 8 + 7], float(mip));
                    }
                    if (vector) {   // Cycles' node: (colour - midlevel) * scale, in the chosen space
                        int mip2 = 0;
                        for (float e = edgesAt[n] ? spacing[n] / float(edgesAt[n]) : 0.0f; e >= 2.0f && std::isfinite(e); e *= 0.5f) ++mip2;
                        float c[3], d[3];
                        how.SampleVector(out[size_t(n) * 8 + 6], out[size_t(n) * 8 + 7], float(mip2), c);
                        for (int k = 0; k < 3; ++k) d[k] = (c[k] - how.midlevel) * how.scale;
                        float* to = &asks[i * 3];
                        if (how.space == 1) {   // x along the tangent, y along the normal, z along the bitangent (Cycles' order)
                            float N[3] = {out[size_t(n) * 8 + 3], out[size_t(n) * 8 + 4], out[size_t(n) * 8 + 5]}, T[3], B[3];
                            const float ln = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
                            for (float& x : N) x = ln > 0.0f ? x / ln : x;
                            const float* tu = &tangent[size_t(n) * 3];
                            const float along = tu[0] * N[0] + tu[1] * N[1] + tu[2] * N[2];
                            for (int k = 0; k < 3; ++k) T[k] = tu[k] - N[k] * along;
                            const float lt = std::sqrt(T[0] * T[0] + T[1] * T[1] + T[2] * T[2]);
                            for (float& x : T) x = lt > 1e-12f ? x / lt : 0.0f;
                            B[0] = N[1] * T[2] - N[2] * T[1]; B[1] = N[2] * T[0] - N[0] * T[2]; B[2] = N[0] * T[1] - N[1] * T[0];
                            const float* bv = &bitangent[size_t(n) * 3];
                            if (B[0] * bv[0] + B[1] * bv[1] + B[2] * bv[2] < 0.0f) for (float& x : B) x = -x;   // (the UVs may run the other way)
                            for (int k = 0; k < 3; ++k) to[k] = T[k] * d[0] + N[k] * d[1] + B[k] * d[2];
                        } else if (how.space == 2) {   // the renderer's world axes (z up) to Softimage's, then into the mesh
                            const float s[3] = {d[0], d[2], -d[1]};
                            for (int k = 0; k < 3; ++k) to[k] = s[0] * how.world[k] + s[1] * how.world[3 + k] + s[2] * how.world[6 + k];
                        } else {   // object space: Sycles hands Cycles the mesh as it is, so the colours are the mesh's own axes
                            for (int k = 0; k < 3; ++k) to[k] = d[k];
                        }
                        continue;
                    }
                    moves[i] = (h - how.midlevel) * how.scale;
                }
            });
        for (size_t i = 0; i < mine.size(); ++i) {
            const uint32_t n = mine[i], w = split.weld[n];
            if (how.on) displaced[w] = 1;
            amount[w] += moves[i];
            ++asked[w];
            if (!asks.empty()) for (int k = 0; k < 3; ++k) offset[size_t(w) * 3 + k] += asks[i * 3 + k];
            const float* d = &out[size_t(n) * 8 + 3];
            for (int k = 0; k < 3; ++k) direction[size_t(w) * 3 + k] += d[k];
        }
    }
    InPieces(nodes, [&](size_t, size_t begin, size_t stop) {
        for (size_t n = begin; n < stop; ++n) {
            const uint32_t w = split.weld[n];
            if (!displaced[w] || !asked[w]) continue;
            if (vectors) for (int k = 0; k < 3; ++k) out[n * 8 + k] += offset[size_t(w) * 3 + k] / float(asked[w]);
            const float* d = &direction[size_t(w) * 3];
            const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (length < 1e-12f) continue;
            const float move = amount[w] / float(asked[w]) / length;
            for (int k = 0; k < 3; ++k) out[n * 8 + k] += d[k] * move;
        }
    });

    // new normals from the moved triangles, for the points that were displaced
    const size_t drawn = split.indices.size() / 3;
    std::vector<float> across(drawn * 3);
    InPieces(drawn, [&](size_t, size_t begin, size_t stop) {
        for (size_t t = begin; t < stop; ++t) {
            const float* a = &out[size_t(split.indices[t * 3]) * 8];
            const float* b = &out[size_t(split.indices[t * 3 + 1]) * 8];
            const float* c = &out[size_t(split.indices[t * 3 + 2]) * 8];
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            across[t * 3] = u[1] * v[2] - u[2] * v[1]; across[t * 3 + 1] = u[2] * v[0] - u[0] * v[2]; across[t * 3 + 2] = u[0] * v[1] - u[1] * v[0];
        }
    });
    std::vector<float> faces(size_t(split.groups) * 3, 0.0f);
    for (size_t t = 0; t < drawn; ++t)
        for (int corner = 0; corner < 3; ++corner) {
            float* sum = &faces[size_t(split.group[split.indices[t * 3 + corner]]) * 3];
            for (int k = 0; k < 3; ++k) sum[k] += across[t * 3 + k];
        }
    InPieces(nodes, [&](size_t, size_t begin, size_t stop) {
        for (size_t n = begin; n < stop; ++n) {
            if (!displaced[split.weld[n]]) continue;
            const float* f = &faces[size_t(split.group[n]) * 3];
            const float length = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            if (length < 1e-20f) continue;
            float* d = &out[n * 8 + 3];
            const float by = (f[0] * d[0] + f[1] * d[1] + f[2] * d[2] < 0.0f ? -1.0f : 1.0f) / length;   // on the side the old one was
            for (int k = 0; k < 3; ++k) d[k] = f[k] * by;
        }
    });
}
