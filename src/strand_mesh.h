// Hair and ICE strands drawn as geometry: every strand is a thin tube along its points, as wide as its radius at each
// point, and all of an object's tubes are one mesh. Works on plain numbers so that it can be tested without Softimage.
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>
#include "particle_mesh.h"

namespace strands {

// The strands one after the other: strand i is points starts[i] .. starts[i+1]-1 (`starts` has one more entry than strands).
struct Input {
    std::vector<float> points;      // x, y, z
    std::vector<float> radius;      // one a point
    std::vector<uint8_t> colours;   // RGBA, one a point; empty for none
    std::vector<uint32_t> starts{0};
};

inline void Normalise(float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

// The tubes, in the same form as the particle mesh (8 floats a vertex, triangles, a colour a vertex). A tube has 6 sides
// when it fits, else 4, else 3; if even 3 sides are too many for `vertexBudget`, every k-th strand is drawn (spread over
// the whole object, not only its first strands). `used` and `dropped` count strands. With `later` (3 floats a point: where each
// will be a little later), `out.later` has each vertex's place then: its ring moved with its point (motion blur).
inline void Build(const Input& in, uint32_t vertexBudget, particles::Built& out, const std::vector<float>* later = nullptr) {
    out = particles::Built{};
    const size_t strands = in.starts.size() > 1 ? in.starts.size() - 1 : 0;
    size_t points = 0;
    for (size_t s = 0; s < strands; ++s) if (in.starts[s + 1] - in.starts[s] >= 2) points += in.starts[s + 1] - in.starts[s];
    if (!points) { out.dropped = uint32_t(strands); return; }
    int sides = 6;
    for (int s : {6, 4, 3}) { sides = s; if (points * size_t(s) <= vertexBudget) break; }
    const size_t step = points * size_t(sides) <= vertexBudget ? 1 : (points * size_t(sides) + vertexBudget - 1) / vertexBudget;
    const bool coloured = in.colours.size() >= in.points.size() / 3 * 4;
    float ring[6][2];
    for (int k = 0; k < sides; ++k) { const float a = 6.28318531f * float(k) / float(sides); ring[k][0] = std::cos(a); ring[k][1] = std::sin(a); }
    if (later && later->size() < in.points.size()) later = nullptr;
    out.vertices.reserve(points / step * size_t(sides) * 8);
    if (later) out.later.reserve(points / step * size_t(sides) * 3);
    for (size_t s = 0; s < strands; s += step) {
        const uint32_t first = in.starts[s], count = in.starts[s + 1] - first;
        if (count < 2) { ++out.dropped; continue; }
        ++out.used;
        const float* p = &in.points[size_t(first) * 3];
        float tangent[3] = {0, 1, 0}, normal[3] = {0, 0, 0};
        const uint32_t base = uint32_t(out.vertices.size() / 8);
        for (uint32_t i = 0; i < count; ++i) {
            // the direction here: from the point before to the point after (one side at the ends); kept when they meet
            const uint32_t a = i ? i - 1 : 0, b = i + 1 < count ? i + 1 : i;
            float t[3] = {p[b * 3] - p[a * 3], p[b * 3 + 1] - p[a * 3 + 1], p[b * 3 + 2] - p[a * 3 + 2]};
            if (t[0] * t[0] + t[1] * t[1] + t[2] * t[2] > 1e-24f) { Normalise(t); tangent[0] = t[0]; tangent[1] = t[1]; tangent[2] = t[2]; }
            if (i == 0) {   // any direction square to the first: from the axis it leans on least
                const float ax = std::fabs(tangent[0]), ay = std::fabs(tangent[1]), az = std::fabs(tangent[2]);
                const float axis[3] = {ax <= ay && ax <= az ? 1.0f : 0.0f, ay < ax && ay <= az ? 1.0f : 0.0f, az < ax && az < ay ? 1.0f : 0.0f};
                normal[0] = tangent[1] * axis[2] - tangent[2] * axis[1];
                normal[1] = tangent[2] * axis[0] - tangent[0] * axis[2];
                normal[2] = tangent[0] * axis[1] - tangent[1] * axis[0];
            } else {        // carried along: the last one, less what now lies along the strand (so the tube does not twist)
                const float d = normal[0] * tangent[0] + normal[1] * tangent[1] + normal[2] * tangent[2];
                for (int k = 0; k < 3; ++k) normal[k] -= d * tangent[k];
            }
            Normalise(normal);
            const float side[3] = {tangent[1] * normal[2] - tangent[2] * normal[1], tangent[2] * normal[0] - tangent[0] * normal[2], tangent[0] * normal[1] - tangent[1] * normal[0]};
            const size_t at = size_t(first) + i;
            const float r = at < in.radius.size() ? in.radius[at] : 0.0f;
            const float v = float(i) / float(count - 1);
            for (int k = 0; k < sides; ++k) {
                const float n[3] = {ring[k][0] * normal[0] + ring[k][1] * side[0], ring[k][0] * normal[1] + ring[k][1] * side[1], ring[k][0] * normal[2] + ring[k][1] * side[2]};
                out.vertices.insert(out.vertices.end(), {p[i * 3] + r * n[0], p[i * 3 + 1] + r * n[1], p[i * 3 + 2] + r * n[2], n[0], n[1], n[2], float(k) / float(sides), v});
                if (coloured) out.colours.insert(out.colours.end(), {in.colours[at * 4], in.colours[at * 4 + 1], in.colours[at * 4 + 2], in.colours[at * 4 + 3]});
                else out.colours.insert(out.colours.end(), {255, 255, 255, 255});
                if (later) { const float* q = &(*later)[at * 3]; out.later.insert(out.later.end(), {q[0] + r * n[0], q[1] + r * n[1], q[2] + r * n[2]}); }
            }
        }
        for (uint32_t i = 0; i + 1 < count; ++i)
            for (int k = 0; k < sides; ++k) {
                const uint32_t a = base + i * uint32_t(sides) + uint32_t(k), b = base + i * uint32_t(sides) + uint32_t((k + 1) % sides);
                out.indices.insert(out.indices.end(), {a, b, a + uint32_t(sides), b, b + uint32_t(sides), a + uint32_t(sides)});
            }
    }
    out.dropped = uint32_t(strands) - out.used;
}

}  // namespace strands
