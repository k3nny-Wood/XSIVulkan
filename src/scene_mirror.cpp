#include <windows.h>
#include <xsi_application.h>
#include <xsi_decl.h>
#include <xsi_floatarray.h>
#include <xsi_doublearray.h>
#include <xsi_filter.h>
#include <xsi_longarray.h>
#include <xsi_geometryaccessor.h>
#include <xsi_kinematics.h>
#include <xsi_kinematicstate.h>
#include <xsi_matrix4.h>
#include <xsi_model.h>
#include <xsi_parameter.h>
#include <xsi_polygonmesh.h>
#include <xsi_primitive.h>
#include <xsi_property.h>
#include <xsi_selection.h>
#include <xsi_siobject.h>
#include <xsi_transformation.h>
#include <xsi_x3dobject.h>
#include "scene_mirror.h"
#include "scene_timing.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <map>
#include <set>

using namespace XSI;

namespace {

struct Entry {
    X3DObject object;
    Parameter visibility;   // cached: looking the property up again is slow
    long vertexCount = -1, triangleCount = -1, nodeCount = -1;
    std::vector<uint32_t> nodeVertex;   // a renderer vertex is an XSI node (a vertex with one normal)
    bool visible = false, uploaded = false;
    unsigned long long positionsHash = 0;   // of the points last read
};

std::map<uint32_t, Entry> g_meshes;   // by object id
struct Other { X3DObject object; Parameter visibility; bool visible = false; };
std::vector<Other> g_others;          // objects that are not polygon meshes
int g_pending = kListChanged;
bool g_reset = false;
int g_summaries = 0;
bool g_trace = false;
int g_traceLines = 0, g_traceSame = 0;
std::string g_traceLast;
std::map<uint32_t, unsigned long long> g_traceHashes;

Parameter VisibilityOf(const X3DObject& o) {
    const Property vis(o.GetProperties().GetItem(L"Visibility"));
    return vis.IsValid() ? Parameter(vis.GetParameters().GetItem(L"viewvis")) : Parameter();
}

bool IsVisible(const Parameter& p) {
    if (!p.IsValid()) return true;
    const CValue v = p.GetValue();
    return v.IsEmpty() || bool(v);
}

std::set<uint32_t> g_lastObjects;   // the objects last selected as whole objects: component tools work on these

// A selected point, edge or polygon comes as a plain reference named like "model.cube.pnt[6]", with no parent to
// follow: the object is the mirrored one whose full name the text starts with (the longest, if several do).
bool ObjectOfComponent(const CString& text, X3DObject& found, uint32_t& id) {
    const std::wstring name(text.GetWideString());
    size_t best = 0;
    auto consider = [&](const X3DObject& o) {
        if (!o.IsValid()) return;
        const std::wstring prefix = std::wstring(o.GetFullName().GetWideString()) + L".";
        if (prefix.size() > best && name.compare(0, prefix.size(), prefix) == 0) { best = prefix.size(); found = o; id = uint32_t(o.GetObjectID()); }
    };
    for (const auto& m : g_meshes) consider(m.second.object);
    for (const Other& o : g_others) consider(o.object);
    return best != 0;
}

// The 3D objects being worked on: those behind the current selection (a selected point or cluster counts for its
// object) and, under a component filter, the objects last selected, which stay in edit with nothing selected.
std::set<uint32_t> SelectedObjects(CRefArray* refs) {
    std::set<uint32_t> out, whole;
    auto add = [&](const X3DObject& o, uint32_t id) { if (out.insert(id).second && refs) refs->Add(o.GetRef()); };
    Selection sel = Application().GetSelection();
    for (LONG i = 0; i < sel.GetCount(); ++i) {
        CRef r = sel[i];
        bool resolved = false;
        for (int up = 0; up < 4 && r.IsValid() && !resolved; ++up) {
            const X3DObject o(r);
            if (o.IsValid()) {
                add(o, uint32_t(o.GetObjectID()));
                if (up == 0) whole.insert(uint32_t(o.GetObjectID()));
                resolved = true;
            } else {
                r = SIObject(r).GetParent();
            }
        }
        if (!resolved) {
            X3DObject o;
            uint32_t id = 0;
            if (ObjectOfComponent(sel[i].GetAsText(), o, id)) add(o, id);
        }
    }
    std::wstring filter(sel.GetFilter().GetName().GetWideString());
    for (wchar_t& c : filter) c = wchar_t(towlower(c));
    if (filter.find(L"object") != std::wstring::npos) {
        if (!whole.empty()) g_lastObjects = whole;
        else if (sel.GetCount() == 0) g_lastObjects.clear();
    } else {
        for (uint32_t id : g_lastObjects) {
            const auto m = g_meshes.find(id);
            if (m != g_meshes.end() && m->second.object.IsValid()) add(m->second.object, id);
        }
    }
    return out;
}

unsigned long long Hash(const CDoubleArray& values) {
    unsigned long long h = 1469598103934665603ull;
    for (LONG i = 0; i < values.GetCount(); ++i) { const double v = values[i]; unsigned long long bits; std::memcpy(&bits, &v, 8); h = (h ^ bits) * 1099511628211ull; }
    return h;
}

// Reads the fully deformed mesh. Triangles are read when `topology` is set or the element counts changed;
// otherwise only positions and normals are. With `onlyIfMoved` nothing more is done when no point has moved.
bool Upload(uint32_t id, Entry& e, bool topology, std::string& err, bool onlyIfMoved = false) {
    const PolygonMesh mesh(e.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
    if (!mesh.IsValid()) return true;
    const CGeometryAccessor acc = mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, 0);
    const long vertices = acc.GetVertexCount(), triangles = acc.GetTriangleCount(), nodes = acc.GetNodeCount();
    if (!e.uploaded || vertices != e.vertexCount || triangles != e.triangleCount || nodes != e.nodeCount) topology = true;

    CDoubleArray positions;
    acc.GetVertexPositions(positions);
    const unsigned long long hash = Hash(positions);
    if (onlyIfMoved && !topology && hash == e.positionsHash) return true;

    std::vector<uint32_t> indices;
    if (topology) {
        CLongArray triVertices, triNodes;
        acc.GetTriangleVertexIndices(triVertices);
        acc.GetTriangleNodeIndices(triNodes);
        if (triVertices.GetCount() != triNodes.GetCount()) return true;
        e.nodeVertex.assign(size_t(nodes), 0);
        indices.resize(size_t(triNodes.GetCount()));
        for (LONG i = 0; i < triNodes.GetCount(); ++i) {
            const LONG n = triNodes[i];
            if (n < 0 || n >= nodes) return true;
            indices[size_t(i)] = uint32_t(n);
            e.nodeVertex[size_t(n)] = uint32_t(triVertices[i]);
        }
    }

    CFloatArray normals;
    acc.GetNodeNormals(normals);
    if (positions.GetCount() < vertices * 3 || normals.GetCount() < nodes * 3) return true;
    std::vector<float> data(size_t(nodes) * 6);
    for (long n = 0; n < nodes; ++n) {
        const uint32_t v = e.nodeVertex[size_t(n)];
        if (v >= uint32_t(vertices)) return true;
        float* d = &data[size_t(n) * 6];
        for (int k = 0; k < 3; ++k) { d[k] = float(positions[LONG(v * 3 + k)]); d[3 + k] = normals[LONG(n * 3 + k)]; }
    }
    static const uint32_t none = 0;
    const uint32_t* tri = topology ? (indices.empty() ? &none : indices.data()) : nullptr;
    if (!InteropSetMesh(id, data.data(), uint32_t(nodes), tri, uint32_t(indices.size()), err)) { e.uploaded = false; return false; }
    e.vertexCount = vertices; e.triangleCount = triangles; e.nodeCount = nodes; e.positionsHash = hash; e.uploaded = true;
    return true;
}

// XSI matrices use row vectors; its rows laid out one after another are the column-major matrix for column vectors.
void GlobalMatrix(const X3DObject& o, float m[16]) {
    const MATH::CMatrix4 x = o.GetKinematics().GetGlobal().GetTransform().GetMatrix4();
    for (short r = 0; r < 4; ++r) for (short c = 0; c < 4; ++c) m[r * 4 + c] = float(x.GetValue(r, c));
}

// What is selected, what it resolves to, and whether any mesh has moved since the last redraw.
void Trace(bool full) {
    std::string line = std::string("trace: ") + (full ? "scene changed" : "no event") + ", mouse "
        + ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000 ? "down" : "up");
    Selection sel = Application().GetSelection();
    line += ", selected " + std::to_string(sel.GetCount());
    for (LONG i = 0; i < sel.GetCount() && i < 4; ++i) {
        CRef r = sel[i];
        line += "\n    item";
        for (int up = 0; up < 5 && r.IsValid(); ++up) {
            const SIObject so(r);
            line += std::string(up ? "  <-  " : " ") + "[" + r.GetClassIDName().GetAsciiString() + " | " + (so.IsValid() ? so.GetType().GetAsciiString() : "?")
                  + " | " + r.GetAsText().GetAsciiString() + "]";
            const X3DObject o(r);
            if (o.IsValid()) { line += g_meshes.count(uint32_t(o.GetObjectID())) ? " = mirrored mesh" : " = object, not a mirrored mesh"; break; }
            if (!so.IsValid()) break;
            r = so.GetParent();
        }
    }
    int moved = 0;
    for (auto& m : g_meshes) {
        if (!m.second.visible || !m.second.object.IsValid()) continue;
        const PolygonMesh mesh(m.second.object.GetActivePrimitive().GetGeometry(DBL_MAX, siConstructionModeSecondaryShape));
        if (!mesh.IsValid()) continue;
        CDoubleArray positions;
        mesh.GetGeometryAccessor(siConstructionModeSecondaryShape, siCatmullClark, 0).GetVertexPositions(positions);
        const unsigned long long h = Hash(positions);
        const auto before = g_traceHashes.find(m.first);
        if (before != g_traceHashes.end() && before->second != h) { ++moved; line += std::string("\n    points moved: ") + m.second.object.GetFullName().GetAsciiString(); }
        g_traceHashes[m.first] = h;
    }
    if (line == g_traceLast && !moved) { ++g_traceSame; return; }
    g_traceLast = line;
    Report(line + (g_traceSame ? "   (after " + std::to_string(g_traceSame) + " identical redraws)" : std::string()) + "\n", true);
    g_traceSame = 0;
    if (++g_traceLines >= 150) { g_trace = false; Report("trace: stopped after 150 entries\n", true); }
}

