// Occlusion queries against one mesh: a bounding volume tree over its triangles (object space). Used for what a material
// asks of the surface around a point (the Ambient Occlusion node), worked out at the mesh's own points.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

class MeshRays {
public:
    // data: 8 floats a corner (position first), indices: three corners a triangle
    void Build(const std::vector<float>& data, const std::vector<uint32_t>& indices) {
        tris_.clear(); nodes_.clear();
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            if (size_t(indices[i]) * 8 + 8 > data.size() || size_t(indices[i + 1]) * 8 + 8 > data.size() || size_t(indices[i + 2]) * 8 + 8 > data.size()) continue;
            Tri t;
            for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) { t.v[c][k] = data[size_t(indices[i + c]) * 8 + k]; t.n[c][k] = data[size_t(indices[i + c]) * 8 + 3 + k]; }
            tris_.push_back(t);
        }
        if (tris_.empty()) return;
        std::vector<int> order(tris_.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = int(i);
        nodes_.reserve(tris_.size() * 2);
        Split(order, 0, int(order.size()));
        std::vector<Tri> sorted(tris_.size());
        for (size_t i = 0; i < order.size(); ++i) sorted[i] = tris_[size_t(order[i])];
        tris_.swap(sorted);
    }
    // whether anything lies along the ray within `reach`
    bool Hit(const float o[3], const float d[3], float reach) const {
        if (nodes_.empty()) return false;
        const float inv[3] = {1.0f / (d[0] != 0.0f ? d[0] : 1e-20f), 1.0f / (d[1] != 0.0f ? d[1] : 1e-20f), 1.0f / (d[2] != 0.0f ? d[2] : 1e-20f)};
        int stack[64], top = 0;
        stack[top++] = 0;
        while (top) {
            const Node& n = nodes_[size_t(stack[--top])];
            float t0 = 0.0f, t1 = reach;
            for (int k = 0; k < 3; ++k) {
                float a = (n.low[k] - o[k]) * inv[k], b = (n.high[k] - o[k]) * inv[k];
                if (a > b) std::swap(a, b);
                t0 = (std::max)(t0, a); t1 = (std::min)(t1, b);
            }
            if (t0 > t1) continue;
            if (n.count) {
                for (int i = n.first; i < n.first + n.count; ++i) { float at, u, v; if (Cross(tris_[size_t(i)], o, d, reach, at, u, v)) return true; }
            } else if (top < 62) { stack[top++] = n.left; stack[top++] = n.right; }
        }
        return false;
    }
    // A hit on the mesh: where, the triangle's own normal and the smooth normal there (unit, from the corners')
    struct Strike { float p[3], ng[3], n[3]; };
    // every hit along the ray within `reach`, handed to `f(const Strike&)`
    template <class F> void Each(const float o[3], const float d[3], float reach, F&& f) const {
        if (nodes_.empty()) return;
        const float inv[3] = {1.0f / (d[0] != 0.0f ? d[0] : 1e-20f), 1.0f / (d[1] != 0.0f ? d[1] : 1e-20f), 1.0f / (d[2] != 0.0f ? d[2] : 1e-20f)};
        int stack[64], top = 0;
        stack[top++] = 0;
        while (top) {
            const Node& n = nodes_[size_t(stack[--top])];
            float t0 = 0.0f, t1 = reach;
            for (int k = 0; k < 3; ++k) {
                float a = (n.low[k] - o[k]) * inv[k], b = (n.high[k] - o[k]) * inv[k];
                if (a > b) std::swap(a, b);
                t0 = (std::max)(t0, a); t1 = (std::min)(t1, b);
            }
            if (t0 > t1) continue;
            if (n.count) {
                for (int i = n.first; i < n.first + n.count; ++i) {
                    const Tri& t = tris_[size_t(i)];
                    float at, u, v;
                    if (!Cross(t, o, d, reach, at, u, v)) continue;
                    Strike s;
                    float e1[3], e2[3];
                    for (int k = 0; k < 3; ++k) {
                        s.p[k] = o[k] + d[k] * at;
                        e1[k] = t.v[1][k] - t.v[0][k]; e2[k] = t.v[2][k] - t.v[0][k];
                        s.n[k] = t.n[0][k] * (1.0f - u - v) + t.n[1][k] * u + t.n[2][k] * v;
                    }
                    s.ng[0] = e1[1] * e2[2] - e1[2] * e2[1]; s.ng[1] = e1[2] * e2[0] - e1[0] * e2[2]; s.ng[2] = e1[0] * e2[1] - e1[1] * e2[0];
                    for (float* w : {s.ng, s.n}) {
                        const float l = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
                        if (l > 1e-20f) for (int k = 0; k < 3; ++k) w[k] /= l;
                    }
                    if (s.n[0] * s.ng[0] + s.n[1] * s.ng[1] + s.n[2] * s.ng[2] < 0.0f) for (int k = 0; k < 3; ++k) s.ng[k] = -s.ng[k];   // (the winding says nothing of the side)
                    f(s);
                }
            } else if (top < 62) { stack[top++] = n.left; stack[top++] = n.right; }
        }
    }
