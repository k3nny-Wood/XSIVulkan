// Tests of displace.cpp, which needs neither Softimage nor a graphics card.
#include "displace.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>

static int failed = 0;
static void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failed;
}

// A square of side 2 in the xz plane, facing up, made of two triangles; the picture covers it once.
static void Square(std::vector<float>& base, std::vector<uint32_t>& indices, std::vector<uint32_t>& weld) {
    const float corners[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    base.clear();
    for (const auto& c : corners) {
        const float v[8] = {c[0] * 2 - 1, 0, 1 - c[1] * 2, 0, 1, 0, c[0], c[1]};
        base.insert(base.end(), v, v + 8);
    }
    indices = {0, 1, 2, 0, 2, 3};
    weld = {0, 1, 2, 3};
}

// A cube of side 2: four nodes a face with the face's normal, welded by corner.
static void Cube(std::vector<float>& base, std::vector<uint32_t>& indices, std::vector<uint32_t>& weld) {
    base.clear(); indices.clear(); weld.clear();
    for (int axis = 0; axis < 3; ++axis)
        for (int side = -1; side <= 1; side += 2) {
            const int u = (axis + (side > 0 ? 1 : 2)) % 3, v = (axis + (side > 0 ? 2 : 1)) % 3;
            const uint32_t first = uint32_t(base.size() / 8);
            const float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
            for (const auto& c : corners) {
                float p[8] = {};
                p[axis] = float(side); p[u] = c[0]; p[v] = c[1];
                p[3 + axis] = float(side);
                p[6] = c[0] * 0.5f + 0.5f; p[7] = c[1] * 0.5f + 0.5f;
                base.insert(base.end(), p, p + 8);
                weld.push_back(uint32_t((p[0] > 0) + 2 * (p[1] > 0) + 4 * (p[2] > 0)));
            }
            const uint32_t tri[6] = {first, first + 1, first + 2, first, first + 2, first + 3};
            indices.insert(indices.end(), tri, tri + 6);
        }
}

static std::shared_ptr<const HeightMap> Picture(int size, int (*value)(int x, int y, int size)) {
    std::vector<uint8_t> rgba(size_t(size) * size * 4, 255);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x)
            for (int k = 0; k < 3; ++k) rgba[(size_t(y) * size + x) * 4 + k] = uint8_t(value(x, y, size));
    auto map = std::make_shared<HeightMap>();
    map->Make(rgba.data(), size, size);
    return map;
}

// Whether every edge of the surface has two triangles, by position: no hole where two points should be one.
static bool Closed(const std::vector<float>& v, const std::vector<uint32_t>& indices) {
    std::map<std::tuple<long, long, long>, int> points;
    auto point = [&](uint32_t n) {
        const auto key = std::make_tuple(std::lround(v[n * 8] * 1e4f), std::lround(v[n * 8 + 1] * 1e4f), std::lround(v[n * 8 + 2] * 1e4f));
        return points.emplace(key, int(points.size())).first->second;
    };
    std::map<std::pair<int, int>, int> edges;
    for (size_t t = 0; t < indices.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            int a = point(indices[t + k]), b = point(indices[t + (k + 1) % 3]);
            if (a > b) std::swap(a, b);
            ++edges[{a, b}];
        }
    for (const auto& e : edges) if (e.second != 2) return false;
    return true;
}

// Whether, within the flat square, every edge that is not on its border has two triangles (no point halfway along
// another triangle's edge).
static bool Edges(const std::vector<float>& base, const Subdivision& split) {
    std::vector<float> out;
    std::vector<DisplaceRange> none(split.ranges.size());
    Displace(split, base, none, out);
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (size_t t = 0; t < split.indices.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            uint32_t a = split.weld[split.indices[t + k]], b = split.weld[split.indices[t + (k + 1) % 3]];
            if (a > b) std::swap(a, b);
            ++edges[{a, b}];
        }
    std::vector<float> at(size_t(split.welds) * 3);
    for (size_t n = 0; n < split.weld.size(); ++n) for (int k = 0; k < 3; ++k) at[size_t(split.weld[n]) * 3 + k] = out[n * 8 + k];
    for (const auto& e : edges) {
        if (e.second == 2) continue;
        const float* a = &at[size_t(e.first.first) * 3];
        const float* b = &at[size_t(e.first.second) * 3];
        const bool border = (std::fabs(a[0]) > 0.999f && a[0] == b[0]) || (std::fabs(a[2]) > 0.999f && a[2] == b[2]);
        if (e.second != 1 || !border) return false;
    }
    return true;
}