// The list of objects, their visibility and the geometry of every visible mesh.
bool Rescan(std::string& err) {
    const CRefArray all = Application().GetActiveSceneRoot().FindChildren2(L"", L"", CStringArray(), true);
    std::set<uint32_t> present;
    g_others.clear();
    for (LONG i = 0; i < all.GetCount(); ++i) {
        const X3DObject o(all[i]);
        if (!o.IsValid()) continue;
        if (o.GetType() != siPolyMeshType) {
            Other other{o, VisibilityOf(o), false};
            other.visible = IsVisible(other.visibility);
            g_others.push_back(other);
            continue;
        }
        const uint32_t id = uint32_t(o.GetObjectID());
        present.insert(id);
        Entry& e = g_meshes[id];
        e.object = o;
        e.visibility = VisibilityOf(o);
        e.visible = IsVisible(e.visibility);
        if (e.visible && !Upload(id, e, false, err)) return false;
    }
    for (auto it = g_meshes.begin(); it != g_meshes.end();) {
        if (present.count(it->first)) { ++it; continue; }
        InteropRemoveMesh(it->first);
        it = g_meshes.erase(it);
    }
    return true;
}

// After a frame or parameter change: the known objects' visibility, then the visible meshes. On a frame change alone
// a mesh whose points stayed put is left as it is; after a parameter change its normals are read again too.
bool Update(int what, std::string& err) {
    for (Other& o : g_others) if (o.object.IsValid()) o.visible = IsVisible(o.visibility);
    const bool value = (what & kValueChanged) != 0;
    const std::set<uint32_t> selected = value ? SelectedObjects(nullptr) : std::set<uint32_t>();
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!e.object.IsValid()) continue;
        e.visible = IsVisible(e.visibility);
        if (!e.visible) continue;
        // an edit can rewire triangles without changing any count: read them again for what is being worked on
        if (!Upload(m.first, e, selected.count(m.first) != 0, err, !value)) return false;
    }
    return true;
}