private:
    struct Tri { float v[3][3]; float n[3][3]; };   // corners and their normals
    struct Node { float low[3], high[3]; int first = 0, count = 0, left = -1, right = -1; };   // count 0: an inner node
    std::vector<Tri> tris_;
    std::vector<Node> nodes_;
    static bool Cross(const Tri& t, const float o[3], const float d[3], float reach, float& hitAt, float& hitU, float& hitV) {   // Moeller-Trumbore, both sides
        float e1[3], e2[3], p[3], s[3], q[3];
        for (int k = 0; k < 3; ++k) { e1[k] = t.v[1][k] - t.v[0][k]; e2[k] = t.v[2][k] - t.v[0][k]; }
        p[0] = d[1] * e2[2] - d[2] * e2[1]; p[1] = d[2] * e2[0] - d[0] * e2[2]; p[2] = d[0] * e2[1] - d[1] * e2[0];
        const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-12f) return false;
        const float f = 1.0f / det;
        for (int k = 0; k < 3; ++k) s[k] = o[k] - t.v[0][k];
        const float u = f * (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]);
        if (u < 0.0f || u > 1.0f) return false;
        q[0] = s[1] * e1[2] - s[2] * e1[1]; q[1] = s[2] * e1[0] - s[0] * e1[2]; q[2] = s[0] * e1[1] - s[1] * e1[0];
        const float v = f * (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]);
        if (v < 0.0f || u + v > 1.0f) return false;
        const float at = f * (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]);
        hitAt = at; hitU = u; hitV = v;
        return at > 1e-6f && at < reach;
    }
    int Split(std::vector<int>& order, int from, int to) {
        const int at = int(nodes_.size());
        nodes_.emplace_back();
        float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
        float centreLow[3] = {1e30f, 1e30f, 1e30f}, centreHigh[3] = {-1e30f, -1e30f, -1e30f};
        for (int i = from; i < to; ++i)
            for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) {
                const float x = tris_[size_t(order[size_t(i)])].v[c][k];
                low[k] = (std::min)(low[k], x); high[k] = (std::max)(high[k], x);
            }
        for (int i = from; i < to; ++i) for (int k = 0; k < 3; ++k) {
            const Tri& t = tris_[size_t(order[size_t(i)])];
            const float m = (t.v[0][k] + t.v[1][k] + t.v[2][k]) / 3.0f;
            centreLow[k] = (std::min)(centreLow[k], m); centreHigh[k] = (std::max)(centreHigh[k], m);
        }
        for (int k = 0; k < 3; ++k) { nodes_[size_t(at)].low[k] = low[k]; nodes_[size_t(at)].high[k] = high[k]; }
        int axis = 0;
        for (int k = 1; k < 3; ++k) if (centreHigh[k] - centreLow[k] > centreHigh[axis] - centreLow[axis]) axis = k;
        if (to - from <= 4 || centreHigh[axis] - centreLow[axis] < 1e-12f) { nodes_[size_t(at)].first = from; nodes_[size_t(at)].count = to - from; return at; }
        const int mid = (from + to) / 2;
        std::nth_element(order.begin() + from, order.begin() + mid, order.begin() + to, [&](int a, int b) {
            const Tri& x = tris_[size_t(a)]; const Tri& y = tris_[size_t(b)];
            return x.v[0][axis] + x.v[1][axis] + x.v[2][axis] < y.v[0][axis] + y.v[1][axis] + y.v[2][axis];
        });
        const int left = Split(order, from, mid);
        const int right = Split(order, mid, to);
        nodes_[size_t(at)].left = left; nodes_[size_t(at)].right = right;
        return at;
    }
};
