#include <windows.h>
#include <xsi_application.h>
#include <xsi_clusterproperty.h>
#include <xsi_context.h>
#include <xsi_decl.h>
#include <xsi_floatarray.h>
#include <xsi_doublearray.h>
#include <xsi_longarray.h>
#include <xsi_geometryaccessor.h>
#include <xsi_model.h>
#include <xsi_polygonmesh.h>
#include <xsi_primitive.h>
#include <xsi_project.h>
#include <xsi_property.h>
#include <xsi_selection.h>
#include <xsi_x3dobject.h>
#include "scene_timing.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <vector>

using namespace XSI;

namespace {

double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Sample {
    bool ok = false;
    double evaluate = 0, positions = 0, topology = 0, normals = 0, uvs = 0;   // milliseconds
    long vertices = 0, triangles = 0;
    unsigned long long hash = 0;   // of the positions, to see whether the mesh moved
    double Total() const { return evaluate + positions + topology + normals + uvs; }
};

// Everything a renderer needs from one mesh at one frame, in its final (fully deformed) state.
Sample ReadMesh(const X3DObject& object, double frame) {
    Sample s;
    double t = Now();
    auto lap = [&t]() { const double n = Now(), d = n - t; t = n; return d; };
    const Primitive prim = object.GetActivePrimitive(frame);
    const PolygonMesh mesh(prim.GetGeometry(frame, siConstructionModeSecondaryShape));
    if (!mesh.IsValid()) return s;
    const CGeometryAccessor acc = mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, 0);
    s.vertices = acc.GetVertexCount();
    s.evaluate = lap();
    CDoubleArray pos;
    if (acc.GetVertexPositions(pos) != CStatus::OK) return s;
    s.positions = lap();
    CLongArray triVertices, triNodes;
    acc.GetTriangleVertexIndices(triVertices);
    acc.GetTriangleNodeIndices(triNodes);
    s.triangles = triVertices.GetCount() / 3;
    s.topology = lap();
    CFloatArray normals;
    acc.GetNodeNormals(normals);
    s.normals = lap();
    const CRefArray uvSets = acc.GetUVs();
    if (uvSets.GetCount() > 0) { CFloatArray uv; ClusterProperty(uvSets[0]).GetValues(uv); }
    s.uvs = lap();
    unsigned long long h = 1469598103934665603ull;
    for (LONG i = 0; i < pos.GetCount(); ++i) { const double v = pos[i]; unsigned long long bits; std::memcpy(&bits, &v, 8); h = (h ^ bits) * 1099511628211ull; }
    s.hash = h;
    s.ok = true;
    return s;
}

// The selected polygon meshes; every polygon mesh of the scene when none is selected.
std::vector<X3DObject> Meshes(bool& fromSelection) {
    Application app;
    std::vector<X3DObject> out;
    Selection sel = app.GetSelection();
    for (LONG i = 0; i < sel.GetCount(); ++i) {
        const X3DObject o(sel[i]);
        if (o.IsValid() && o.GetType() == siPolyMeshType) out.push_back(o);
    }
    fromSelection = !out.empty();
    if (out.empty()) {
        const CRefArray all = app.GetActiveSceneRoot().FindChildren2(L"", siPolyMeshType, CStringArray(), true);
        for (LONG i = 0; i < all.GetCount(); ++i) { const X3DObject o(all[i]); if (o.IsValid()) out.push_back(o); }
    }
    return out;
}

double PlayValue(const wchar_t* name, double fallback) {
    const Property pc(Application().GetActiveProject().GetProperties().GetItem(L"Play Control"));
    if (!pc.IsValid()) return fallback;
    const CValue v = pc.GetParameterValue(name);
    return v.IsEmpty() ? fallback : double(v);
}

struct Totals {
    int reads = 0, failed = 0, moved = 0;
    Sample sum;
    double worst = 0;
    long vertices = 0, triangles = 0;
    unsigned long long lastHash = 0;
    void Add(const Sample& s) {
        if (!s.ok) { ++failed; return; }
        if (reads && s.hash != lastHash) ++moved;
        lastHash = s.hash;
        ++reads;
        sum.evaluate += s.evaluate; sum.positions += s.positions; sum.topology += s.topology; sum.normals += s.normals; sum.uvs += s.uvs;
        worst = (std::max)(worst, s.Total());
        vertices = s.vertices; triangles = s.triangles;
    }
};

