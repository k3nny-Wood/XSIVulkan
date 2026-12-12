// ICE particles drawn as geometry: every particle is a copy of a small shape (sphere, box, cylinder...) placed, turned and scaled by its
// own attributes, and all of a cloud's copies are one mesh. Works on plain numbers so that it can be tested without Softimage.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

namespace particles {

// the shape numbers are Softimage's siICEShapeType
enum Shape { kPoint = 0, kSegment = 1, kDisc = 2, kRectangle = 3, kSphere = 4, kBox = 5, kCylinder = 6, kCapsule = 7, kCone = 8, kBlob = 9 };

struct Particle {
    float position[3] = {0, 0, 0};
    float size[3] = {0.1f, 0.1f, 0.1f};      // Size times Scale: how far the unit shape reaches along each of its own axes
    float rotation[4] = {1, 0, 0, 0};       // quaternion w, x, y, z
    uint8_t colour[4] = {255, 255, 255, 255};
    int shape = kPoint;
};

struct UnitShape {
    std::vector<float> data;        // position and normal, 6 floats a vertex
    std::vector<uint32_t> indices;
};

inline void Corner(UnitShape& s, float x, float y, float z, float nx, float ny, float nz) {
    s.data.insert(s.data.end(), {x, y, z, nx, ny, nz});
}

inline void Quad(UnitShape& s, const float a[3], const float b[3], const float c[3], const float d[3], const float n[3]) {
    const uint32_t first = uint32_t(s.data.size() / 6);
    for (const float* v : {a, b, c, d}) Corner(s, v[0], v[1], v[2], n[0], n[1], n[2]);
    s.indices.insert(s.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

// radius 1; `lon` steps round, `lat` from pole to pole; the poles at +-y
inline void AddSphere(UnitShape& s, int lon, int lat, float cy = 0.0f, float from = 0.0f, float to = 1.0f) {
    const uint32_t first = uint32_t(s.data.size() / 6);
    const float pi = 3.14159265f;
    for (int j = 0; j <= lat; ++j) {
        const float v = from + (to - from) * float(j) / float(lat), a = v * pi, sy = std::cos(a), r = std::sin(a);
        for (int i = 0; i <= lon; ++i) {
            const float b = 2.0f * pi * float(i) / float(lon), x = r * std::cos(b), z = r * std::sin(b);
            Corner(s, x, sy + cy, z, x, sy, z);
        }
    }
    for (int j = 0; j < lat; ++j)
        for (int i = 0; i < lon; ++i) {
            const uint32_t a = first + uint32_t(j * (lon + 1) + i), b = a + uint32_t(lon + 1);
            s.indices.insert(s.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
}

// radius 1, from y -1 to 1 along its side
inline void AddTube(UnitShape& s, int sides, float low, float high, bool caps) {
    const float pi = 3.14159265f;
    const uint32_t first = uint32_t(s.data.size() / 6);
    for (int i = 0; i <= sides; ++i) {
        const float b = 2.0f * pi * float(i) / float(sides), x = std::cos(b), z = std::sin(b);
        Corner(s, x, low, z, x, 0, z);
        Corner(s, x, high, z, x, 0, z);
    }
    for (int i = 0; i < sides; ++i) {
        const uint32_t a = first + uint32_t(i * 2);
        s.indices.insert(s.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
    }
    if (!caps) return;
    for (int end = 0; end < 2; ++end) {
        const float y = end ? high : low, ny = end ? 1.0f : -1.0f;
        const uint32_t centre = uint32_t(s.data.size() / 6);
        Corner(s, 0, y, 0, 0, ny, 0);
        for (int i = 0; i <= sides; ++i) {
            const float b = 2.0f * pi * float(i) / float(sides);
            Corner(s, std::cos(b), y, std::sin(b), 0, ny, 0);
        }
        for (int i = 0; i < sides; ++i) {
            const uint32_t a = centre + 1 + uint32_t(i);
            if (end) s.indices.insert(s.indices.end(), {centre, a + 1, a}); else s.indices.insert(s.indices.end(), {centre, a, a + 1});
        }
    }
}

// a unit shape: what the particle's shape number looks like at size 1. `detail` 0 (many particles) .. 2 (few).
inline UnitShape MakeShape(int shape, int detail) {
    UnitShape s;
    const int ring = detail == 2 ? 16 : detail == 1 ? 10 : 6, rows = detail == 2 ? 10 : detail == 1 ? 6 : 4;
    const float pi = 3.14159265f;
    switch (shape) {
    case kSphere: case kBlob: AddSphere(s, ring, rows); break;
    case kBox: {
        const float n[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (int f = 0; f < 6; ++f) {
            const float* k = n[f];
            const int u = (f / 2 + 1) % 3, v = (f / 2 + 2) % 3;   // the two other axes
            float c[4][3];
            const float su[4] = {-1, 1, 1, -1}, sv[4] = {-1, -1, 1, 1};
            for (int q = 0; q < 4; ++q) { c[q][f / 2] = k[f / 2]; c[q][u] = su[q]; c[q][v] = sv[q]; }
            if ((k[0] + k[1] + k[2]) > 0) Quad(s, c[0], c[1], c[2], c[3], k); else Quad(s, c[3], c[2], c[1], c[0], k);
        }
        break;
    }
    case kCylinder: AddTube(s, ring, -1.0f, 1.0f, true); break;
    case kCapsule:
        AddTube(s, ring, -1.0f, 1.0f, false);
        AddSphere(s, ring, rows, 1.0f, 0.0f, 0.5f);
        AddSphere(s, ring, rows, -1.0f, 0.5f, 1.0f);
        break;
    case kCone: {
        const uint32_t first = uint32_t(s.data.size() / 6);
        const float slope = 1.0f / std::sqrt(2.0f);   // radius 1 over height 2: the side leans by atan(1/2)
        (void)slope;
        for (int i = 0; i <= ring; ++i) {
            const float b = 2.0f * pi * float(i) / float(ring), x = std::cos(b), z = std::sin(b), len = std::sqrt(4.0f + 1.0f);
            Corner(s, x, -1.0f, z, 2.0f * x / len, 1.0f / len, 2.0f * z / len);
            Corner(s, 0, 1.0f, 0, 2.0f * x / len, 1.0f / len, 2.0f * z / len);
        }
        for (int i = 0; i < ring; ++i) { const uint32_t a = first + uint32_t(i * 2); s.indices.insert(s.indices.end(), {a, a + 2, a + 1}); }
        const uint32_t centre = uint32_t(s.data.size() / 6);
        Corner(s, 0, -1.0f, 0, 0, -1, 0);
        for (int i = 0; i <= ring; ++i) { const float b = 2.0f * pi * float(i) / float(ring); Corner(s, std::cos(b), -1.0f, std::sin(b), 0, -1, 0); }
        for (int i = 0; i < ring; ++i) s.indices.insert(s.indices.end(), {centre, centre + 1 + uint32_t(i), centre + 2 + uint32_t(i)});
        break;
    }
    case kDisc: case kRectangle: {
        const uint32_t centre = uint32_t(s.data.size() / 6);
        const int sides = shape == kRectangle ? 4 : ring;
        Corner(s, 0, 0, 0, 0, 1, 0);
        for (int i = 0; i <= sides; ++i) {
            const float b = 2.0f * pi * (float(i) + (shape == kRectangle ? 0.5f : 0.0f)) / float(sides);
            const float x = std::cos(b), z = std::sin(b), k = shape == kRectangle ? 1.41421356f : 1.0f;
            Corner(s, x * k, 0, z * k, 0, 1, 0);
        }
        for (int i = 0; i < sides; ++i) s.indices.insert(s.indices.end(), {centre, centre + 2 + uint32_t(i), centre + 1 + uint32_t(i)});
        // and the other side, so that it is seen from both
        const uint32_t back = uint32_t(s.data.size() / 6);
        Corner(s, 0, 0, 0, 0, -1, 0);
        for (int i = 0; i <= sides; ++i) {
            const float b = 2.0f * pi * (float(i) + (shape == kRectangle ? 0.5f : 0.0f)) / float(sides);
            const float x = std::cos(b), z = std::sin(b), k = shape == kRectangle ? 1.41421356f : 1.0f;
            Corner(s, x * k, 0, z * k, 0, -1, 0);
        }
        for (int i = 0; i < sides; ++i) s.indices.insert(s.indices.end(), {back, back + 1 + uint32_t(i), back + 2 + uint32_t(i)});
        break;
    }
    default: {   // points and segments: a small octahedron, which is round enough from anywhere
        const float p[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        const int faces[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0}, {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
        for (const auto& f : faces) {
            const float* a = p[f[0]]; const float* b = p[f[1]]; const float* c = p[f[2]];
            const float n[3] = {(a[0] + b[0] + c[0]) / 1.7320508f, (a[1] + b[1] + c[1]) / 1.7320508f, (a[2] + b[2] + c[2]) / 1.7320508f};
            const uint32_t first = uint32_t(s.data.size() / 6);
            for (const float* v : {a, b, c}) Corner(s, v[0], v[1], v[2], n[0], n[1], n[2]);
            s.indices.insert(s.indices.end(), {first, first + 1, first + 2});
        }
    }
    }
    return s;
}

// All the particles as one mesh: 8 floats a vertex (position, normal, u, v), the triangles, and a colour a vertex.
// The shape's detail goes down as the particles go up, so that a cloud stays within `vertexBudget`.
struct Built { std::vector<float> vertices; std::vector<uint32_t> indices; std::vector<uint8_t> colours; uint32_t used = 0, dropped = 0; };

inline void Build(const std::vector<Particle>& list, uint32_t vertexBudget, Built& out) {
    out = Built{};
    UnitShape shapes[3][10];
    bool made[3][10] = {};
    int detail = list.size() <= 1500 ? 2 : list.size() <= 15000 ? 1 : 0;
    // the particles that fit: with the cheapest shapes, as many as the budget holds
    auto cost = [&](int shape, int d) {
        if (!made[d][shape < 0 || shape > 9 ? 0 : shape]) { const int k = shape < 0 || shape > 9 ? 0 : shape; shapes[d][k] = MakeShape(k, d); made[d][k] = true; }
        return uint32_t(shapes[d][shape < 0 || shape > 9 ? 0 : shape].data.size() / 6);
    };
    uint32_t total = 0;
    size_t count = 0;
    for (; count < list.size(); ++count) {
        const uint32_t c = cost(list[count].shape, detail);
        if (total + c > vertexBudget) break;
        total += c;
    }
    out.used = uint32_t(count);
    out.dropped = uint32_t(list.size() - count);
    out.vertices.reserve(size_t(total) * 8);
    out.colours.reserve(size_t(total) * 4);
    for (size_t n = 0; n < count; ++n) {
        const Particle& p = list[n];
        const int k = p.shape < 0 || p.shape > 9 ? 0 : p.shape;
        const UnitShape& u = shapes[detail][k];
        const uint32_t base = uint32_t(out.vertices.size() / 8);
        const float w = p.rotation[0], x = p.rotation[1], y = p.rotation[2], z = p.rotation[3];
        const float m[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
                               {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)},
                               {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
        for (size_t v = 0; v < u.data.size(); v += 6) {
            const float lx = u.data[v] * p.size[0], ly = u.data[v + 1] * p.size[1], lz = u.data[v + 2] * p.size[2];
            float nx = u.data[v + 3] / (p.size[0] > 1e-9f ? p.size[0] : 1.0f), ny = u.data[v + 4] / (p.size[1] > 1e-9f ? p.size[1] : 1.0f), nz = u.data[v + 5] / (p.size[2] > 1e-9f ? p.size[2] : 1.0f);
            const float rl = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (rl > 0) { nx /= rl; ny /= rl; nz /= rl; }
            out.vertices.insert(out.vertices.end(), {
                p.position[0] + m[0][0] * lx + m[0][1] * ly + m[0][2] * lz,
                p.position[1] + m[1][0] * lx + m[1][1] * ly + m[1][2] * lz,
                p.position[2] + m[2][0] * lx + m[2][1] * ly + m[2][2] * lz,
                m[0][0] * nx + m[0][1] * ny + m[0][2] * nz,
                m[1][0] * nx + m[1][1] * ny + m[1][2] * nz,
                m[2][0] * nx + m[2][1] * ny + m[2][2] * nz,
                0.0f, 0.0f});
            out.colours.insert(out.colours.end(), {p.colour[0], p.colour[1], p.colour[2], p.colour[3]});
        }
        for (uint32_t i : u.indices) out.indices.push_back(base + i);
    }
}

}  // namespace particles
