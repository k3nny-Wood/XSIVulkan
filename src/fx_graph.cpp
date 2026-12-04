#include "fx_graph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <set>

namespace fx {

int Graph::Add(const std::string& type, std::vector<int> inputs, std::map<std::string, float> params) {
    Node n;
    n.type = type;
    n.inputs = std::move(inputs);
    n.params = std::move(params);
    nodes.push_back(std::move(n));
    return int(nodes.size()) - 1;
}

// ---- the operators known so far (the first set of docs/PLAN_FXTREE.md; the FX Tree's own parameter names) ----------------------
// Pixels are linear RGBA, straight (not premultiplied) for now: parity with the real operators is step 3's job.

static void EvalExposure(const float* const* in, const Node& n, float* out) {
    const float k = std::exp2(n.Get("stops", 0.0f));
    out[0] = in[0][0] * k; out[1] = in[0][1] * k; out[2] = in[0][2] * k; out[3] = in[0][3];
}

static void EvalGamma(const float* const* in, const Node& n, float* out) {
    const float e = 1.0f / (std::max)(n.Get("gamma", 1.0f), 1e-4f);
    for (int c = 0; c < 3; ++c) out[c] = std::pow((std::max)(in[0][c], 0.0f), e);
    out[3] = in[0][3];
}

static void EvalInvert(const float* const* in, const Node& n, float* out) {
    const bool rgb = n.Get("InvertRGB", 1.0f) != 0.0f, alpha = n.Get("InvertAlpha", 1.0f) != 0.0f;
    for (int c = 0; c < 3; ++c) out[c] = rgb ? 1.0f - in[0][c] : in[0][c];
    out[3] = alpha ? 1.0f - in[0][3] : in[0][3];
}

static void EvalGrayscale(const float* const* in, const Node& n, float* out) {
    const float g = in[0][0] * n.Get("RWeight", 0.3f) + in[0][1] * n.Get("GWeight", 0.59f) + in[0][2] * n.Get("BWeight", 0.11f);
    out[0] = out[1] = out[2] = g;
    out[3] = in[0][3];
}

// Background, Foreground: the foreground over the background, scaled by Opacity.
static void EvalOver(const float* const* in, const Node& n, float* out) {
    const float k = n.Get("Opacity", 1.0f), a = in[1][3] * k;
    for (int c = 0; c < 3; ++c) out[c] = in[1][c] * a + in[0][c] * (1.0f - a);
    out[3] = a + in[0][3] * (1.0f - a);
}

// The FX Tree's own output operator: the picture goes through.
static void EvalCopy(const float* const* in, const Node&, float* out) { for (int c = 0; c < 4; ++c) out[c] = in[0][c]; }

static const OpDef kOps[] = {
    {"ClipOutOp", Kind::Pixel, 1, EvalCopy},
    {"Viewport", Kind::Source, 0, nullptr},
    {"Exposure", Kind::Pixel, 1, EvalExposure},     // not a Softimage type: a plain exposure in stops (parameter "stops")
    {"Gamma", Kind::Pixel, 1, EvalGamma},           // likewise ("gamma")
    {"Invert", Kind::Pixel, 1, EvalInvert},
    {"Grayscale", Kind::Pixel, 1, EvalGrayscale},
    {"Over", Kind::Pixel, 2, EvalOver},
    {"GaussianBlur", Kind::Neighbourhood, 1, nullptr},
};

const OpDef* FindOp(const std::string& type) {
    for (const OpDef& d : kOps) if (type == d.type) return &d;
    return nullptr;
}

// ---- compiling ------------------------------------------------------------------------------------------------------------------

Plan Compile(const Graph& g, const PlanLimits& limits) {
    Plan p;
    const int n = int(g.nodes.size());
    if (g.output < 0) return p;                                   // nothing to show: black
    if (g.output >= n) { p.error = "the output node does not exist"; return p; }

    std::set<int> reported;
    // Follows nodes that are bypassed (inactive, or not an operator the viewport knows) to the one whose picture is really used.
    auto resolve = [&](int id, int& out) -> bool {
        int steps = 0;
        while (id >= 0) {
            if (id >= n) { p.error = "a link points at a node that does not exist"; return false; }
            const Node& nd = g.nodes[id];
            const OpDef* d = FindOp(nd.type);
            if (nd.active && d) break;
            if (nd.active && !d && reported.insert(id).second) p.skipped.push_back(nd.type);
            id = nd.inputs.empty() ? -1 : nd.inputs[0];
            if (++steps > n) { p.error = "the graph has a loop"; return false; }
        }
        out = id;
        return true;
    };

    std::vector<int> state(n, 0), order;
    std::set<int> noted;
    std::function<bool(int)> visit = [&](int id) -> bool {
        if (state[id] == 2) return true;
        if (state[id] == 1) { p.error = "the graph has a loop"; return false; }
        state[id] = 1;
        const Node& nd = g.nodes[id];
        const OpDef* d = FindOp(nd.type);
        for (int port = 0; port < d->inputs; ++port) {
            int r = -1;
            if (!resolve(port < int(nd.inputs.size()) ? nd.inputs[port] : -1, r)) return false;
            if (r >= 0 && !visit(r)) return false;
        }
        for (int port = d->inputs; port < int(nd.inputs.size()); ++port)
            if (nd.inputs[port] >= 0 && noted.insert(id).second) p.notes.push_back(nd.type + ": the matte input is not applied");
        state[id] = 2;
        order.push_back(id);
        return true;
    };

    int result = -1;
    if (!resolve(g.output, result)) return p;
    if (result >= 0 && !visit(result)) return p;
    p.result = result;

    // runs of Pixel nodes become one operation each (as Blender's pixel compile unit); anything else stands alone
    Operation cur;
    std::set<int> inRun;
    auto flush = [&]() {
        if (!cur.nodes.empty()) p.operations.push_back(cur);
        cur = Operation();
        inRun.clear();
    };
    auto outside = [&](const std::vector<int>& ins) {          // how many of these would be new inputs of the current run
        std::set<int> fresh;
        for (int u : ins) if (!inRun.count(u) && std::find(cur.inputs.begin(), cur.inputs.end(), u) == cur.inputs.end()) fresh.insert(u);
        return int(fresh.size());
    };
    for (int id : order) {
        const Node& nd = g.nodes[id];
        const OpDef* d = FindOp(nd.type);
        if (d->kind == Kind::Source) continue;
        std::vector<int> ins;
        for (int port = 0; port < d->inputs; ++port) {
            int r = -1;
            resolve(port < int(nd.inputs.size()) ? nd.inputs[port] : -1, r);
            ins.push_back(r);
        }
        if (d->kind != Kind::Pixel) flush();
        else if (!cur.nodes.empty() && (int(cur.inputs.size()) + outside(ins) > limits.maxRunInputs || int(cur.nodes.size()) >= limits.maxRunNodes)) flush();
        cur.nodes.push_back(id);
        cur.nodeInputs.push_back(ins);
        for (int u : ins) if (!inRun.count(u) && std::find(cur.inputs.begin(), cur.inputs.end(), u) == cur.inputs.end()) cur.inputs.push_back(u);
        inRun.insert(id);
        if (d->kind != Kind::Pixel) flush();
    }
    flush();

    // outputs: the nodes whose pictures leave their run
    std::vector<int> opOf(n, -1);
    for (size_t i = 0; i < p.operations.size(); ++i) for (int id : p.operations[i].nodes) opOf[id] = int(i);
    std::vector<char> used(n, 0);
    for (size_t i = 0; i < p.operations.size(); ++i)
        for (const std::vector<int>& ins : p.operations[i].nodeInputs)
            for (int u : ins) if (u >= 0 && opOf[u] >= 0 && opOf[u] != int(i)) used[u] = 1;
    if (result >= 0) used[result] = 1;
    for (Operation& op : p.operations) for (int id : op.nodes) if (used[id]) op.outputs.push_back(id);
    return p;
}

void EvalPixel(const Graph& g, const Operation& op, const float* const* in, float* const* out) {
    static const float black[4] = {0, 0, 0, 0};
    std::vector<std::pair<int, std::array<float, 4>>> local;
    auto fetch = [&](int u) -> const float* {
        if (u < 0) return black;
        for (auto& l : local) if (l.first == u) return l.second.data();
        for (size_t i = 0; i < op.inputs.size(); ++i) if (op.inputs[i] == u) return in[i];
        return black;
    };
    for (size_t k = 0; k < op.nodes.size(); ++k) {
        const Node& nd = g.nodes[op.nodes[k]];
        const OpDef* d = FindOp(nd.type);
        const float* ptrs[4] = {black, black, black, black};
        for (int port = 0; port < d->inputs && port < 4; ++port) ptrs[port] = fetch(op.nodeInputs[k][port]);
        std::array<float, 4> r{};
        d->eval(ptrs, nd, r.data());
        local.emplace_back(op.nodes[k], r);
    }
    for (size_t i = 0; i < op.outputs.size(); ++i) {
        const float* v = fetch(op.outputs[i]);
        for (int c = 0; c < 4; ++c) out[i][c] = v[c];
    }
}

// ---- running --------------------------------------------------------------------------------------------------------------------

Evaluator::~Evaluator() { Trim(); }

int Evaluator::Acquire(int w, int h) {
    std::vector<int>& list = free_[{w, h}];
    int image;
    if (!list.empty()) {
        image = list.back();
        list.pop_back();
        ++stats_.reused;
    } else {
        image = backend_.Create(w, h);
        size_[image] = {w, h};
        ++stats_.created;
    }
    ++live_;
    stats_.peakLive = (std::max)(stats_.peakLive, live_);
    return image;
}

void Evaluator::Give(int image) {
    auto it = size_.find(image);
    if (it == size_.end()) return;
    free_[it->second].push_back(image);
    --live_;
}

void Evaluator::Trim() {
    for (auto& f : free_) for (int image : f.second) { backend_.Destroy(image); size_.erase(image); }
    free_.clear();
}

int Evaluator::pooled() const {
    int c = 0;
    for (const auto& f : free_) c += int(f.second.size());
    return c;
}

void Evaluator::Release(const Result& r) {
    if (r.owned && r.image >= 0) Give(r.image);
}

Result Evaluator::Run(const Graph& g, const Plan& plan, const std::map<int, int>& sources, int w, int h) {
    if (!plan.error.empty()) return Result();
    std::map<int, int> image, refs;
    for (const Operation& op : plan.operations) for (int u : op.inputs) if (u >= 0) ++refs[u];
    int black = -1;
    auto blackImage = [&]() {
        if (black < 0) {
            black = Acquire(w, h);
            const float zero[4] = {0, 0, 0, 0};
            backend_.Clear(black, zero);
        }
        return black;
    };
    for (const Operation& op : plan.operations) {
        std::vector<int> ins, outs;
        for (int u : op.inputs) {
            if (u < 0) ins.push_back(blackImage());
            else {
                auto s = sources.find(u);
                ins.push_back(s != sources.end() ? s->second : image.at(u));
            }
        }
        for (int o : op.outputs) {
            const int img = Acquire(w, h);
            image[o] = img;
            outs.push_back(img);
        }
        backend_.Run(g, op, ins, outs);
        ++stats_.operations;
        for (int u : op.inputs) {
            if (u < 0 || sources.count(u) || u == plan.result) continue;
            if (--refs[u] == 0) { Give(image.at(u)); image.erase(u); }
        }
    }
    if (black >= 0) Give(black);
    Result r;
    if (plan.result < 0) {
        r.image = Acquire(w, h);
        const float zero[4] = {0, 0, 0, 0};
        backend_.Clear(r.image, zero);
        r.owned = true;
    } else if (sources.count(plan.result)) {
        r.image = sources.at(plan.result);
    } else {
        r.image = image.at(plan.result);
        r.owned = true;
    }
    return r;
}

// ---- the text of a read FX Tree (fx_tree.cpp has the script that makes it) ---------------------------------------------------------

static std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t from = 0;
    for (;;) {
        const size_t at = s.find(sep, from);
        if (at == std::string::npos) { out.push_back(s.substr(from)); break; }
        out.push_back(s.substr(from, at - from));
        from = at + 1;
    }
    return out;
}