void Table(std::ostringstream& o, const std::vector<std::string>& names, const std::vector<Totals>& totals) {
    o << "average ms per read: evaluate | positions | triangles | normals | uvs | total (worst)\n";
    double all = 0;
    long vertices = 0, triangles = 0;
    std::vector<size_t> order(totals.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto avg = [&](size_t i) { return totals[i].reads ? totals[i].sum.Total() / totals[i].reads : 0.0; };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return avg(a) > avg(b); });
    char line[400];
    for (size_t k = 0; k < order.size(); ++k) {
        const size_t i = order[k];
        const Totals& t = totals[i];
        all += avg(i); vertices += t.vertices; triangles += t.triangles;
        if (k >= 20) continue;   // the slowest twenty
        const double n = t.reads ? t.reads : 1;
        snprintf(line, sizeof line, "  %-40.40s %7ld verts %7ld tris  %7.3f | %6.3f | %6.3f | %6.3f | %6.3f | %7.3f (%.3f)  moved %d of %d%s\n", names[i].c_str(), t.vertices, t.triangles,
                 t.sum.evaluate / n, t.sum.positions / n, t.sum.topology / n, t.sum.normals / n, t.sum.uvs / n, avg(i), t.worst, t.moved, t.reads > 0 ? t.reads - 1 : 0, t.failed ? "  (some reads failed)" : "");
        o << line;
    }
    snprintf(line, sizeof line, "all %zu meshes: %ld vertices, %ld triangles, %.3f ms per frame -> reading alone allows %.0f frames per second\n", totals.size(), vertices, triangles, all, all > 0 ? 1000.0 / all : 0.0);
    o << line;
}

std::map<std::string, int> g_events;
std::set<std::string> g_changed;   // first few objects named by value changes

std::string EventText() {
    std::ostringstream o;
    o << "events since the last report:";
    if (g_events.empty()) o << " none";
    for (const auto& e : g_events) o << " " << e.first << "=" << e.second;
    o << "\n";
    for (const auto& n : g_changed) o << "  value change on " << n << "\n";
    return o.str();
}

struct Live {
    bool on = false;
    std::vector<X3DObject> meshes;
    std::vector<std::string> names;
    std::vector<Totals> totals;
    double lastFrame = -1e300, started = 0;
    int redraws = 0, frames = 0, sameFrame = 0;
} g_live;

}  // namespace

void CountEvent(const char* kind, const CRef& context) {
    ++g_events[kind];
    if (std::strcmp(kind, "value") == 0 && g_changed.size() < 15) {
        Context ctx(context);
        const CRef object = ctx.GetAttribute(L"Object");
        if (object.IsValid()) g_changed.insert(object.GetAsText().GetAsciiString());
    }
}

void SceneTiming() {
    bool selected = false;
    const std::vector<X3DObject> meshes = Meshes(selected);
    if (meshes.empty()) { Report("scene timing: no polygon mesh in the scene\n", true); return; }
    const double first = PlayValue(L"In", 1), last = PlayValue(L"Out", 100);
    const double end = (std::min)(last, first + 119);   // 120 frames at most
    std::vector<std::string> names;
    std::vector<Totals> totals(meshes.size());
    for (const X3DObject& m : meshes) names.push_back(m.GetFullName().GetAsciiString());
    const double t0 = Now();
    int frames = 0;
    for (double f = first; f <= end + 1e-6; f += 1.0, ++frames)
        for (size_t i = 0; i < meshes.size(); ++i) totals[i].Add(ReadMesh(meshes[i], f));
    std::ostringstream o;
    o << "--- scene timing: " << meshes.size() << (selected ? " selected" : "") << " meshes, frames " << first << " to " << end << " (" << frames << "), " << int(Now() - t0) << " ms in all ---\n";
    Table(o, names, totals);
    Report(o.str() + EventText(), true);
}

void LiveTimingToggle() {
    if (!g_live.on) {
        bool selected = false;
        g_live = Live{};
        g_live.meshes = Meshes(selected);
        for (const X3DObject& m : g_live.meshes) g_live.names.push_back(m.GetFullName().GetAsciiString());
        g_live.totals.resize(g_live.meshes.size());
        g_live.on = !g_live.meshes.empty();
        g_live.started = Now();
        g_events.clear(); g_changed.clear();
        Report(g_live.on ? "live timing ON for " + std::to_string(g_live.meshes.size()) + " meshes: play the timeline with a view in XsiVulkan, then run XsiVkLiveTiming again\n"
                         : std::string("live timing: no polygon mesh in the scene\n"), true);
        return;
    }
    g_live.on = false;
    std::ostringstream o;
    const double seconds = (Now() - g_live.started) / 1000.0;
    o << "--- live timing: " << seconds << " s, " << g_live.redraws << " redraws of XsiVulkan views, " << g_live.frames << " frame changes read, " << g_live.sameFrame << " redraws on an unchanged frame ---\n";
    if (g_live.frames) Table(o, g_live.names, g_live.totals);
    else o << "nothing was read: is a view set to XsiVulkan?\n";
    Report(o.str() + EventText(), true);
}

void LiveTimingFrame() {
    if (!g_live.on) return;
    ++g_live.redraws;
    const double frame = PlayValue(L"Current", 1);
    if (std::fabs(frame - g_live.lastFrame) < 1e-6) { ++g_live.sameFrame; return; }
    g_live.lastFrame = frame;
    ++g_live.frames;
    for (size_t i = 0; i < g_live.meshes.size(); ++i)
        if (g_live.meshes[i].IsValid()) g_live.totals[i].Add(ReadMesh(g_live.meshes[i], frame));
}