// A redraw without any event while a mouse button is held: tools change things during a drag without telling anyone.
// The selection says where to look; meshes whose points moved are updated.
bool UpdateDragged(std::string& err) {
    const std::set<uint32_t> selected = SelectedObjects(nullptr);
    bool otherSelected = false;   // a bone, control, lattice, curve...: it may be deforming any mesh
    for (uint32_t id : selected) otherSelected = otherSelected || !g_meshes.count(id);
    for (auto& m : g_meshes) {
        Entry& e = m.second;
        if (!(selected.count(m.first) || otherSelected) || !e.visible || !e.object.IsValid()) continue;
        if (!Upload(m.first, e, false, err, true)) return false;
    }
    return true;
}

}  // namespace

void MirrorSceneChanged(MirrorChange what) { g_pending |= what; }

void MirrorReset() { g_reset = true; g_pending |= kListChanged; g_summaries = 0; }

bool MirrorSync(std::vector<DrawItem>& items, std::string& err, const char** work) {
    const auto t0 = std::chrono::steady_clock::now();
    if (g_reset) { InteropClearMeshes(); g_meshes.clear(); g_others.clear(); g_lastObjects.clear(); g_reset = false; }
    const int what = g_pending;
    g_pending = 0;
    const bool full = (what & kListChanged) != 0;
    if (full) {
        *work = "rescan";
        if (!Rescan(err)) return false;
    } else if (what) {
        *work = (what & kValueChanged) ? "value" : "time";
        if (!Update(what, err)) return false;
    } else if ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) {
        *work = "drag";
        if (!UpdateDragged(err)) return false;
    } else {
        *work = "idle";
    }
    if (g_trace) Trace(what != 0);
    items.clear();
    long vertices = 0, triangles = 0;
    for (auto& m : g_meshes) {
        const Entry& e = m.second;
        if (!e.visible || !e.uploaded || !e.object.IsValid()) continue;
        DrawItem d{};
        d.mesh = m.first;
        GlobalMatrix(e.object, d.model);
        d.color[0] = d.color[1] = d.color[2] = 0.72f; d.color[3] = 1.0f;   // one grey until materials are read
        items.push_back(d);
        vertices += e.vertexCount; triangles += e.triangleCount;
    }
    if (full && !items.empty() && g_summaries < 5) {
        ++g_summaries;
        char line[200];
        snprintf(line, sizeof line, "mirror: %zu meshes drawn, %ld vertices, %ld triangles, synced in %.1f ms\n", items.size(), vertices, triangles,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        Report(line, true);
    }
    return true;
}

void MirrorTraceToggle() {
    g_trace = !g_trace;
    g_traceLines = 0; g_traceSame = 0; g_traceLast.clear(); g_traceHashes.clear();
    Report(g_trace ? "trace ON\n" : "trace OFF\n", true);
}

CRefArray MirrorOverlayObjects() {
    CRefArray out;
    const std::set<uint32_t> selected = SelectedObjects(&out);
    for (const Other& o : g_others)
        if (o.visible && o.object.IsValid() && !selected.count(uint32_t(o.object.GetObjectID()))) out.Add(o.object.GetRef());
    return out;
}