int main() {
    std::vector<float> base, out;
    std::vector<uint32_t> indices, weld;
    Subdivision split;

    const auto ramp = Picture(256, [](int x, int, int size) { return x * 255 / (size - 1); });
    Check(std::fabs(ramp->Sample(0.5f, 0.5f, 0) - 0.5f) < 0.01f, "the middle of a ramp is a half");
    Check(std::fabs(ramp->Sample(2.5f, -0.5f, 0) - 0.5f) < 0.01f, "the picture repeats");
    Check(ramp->levels.size() == 9 && std::fabs(ramp->levels.back().value[0] - 0.5f) < 0.01f, "the smallest copy is the mean");

    Square(base, indices, weld);
    std::vector<DisplaceRange> ranges(1);
    ranges[0].count = 6;
    ranges[0].how.on = true;
    ranges[0].how.map = ramp;
    ranges[0].how.midlevel = 0.0f;
    ranges[0].how.scale = 1.0f;
    const DisplaceView unseen;
    Subdivide(base, indices, weld, 4, ranges, unseen, 1000000, 8, split);
    Check(split.level == 7 && split.indices.size() == 6u * (1u << 14), "split until the edges are a few texels (256 texels: 7 times)");
    Subdivide(base, indices, weld, 4, ranges, unseen, 100, 8, split);
    Check(split.indices.size() / 3 <= 100 && split.indices.size() / 3 > 60 && Edges(base, split), "the triangle budget stops it, without gaps");

    Subdivide(base, indices, weld, 4, ranges, unseen, 1000000, 4, split);
    Check(split.indices.size() == 6 * 256 && split.weld.size() == 17 * 17 && split.welds == 17 * 17, "a square split 4 times is a 17 x 17 grid");
    Displace(split, base, ranges, out);
    float worst = 0.0f;
    bool tilted = true;
    for (size_t n = 0; n < split.weld.size(); ++n) {
        const float u = out[n * 8 + 6];
        if (u > 0.05f && u < 0.95f) {
            worst = (std::max)(worst, std::fabs(out[n * 8 + 1] - u));
            if (u > 0.15f && u < 0.85f) tilted = tilted && std::fabs(out[n * 8 + 3] + 0.447f) < 0.03f && std::fabs(out[n * 8 + 4] - 0.894f) < 0.03f;
        }
    }
    Check(worst < 0.01f, "the points rise by the ramp");
    Check(tilted, "the normals lean back along the slope");

    // seen from one end: fine there, coarse at the far end, and nothing torn between
    {
        DisplaceView view;
        view.on = true;
        view.height = 1000.0f;
        // an eye one unit above the near edge (z = 1), looking along -z, 90 degrees wide
        const float eyeY = 1.0f, eyeZ = 1.5f;
        const float clip[16] = {1, 0, 0, 0,  0, 1, 0, 0,  0, 0, -1.001f, -1,  0, -eyeY, 1.001f * eyeZ - 0.02f, eyeZ};
        for (int k = 0; k < 16; ++k) view.clip[k] = clip[k];
        view.pixels = 16.0f;
        Subdivide(base, indices, weld, 4, ranges, view, 1000000, 8, split);
        Displace(split, base, ranges, out);
        float nearEdge = 0.0f, farEdge = 0.0f;
        for (size_t t = 0; t < split.indices.size(); t += 3) {
            const float* a2 = &out[size_t(split.indices[t]) * 8];
            const float* b2 = &out[size_t(split.indices[t + 1]) * 8];
            const float length = std::sqrt((a2[0] - b2[0]) * (a2[0] - b2[0]) + (a2[2] - b2[2]) * (a2[2] - b2[2]));
            if (a2[2] > 0.3f && a2[2] < 0.6f && std::fabs(a2[0]) < 0.3f) nearEdge = (std::max)(nearEdge, length);
            if (a2[2] < -0.7f) farEdge = (std::max)(farEdge, length);
        }
        Check(nearEdge > 0.0f && farEdge > 1.5f * nearEdge, "triangles are smaller near the eye");
        Check(Edges(base, split) && split.nearest > 0.1f && split.nearest < 1.5f, "no gaps, and the nearest distance is known");
    }

    ranges[0].how.map.reset();
    ranges[0].how.height = 0.75f;
    ranges[0].how.midlevel = 0.5f;
    ranges[0].how.scale = 2.0f;
    Subdivide(base, indices, weld, 4, ranges, unseen, 1000000, 8, split);
    Check(split.level == 0 && split.indices == indices, "no picture: no splitting");
    Displace(split, base, ranges, out);
    Check(std::fabs(out[1] - 0.5f) < 1e-5f && std::fabs(out[4] - 1.0f) < 1e-5f, "a number lifts by (height - midlevel) * scale");

    ranges[0].how.on = false;
    Subdivide(base, indices, weld, 4, ranges, unseen, 1000000, 2, split);
    Displace(split, base, ranges, out);
    bool flat = true;
    for (size_t n = 0; n < split.weld.size(); ++n) flat = flat && out[n * 8 + 1] == 0.0f && out[n * 8 + 4] == 1.0f;
    Check(flat, "off: the surface stays as it was");

    // a cube with noise, and a second material with none on half of it: no tears
    const auto noise = Picture(64, [](int x, int y, int) { return (x * 71 + y * 113 + x * y * 7) % 256; });
    Cube(base, indices, weld);
    std::vector<DisplaceRange> two(2);
    two[0].count = 18;
    two[0].how.on = true;
    two[0].how.map = noise;
    two[0].how.scale = 0.4f;
    two[1].first = 18;
    two[1].count = 18;
    Subdivide(base, indices, weld, 8, two, unseen, 1000000, 4, split);
    Displace(split, base, two, out);
    Check(Closed(base, indices) && Closed(out, split.indices), "a displaced cube with two materials stays closed");
    Check(split.groups > split.welds, "hard edges keep a normal on each side");
    Check(split.ranges.size() == 2 && split.ranges[0].count > split.ranges[1].count && split.ranges[0].count + split.ranges[1].count == split.indices.size(),
          "each material keeps its triangles together");
    bool outward = true;
    for (size_t n = 0; n < split.weld.size(); ++n) outward = outward && out[n * 8] * out[n * 8 + 3] + out[n * 8 + 1] * out[n * 8 + 4] + out[n * 8 + 2] * out[n * 8 + 5] > 0.0f;
    Check(outward, "the normals still point outward");

    // a Vector Displacement: a picture of one colour moves every point alike
    auto colour = [](uint8_t r, uint8_t g, uint8_t b) {
        std::vector<uint8_t> rgba(16 * 4, 255);
        for (int i = 0; i < 16; ++i) { rgba[i * 4] = r; rgba[i * 4 + 1] = g; rgba[i * 4 + 2] = b; }
        auto map = std::make_shared<HeightMap>();
        map->MakeColour(rgba.data(), 4, 4);
        return std::shared_ptr<const HeightMap>(map);
    };
    auto moved = [&](uint8_t r, uint8_t g, uint8_t b, int space, float mean[3]) {
        Square(base, indices, weld);
        std::vector<DisplaceRange> vec(1);
        vec[0].count = 6;
        vec[0].how.on = true; vec[0].how.vector = true; vec[0].how.space = space;
        vec[0].how.map = colour(r, g, b);
        vec[0].how.midlevel = 0.5f; vec[0].how.scale = 1.0f;
        Subdivide(base, indices, weld, 4, vec, unseen, 1000000, 2, split);
        Displace(split, base, vec, out);
        mean[0] = mean[1] = mean[2] = 0.0f;
        for (size_t n = 0; n < split.weld.size(); ++n) for (int k = 0; k < 3; ++k) mean[k] += out[n * 8 + k] / float(split.weld.size());
    };
    float at[3];
    moved(255, 128, 128, 0, at);   // object space: (colour - 0.5) is (0.5, 0, 0) in the mesh's own axes
    Check(std::fabs(at[0] - 0.5f) < 0.02f && std::fabs(at[1]) < 0.02f, "a vector displacement in object space moves along x");
    moved(128, 128, 255, 0, at);   // z stays z (Cycles was seen moving a mesh by its own axes)
    Check(std::fabs(at[2] - 0.5f) < 0.02f && std::fabs(at[1]) < 0.02f, "its z is the mesh's z");
    moved(128, 255, 128, 0, at);
    Check(std::fabs(at[1] - 0.5f) < 0.02f && std::fabs(at[2]) < 0.02f, "its y is the mesh's y");
    moved(255, 128, 128, 1, at);   // tangent space: x along u (here +x)
    Check(at[0] > 0.2f && std::fabs(at[1]) < 0.02f, "in tangent space x runs along u");
    moved(128, 255, 128, 1, at);   // y is along the normal
    Check(std::fabs(at[1] - 0.5f) < 0.02f && std::fabs(at[0]) < 0.1f, "in tangent space y runs along the normal");
    moved(128, 128, 255, 1, at);   // z along the bitangent (here -z: v runs towards -z)
    Check(at[2] < -0.2f && std::fabs(at[1]) < 0.02f, "in tangent space z runs along v");

    // how long a large mesh takes
    Square(base, indices, weld);
    ranges[0].how.on = true;
    ranges[0].how.map = Picture(2048, [](int x, int y, int) { return (x ^ y) & 255; });
    ranges[0].how.scale = 0.1f;
    const auto t0 = std::chrono::steady_clock::now();
    Subdivide(base, indices, weld, 4, ranges, unseen, 600000, 9, split);
    const auto t1 = std::chrono::steady_clock::now();
    Displace(split, base, ranges, out);
    const auto t2 = std::chrono::steady_clock::now();
    std::printf("     %zu triangles: split %.0f ms, displace %.0f ms\n", split.indices.size() / 3,
                std::chrono::duration<double, std::milli>(t1 - t0).count(), std::chrono::duration<double, std::milli>(t2 - t1).count());

    std::printf("%s\n", failed ? "FAILED" : "all passed");
    return failed ? 1 : 0;
}