static std::string Lower(std::string s) { for (char& c : s) c = char(std::tolower((unsigned char)c)); return s; }

bool ParseTreeText(const std::string& text, const std::string& output, fx::Graph& graph, std::string& error) {
    graph = fx::Graph();
    std::vector<std::vector<int>> links;
    std::vector<std::string> names;
    for (const std::string& line : Split(text, '\n')) {
        if (line.empty()) continue;
        const std::vector<std::string> f = Split(line, '\t');
        if (f.size() < 6 || f[0] != "N") { error = "unexpected line in the FX tree text"; return false; }
        const size_t index = size_t(std::atoi(f[1].c_str()));
        if (index != graph.nodes.size()) { error = "operators out of order in the FX tree text"; return false; }
        fx::Node node;
        node.type = f[2];
        const std::string lname = Lower(f[3]);
        if ((node.type == "ClipInOp" || node.type == "FileInputOp") && lname.find("viewport") != std::string::npos) node.type = "Viewport";
        std::vector<int> in;
        if (!f[4].empty()) for (const std::string& k : Split(f[4], ',')) in.push_back(std::atoi(k.c_str()));
        node.inputs = in;
        for (const std::string& kv : Split(f[5], ';')) {
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            node.params[kv.substr(0, eq)] = float(std::atof(kv.c_str() + eq + 1));
        }
        auto a = node.params.find("Active");
        node.active = a == node.params.end() || a->second != 0.0f;
        names.push_back(f[3]);
        graph.nodes.push_back(std::move(node));
    }
    // a node that appears only as a viewport source has no inputs to follow; the output is the named operator or the last unused one
    int out = -1;
    if (!output.empty()) {
        for (size_t i = 0; i < names.size(); ++i) if (names[i] == output) out = int(i);
        if (out < 0) { error = "no operator named " + output + " in the tree"; return false; }
    } else {
        for (size_t i = 0; i < graph.nodes.size() && out < 0; ++i) if (graph.nodes[i].type == "ClipOutOp") out = int(i);   // the tree's own output
        if (out < 0) {
            std::vector<char> used(graph.nodes.size(), 0);
            for (const fx::Node& n : graph.nodes) for (int u : n.inputs) if (u >= 0 && u < int(used.size())) used[u] = 1;
            for (size_t i = 0; i < used.size(); ++i) if (!used[i]) out = int(i);
        }
    }
    graph.output = out;
    return true;
}

}  // namespace fx
