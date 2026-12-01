#include "isolation.h"
#include <GL/gl.h>
#include <xsi_application.h>
#include <cstring>
#include <map>
#include <string>
#include <unordered_set>

void Report(const std::string& text, bool append);

namespace {

struct View {
    unsigned generation = 0;
    bool off = true;                     // nothing is isolated: no more questions
    std::map<uint32_t, bool> shown;      // what has been settled
    std::set<uint32_t> before;           // left out until the latest isolate command
};

unsigned g_generation = 0;   // 0: no isolate command so far, so nothing can be isolated
std::map<HDC, View> g_views;

// One drawn point, line or polygon, reduced to a number: where its corners are.
unsigned long long Mix(const GLfloat* values, int count) {
    unsigned long long h = 1469598103934665603ull;
    for (int i = 0; i < count; ++i) { uint32_t bits; std::memcpy(&bits, &values[i], 4); h = (h ^ bits) * 1099511628211ull; }
    return h;
}

// What drawing would produce, as one number per primitive. `list` null: the whole scene.
bool Drawn(const XSI::CGraphicSequencer& sequencer, const XSI::CRefArray* list, std::vector<unsigned long long>& out) {
    static std::vector<GLfloat> buffer(1 << 20);
    out.clear();
    for (;;) {
        glFeedbackBuffer(GLsizei(buffer.size()), GL_3D, buffer.data());
        glRenderMode(GL_FEEDBACK);
        if (list) sequencer.RenderListUsingMode(*list, XSI::siWireframe);
        else sequencer.RenderSceneUsingMode(XSI::siWireframe, XSI::siRenderDefault);
        const GLint n = glRenderMode(GL_RENDER);
        if (n < 0) {   // did not fit
            if (buffer.size() >= (size_t(1) << 27)) return false;
            buffer.resize(buffer.size() * 4);
            continue;
        }
        for (GLint i = 0; i < n;) {
            const int token = int(buffer[i++]);
            int count = 0;
            if (token == GL_LINE_TOKEN || token == GL_LINE_RESET_TOKEN) count = 6;
            else if (token == GL_POINT_TOKEN || token == GL_BITMAP_TOKEN || token == GL_DRAW_PIXEL_TOKEN || token == GL_COPY_PIXEL_TOKEN) count = 3;
            else if (token == GL_POLYGON_TOKEN && i < n) count = 3 * int(buffer[i++]);
            else if (token == GL_PASS_THROUGH_TOKEN) { ++i; continue; }
            else return false;
            if (count <= 0 || count > n - i) return false;
            out.push_back(Mix(&buffer[i], count));
            i += count;
        }
        return true;
    }
}

}  // namespace

void IsolationChanged() { ++g_generation; }
void IsolationReset() { g_views.clear(); g_generation = 0; }

std::set<uint32_t> IsolationHidden(const XSI::CGraphicSequencer& sequencer, const IsolationCandidates& candidates, bool moved) {
    std::set<uint32_t> hidden;
    if (!g_generation) return hidden;
    View& view = g_views[wglGetCurrentDC()];
    const bool fresh = view.generation != g_generation;
    if (fresh) {
        for (const auto& s : view.shown) if (!s.second) view.before.insert(s.first);
        view.shown.clear();
        view.off = false;
        view.generation = g_generation;
    }
    if (view.off) return hidden;
    bool unsettled = false;
    for (const auto& c : candidates) unsettled = unsettled || !view.shown.count(c.first);
    // what was out of the camera's sight stays so until the camera moves
    if (unsettled && (fresh || moved)) {
        std::vector<std::pair<uint32_t, std::vector<unsigned long long>>> seen;
        std::vector<unsigned long long> drawn;
        for (const auto& c : candidates) {
            if (view.shown.count(c.first)) continue;
            XSI::CRefArray one;
            one.Add(c.second);
            if (Drawn(sequencer, &one, drawn) && !drawn.empty()) seen.push_back({c.first, drawn});
        }
        if (!seen.empty() && Drawn(sequencer, nullptr, drawn)) {
            const std::unordered_set<unsigned long long> scene(drawn.begin(), drawn.end());
            bool returned = false;
            for (const auto& object : seen) {
                size_t found = 0;
                for (unsigned long long primitive : object.second) found += scene.count(primitive);
                const bool in = found * 2 > object.second.size();   // most of it: a selection may add a few things of its own
                view.shown[object.first] = in;
                returned = returned || (in && view.before.count(object.first));
            }
            bool out = false;
            for (const auto& s : view.shown) out = out || !s.second;
            // something that had been left out is back and nothing is missing: the isolation has been ended
            if (returned && !out) { view.off = true; view.shown.clear(); view.before.clear(); return hidden; }
            if (out) view.before.clear();
        }
    }
    bool isolated = false;
    for (const auto& s : view.shown) isolated = isolated || !s.second;
    if (!isolated) return hidden;
    for (const auto& c : candidates) {
        const auto known = view.shown.find(c.first);
        if (known == view.shown.end() || !known->second) hidden.insert(c.first);
    }
    return hidden;
}
