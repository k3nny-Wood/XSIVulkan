// Softimage add-on: a Vulkan viewport.
//   "XsiVkAudit"  display callback: once per session, writes the viewport's OpenGL report
//   "XsiVulkan"   custom view mode (Realtime Shaders menu): the scene's polygon meshes drawn by Vulkan, composited with
//                 depth into XSI's frame, then XSI's own wireframe for selected and non-mesh objects
#include <windows.h>
#include <xsi_application.h>
#include <xsi_command.h>
#include <xsi_context.h>
#include <xsi_decl.h>
#include <xsi_graphicsequencer.h>
#include <xsi_graphicsequencercontext.h>
#include <xsi_argument.h>
#include <xsi_menu.h>
#include <xsi_menuitem.h>
#include <xsi_pluginregistrar.h>
#include <xsi_status.h>
#include "gl_api.h"
#include "interop.h"
#include "image_file.h"
#include "fx_tree.h"
#include "isolation.h"
#include "megascans.h"
#include "render_stall.h"
#include "scene_mirror.h"
#include "scene_timing.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <map>
#include <set>
#include <memory>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#define PLUGIN_EXPORT extern "C" __declspec(dllexport)

constexpr const char* const kBuildLabel = "1.2.1";   // the release; tools/package.py names the package after it
void Report(const std::string& text, bool append);   // defined below; shared with scene_timing.cpp

namespace {

struct Rect { GLint x = 0, y = 0, w = 0, h = 0; };
std::map<HDC, Rect> g_wholeViews;   // each view's viewport at the start of its latest frame
int g_viewReports = 0;

bool g_audited = false, g_failed = false, g_reported = false;
bool g_restartDevice = false;   // XsiVkRefresh after a failure: the next redraw makes the Vulkan device anew (it needs the view's OpenGL context)
bool g_invertNormalY = false;   // XsiVkFlipNormals

// XsiVkStats: where the time of each redraw goes, and how often redraws really happen.
struct Bucket { int redraws = 0; double sync = 0, render = 0, overlay = 0; };
struct Stats { bool on = false; double first = 0, last = 0; int redraws = 0; std::map<std::string, Bucket> work; } g_stats;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
double g_lastDraw = 0;                    // when a view last drew with this mode (0: never)
constexpr bool kIdleReleaseOn = false;
constexpr double kIdleReleaseMs = 30000;  // no view drew for this long: the renderer's copies of the scene are freed

void CountRedraw(const char* work, double start, double sync, double render, double overlay) {
    if (!g_stats.on) return;
    if (!g_stats.redraws) g_stats.first = start;
    g_stats.last = start;
    ++g_stats.redraws;
    Bucket& b = g_stats.work[work];
    ++b.redraws; b.sync += sync; b.render += render; b.overlay += overlay;
}

std::string StatsText() {
    std::ostringstream o;
    const double seconds = (g_stats.last - g_stats.first) / 1000.0;
    o << "--- redraw statistics: " << g_stats.redraws << " redraws of XsiVulkan views";
    if (g_stats.redraws > 1 && seconds > 0) o << " over " << seconds << " s = " << (g_stats.redraws - 1) / seconds << " per second";
    o << " ---\naverage ms per redraw: reading the scene | Vulkan render | XSI overlay\n";
    for (const auto& w : g_stats.work) {
        char line[160];
        const double n = w.second.redraws;
        snprintf(line, sizeof line, "  %-7s %5d redraws   %8.2f | %7.2f | %7.2f\n", w.first.c_str(), w.second.redraws, w.second.sync / n, w.second.render / n, w.second.overlay / n);
        o << line;
    }
    return o.str();
}

void Log(const std::string& s, XSI::siSeverityType sev = XSI::siInfoMsg) {
    XSI::Application().LogMessage(XSI::CString(("[XsiVulkan] " + s).c_str()), sev);
}

std::string ReportPath() {
    char dir[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, dir);
    return std::string(dir) + "xsivk_report.txt";
}


// Camera moves change camera and view parameters all the time and leave the geometry alone.
bool OnlyViewChange(XSI::CRef& event) {
    XSI::Context ctx(event);
    const XSI::CRef object = ctx.GetAttribute(L"Object");
    if (!object.IsValid()) return false;
    std::string name = object.GetAsText().GetAsciiString();
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return char(std::tolower(static_cast<unsigned char>(c))); });
    return name.find("camera") != std::string::npos || name.find("camdisp") != std::string::npos || name.compare(0, 5, "views") == 0;
}

// The render core's freeze (render_stall.h): installs the workaround once the render core is there, and tells when it was needed.
void CheckRenderStall() {
    static bool told = false;
    const char* why = nullptr;
    const bool on = RenderStallInstall(&why);
    if (!told && (on || why)) {
        told = true;
        if (on) Log("render freeze workaround on");
        else Log(std::string("render freeze workaround off: ") + why, XSI::siWarningMsg);
    }
    const RenderStallCounts counts = RenderStallTake();
    if (counts.refused) Log("render freeze workaround: stopped the render core starting a second render thread (" + std::to_string(counts.refused) + " time(s))");
    if (!counts.stalls) return;
    std::ostringstream o;
    o << "render freeze workaround: " << counts.stalls << " pause(s) of the render core waited " << counts.seconds << " s in all; the quit signal was sent again " << counts.signals << " time(s)";
    Log(o.str());
}

}  // namespace

void Report(const std::string& text, bool append) {
    FILE* f = nullptr;
    if (fopen_s(&f, ReportPath().c_str(), append ? "a" : "w") == 0 && f) { fputs(text.c_str(), f); fclose(f); }
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) if (line.size() < 400) Log(line);   // the long extension list stays in the file
}

// ---- refining a still view ----
// Softimage draws a view only when something changes. While a view's average can use more frames, its window is asked
// to repaint shortly after each one, from XSI's own message loop.
namespace {
std::set<HWND> g_repaint;
UINT_PTR g_repaintTimer = 0;

void CALLBACK Repaint(HWND, UINT, UINT_PTR id, DWORD) {
    KillTimer(nullptr, id);
    g_repaintTimer = 0;
    for (HWND window : g_repaint) if (IsWindow(window) && IsWindowVisible(window)) InvalidateRect(window, nullptr, FALSE);
    g_repaint.clear();
}

void AskRepaint(HWND window, UINT milliseconds) {
    if (!window) return;
    g_repaint.insert(window);
    g_repaintTimer = SetTimer(nullptr, g_repaintTimer, milliseconds, Repaint);
}

void StopRepaints() {
    if (g_repaintTimer) KillTimer(nullptr, g_repaintTimer);
    g_repaintTimer = 0;
    g_repaint.clear();
}
}  // namespace

PLUGIN_EXPORT XSI::CStatus XSILoadPlugin(XSI::PluginRegistrar& reg) {
    reg.PutAuthor(L"XsiVulkanViewport");
    reg.PutName(L"XsiVulkanViewport");
    reg.PutVersion(1, 2);   // (Softimage keeps only major.minor; kBuildLabel below names the release and goes into the report and the package name)
    InteropSetPictureLoader([](const std::wstring& path, std::vector<uint8_t>& rgba, int& w, int& h) {      // the picture files of FX Tree image clips
        const bool ok = ImageFileRead(path, rgba, w, h);
        Log(std::string(ok ? "FX Tree image clip read: " : "FX Tree image clip NOT read (only JPEG, PNG and BMP files are): ") + XSI::CString(path.c_str()).GetAsciiString());
        return ok;
    });
    reg.RegisterDisplayCallback(L"XsiVkAudit");
    reg.RegisterDisplayPass(L"XsiVulkan");
    reg.RegisterCommand(L"XsiVkSceneTiming", L"XsiVkSceneTiming");
    reg.RegisterCommand(L"XsiVkLiveTiming", L"XsiVkLiveTiming");
    reg.RegisterEvent(L"XsiVkValue", XSI::siOnValueChange);
    reg.RegisterEvent(L"XsiVkTime", XSI::siOnTimeChange);
    reg.RegisterEvent(L"XsiVkCommand", XSI::siOnEndCommand);   // for Isolate Selection
    reg.RegisterEvent(L"XsiVkAdded", XSI::siOnObjectAdded);
    reg.RegisterEvent(L"XsiVkRemoved", XSI::siOnObjectRemoved);
    reg.RegisterEvent(L"XsiVkNested", XSI::siOnNestedObjectsChange);   // something gained or lost a child (also by undo)
    reg.RegisterEvent(L"XsiVkSceneOpened", XSI::siOnEndSceneOpen);
    reg.RegisterEvent(L"XsiVkNewScene", XSI::siOnEndNewScene);
    reg.RegisterCommand(L"XsiVkRefresh", L"XsiVkRefresh");
    reg.RegisterCommand(L"XsiVkFxTree", L"XsiVkFxTree");
    reg.RegisterCommand(L"XsiVkSetView", L"XsiVkSetView");
    reg.RegisterCommand(L"XsiVkImportMegascans", L"XsiVkImportMegascans");
    reg.RegisterCommand(L"XsiVkMegascansLink", L"XsiVkMegascansLink");
    reg.RegisterMenu(XSI::siMenuMainFileImportID, L"XsiVkMegascansMenu", true, false);
    reg.RegisterTimerEvent(L"XsiVkBridge", 500, 0);   // builds what Quixel Bridge has sent
    reg.RegisterTimerEvent(L"XsiVkFxTimer", 300, 0);   // FX Tree edits (curves) raise no event
    reg.RegisterTimerEvent(L"XsiVkIdle", 5000, 0);    // frees the renderer's copies when no view has drawn for a while
    CheckRenderStall();   // before anything can add a material
    if (XSI::Application().IsInteractive()) MegascansStartLink();
    reg.RegisterMenu(XSI::siMenuVMDisplayID, L"XsiVkViewMenu", true, false);   // in a viewport's display mode menu
    reg.RegisterCommand(L"XsiVkTrace", L"XsiVkTrace");
    reg.RegisterCommand(L"XsiVkInstances", L"XsiVkInstances");
    reg.RegisterCommand(L"XsiVkStale", L"XsiVkStale");
    reg.RegisterCommand(L"XsiVkStats", L"XsiVkStats");
    reg.RegisterCommand(L"XsiVkFlipNormals", L"XsiVkFlipNormals");
    reg.RegisterShader(L"XsiVkPBR", 1, 0);                  // defined in xsi_definitions.cpp
    reg.RegisterProperty(L"XsiVkEnvironment");
    reg.RegisterCommand(L"XsiVkSyncBackground", L"XsiVkSyncBackground");
    reg.RegisterCommand(L"XsiVkEnvironmentSettings", L"XsiVkEnvironmentSettings");
    reg.RegisterProperty(L"XsiVkPostEffects");
    reg.RegisterCommand(L"XsiVkPostSettings", L"XsiVkPostSettings");
    reg.RegisterProperty(L"XsiVkEffects");
    reg.RegisterCommand(L"XsiVkEffectsSettings", L"XsiVkEffectsSettings");
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XSIUnloadPlugin(const XSI::PluginRegistrar&) {
    StopRepaints();   // the timer must not outlive the add-on
    MegascansStopLink();
    RenderStallRemove();
    MirrorReset();
    InteropShutdown();
    return XSI::CStatus::OK;
}

// ---- the whole view ----
// XSI gives a custom display mode only the camera's picture rectangle (its picture ratio inside the view), while its own
// modes draw the whole view. For the pass, and the wireframe drawn after it, the viewport is widened to the whole view and
// the projection with it, so that the rectangle's picture stays exactly where it was.
namespace {
class WholeView {
public:
    // `projection` is XSI's for the rectangle; it is changed to the one for the whole view.
    WholeView(const XSI::CGraphicSequencer& seq, const Rect& picture, float projection[16]) : picture_(picture), whole_(picture) {
        auto holds = [&](const Rect& r) {
            return r.x <= picture.x && r.y <= picture.y && r.x + r.w >= picture.x + picture.w && r.y + r.h >= picture.y + picture.h && (r.w > picture.w + 1 || r.h > picture.h + 1);
        };
        const auto begun = g_wholeViews.find(wglGetCurrentDC());
        UINT x = 0, y = 0, w = 0, h = 0;
        const bool told = seq.GetViewportSize(x, y, w, h) == XSI::CStatus::OK;
        const Rect asked{GLint(x), GLint(y), GLint(w), GLint(h)};
        // XSI reports the rectangle itself in both places above; the view's window shows the whole size. The rectangle sits
        // in the middle of its view, which tells whether the window is that view's own.
        Rect window{}, scissor{};
        RECT client{};
        const HWND shown = WindowFromDC(wglGetCurrentDC());
        if (shown && GetClientRect(shown, &client)) window = Rect{0, 0, GLint(client.right), GLint(client.bottom)};
        glGetIntegerv(GL_SCISSOR_BOX, &scissor.x);
        const bool centred = std::abs(2 * picture.x + picture.w - window.w) <= 3 && std::abs(2 * picture.y + picture.h - window.h) <= 3;
        if (begun != g_wholeViews.end() && holds(begun->second)) whole_ = begun->second;
        else if (told && holds(asked)) whole_ = asked;
        else if (holds(window) && centred) whole_ = window;
        else if (holds(scissor) && std::abs(2 * (picture.x - scissor.x) + picture.w - scissor.w) <= 3 && std::abs(2 * (picture.y - scissor.y) + picture.h - scissor.h) <= 3) whole_ = scissor;
        if (g_viewReports < 12 && (std::memcmp(&picture, &last_, sizeof picture) != 0)) {
            ++g_viewReports;
            last_ = picture;
            char line[320];
            snprintf(line, sizeof line, "view: picture %d %d %d %d, window %d %d, scissor %d %d %d %d (%d), drawing %d %d %d %d\n", picture.x, picture.y, picture.w, picture.h, window.w, window.h,
                     scissor.x, scissor.y, scissor.w, scissor.h, int(glIsEnabled(GL_SCISSOR_TEST)), whole_.x, whole_.y, whole_.w, whole_.h);
            Report(line, true);
        }
        if (!wider()) return;
        // XSI's state is saved here and put back by hand: its matrix stacks can be full (the projection one holds only a
        // few), and a push that overflows leaves an error behind that stops the renderer.
        std::memcpy(projection_, projection, sizeof projection_);
        glGetIntegerv(GL_SCISSOR_BOX, &scissor_.x);
        scissored_ = glIsEnabled(GL_SCISSOR_TEST);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask_);
        glGetIntegerv(GL_MATRIX_MODE, &matrixMode_);
        const float sx = float(picture.w) / whole_.w, sy = float(picture.h) / whole_.h;
        const float ox = (picture.x - whole_.x + picture.w * 0.5f - whole_.w * 0.5f) * 2.0f / whole_.w;
        const float oy = (picture.y - whole_.y + picture.h * 0.5f - whole_.h * 0.5f) * 2.0f / whole_.h;
        for (int c = 0; c < 4; ++c) {
            projection[c * 4 + 0] = sx * projection[c * 4 + 0] + ox * projection[c * 4 + 3];
            projection[c * 4 + 1] = sy * projection[c * 4 + 1] + oy * projection[c * 4 + 3];
        }
        glMatrixMode(GL_PROJECTION);
        glLoadMatrixf(projection);
        glMatrixMode(GLenum(matrixMode_));   // XSI multiplies each object's matrix onto whatever is current when it draws the wireframe
        // nothing has been drawn beside the rectangle yet: its depth there may be left over
        glEnable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        const Rect beside[4] = {{whole_.x, whole_.y, picture.x - whole_.x, whole_.h}, {picture.x + picture.w, whole_.y, whole_.x + whole_.w - picture.x - picture.w, whole_.h},
                                {picture.x, whole_.y, picture.w, picture.y - whole_.y}, {picture.x, picture.y + picture.h, picture.w, whole_.y + whole_.h - picture.y - picture.h}};
        for (const Rect& r : beside)
            if (r.w > 0 && r.h > 0) { glScissor(r.x, r.y, r.w, r.h); glClear(GL_DEPTH_BUFFER_BIT); }
        glDisable(GL_SCISSOR_TEST);
        glViewport(whole_.x, whole_.y, whole_.w, whole_.h);
        changed_ = true;
    }
    ~WholeView() {
        if (!changed_) return;
        glMatrixMode(GL_PROJECTION);
        glLoadMatrixf(projection_);
        glMatrixMode(GLenum(matrixMode_));
        glViewport(picture_.x, picture_.y, picture_.w, picture_.h);
        glScissor(scissor_.x, scissor_.y, scissor_.w, scissor_.h);
        if (scissored_) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        glDepthMask(depthMask_);
    }
    int width() const { return whole_.w; }
    int height() const { return whole_.h; }

private:
    bool wider() const { return whole_.w != picture_.w || whole_.h != picture_.h; }
    Rect picture_, whole_;
    bool changed_ = false;
    float projection_[16] = {};
    Rect scissor_;
    GLboolean scissored_ = GL_FALSE, depthMask_ = GL_TRUE;
    GLint matrixMode_ = GL_MODELVIEW;
    static Rect last_;
};
Rect WholeView::last_{};
}  // namespace

// ---- spike 2: what does the viewport's context offer? ----
PLUGIN_EXPORT void XsiVkAudit_Init(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();
    seq.RegisterDisplayCallback(L"XsiVkAudit", 0, XSI::siPostBeginFrame, XSI::siAll, L"");
}

PLUGIN_EXPORT void XsiVkAudit_Execute(XSI::CRef, LPVOID*) {
    if (!wglGetCurrentContext()) return;
    {   // at the start of a frame the viewport is the whole view
        Rect whole;
        glGetIntegerv(GL_VIEWPORT, &whole.x);
        g_wholeViews[wglGetCurrentDC()] = whole;
    }
    if (g_audited) return;
    g_audited = true;
    Report("--- OpenGL audit of the Softimage viewport ---\n" + GlAudit(), true);   // appended: each XSI session has its own temp folder, and a view mode line may be there already
    Log("full report: " + ReportPath());
}

PLUGIN_EXPORT void XsiVkAudit_Term(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVkAudit_InitInstance(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVkAudit_TermInstance(XSI::CRef, LPVOID*) {}

// ---- spikes 3 and 4: custom view mode ----
PLUGIN_EXPORT void XsiVulkan_Init(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();
    // the view mode must carry the pass's own name: the menu lists the pass and switches to the mode of that name
    const XSI::CStatus st = seq.RegisterDisplayCallback(L"XsiVulkan", 0, XSI::siPass, XSI::siCustom, L"XsiVulkan");
    Report(std::string("view mode XsiVulkan registration: ") + (st == XSI::CStatus::OK ? "OK" : "FAILED") + "\n", true);
}

PLUGIN_EXPORT void XsiVulkan_Execute(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();

    const char* work = "failed";
    const double start = NowMs();
    g_lastDraw = start;
    double synced = start, rendered = start;
    std::unique_ptr<WholeView> whole;   // stays until XSI's overlay is drawn too
    if (g_restartDevice && wglGetCurrentContext()) { g_restartDevice = false; InteropShutdown(); }
    if (!g_failed && wglGetCurrentContext()) {
        GLint vp[4] = {};
        GLfloat mv[16], pr[16];
        glGetIntegerv(GL_VIEWPORT, vp);
        glGetFloatv(GL_MODELVIEW_MATRIX, mv);
        glGetFloatv(GL_PROJECTION_MATRIX, pr);
        whole = std::make_unique<WholeView>(seq, Rect{vp[0], vp[1], vp[2], vp[3]}, pr);
        ViewFrame f{};
        std::memcpy(f.view, mv, sizeof mv);
        std::memcpy(f.projection, pr, sizeof pr);
        f.width = whole->width(); f.height = whole->height();
        f.invertNormalY = g_invertNormalY ? 1 : 0;

        // no clear here: whatever XSI has drawn into the frame before this pass (grid, background) stays
        std::vector<DrawItem> items;
        std::string err;
        // each view has its own camera: compare with what this one showed last
        static std::map<HDC, std::array<float, 32>> cameras;
        std::array<float, 32> camera;
        std::memcpy(camera.data(), mv, sizeof mv);
        std::memcpy(camera.data() + 16, pr, sizeof pr);
        const auto shown = cameras.find(wglGetCurrentDC());
        const bool navigating = shown != cameras.end() && shown->second != camera;
        cameras[wglGetCurrentDC()] = camera;
        // what the view has isolated; asked while XSI's matrices are those it will draw with
        const bool moved = navigating || shown == cameras.end();
        if (MirrorCamera(mv, pr, whole->height(), reinterpret_cast<uintptr_t>(wglGetCurrentDC()), navigating))
            AskRepaint(WindowFromDC(wglGetCurrentDC()), 250);
        bool ok = MirrorSync(items, err, &work, navigating, [&](const IsolationCandidates& candidates) { return IsolationHidden(seq, candidates, moved); });
        synced = NowMs();
        if (ok) { MirrorLights(f); MirrorEffects(f); ok = MirrorEnvironment(f, err) && MirrorMatchCycles(f, err); }
        // while the camera moves (and a moment after, while a button is still held) the frame is lighter; a redraw is
        // asked for, so that once the camera stops the whole picture comes back by itself
        static std::map<HDC, double> lastMoved;
        if (navigating) lastMoved[wglGetCurrentDC()] = start;
        const auto moving = lastMoved.find(wglGetCurrentDC());
        const bool held = ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000) != 0;
        bool lighter = false;
        if (ok && moving != lastMoved.end() && (navigating || (held && start - moving->second < 500.0))) {
            bool noRays = true;
            const int percent = MirrorMovingQuality(noRays);
            if (percent > 0 && (percent < 100 || noRays)) { InteropLowerForMotion(f, percent, noRays); lighter = true; }
        }
        f.viewKey = reinterpret_cast<uintptr_t>(wglGetCurrentDC()) * 1099511628211ull ^ (uint64_t(uint32_t(vp[0])) << 32 | uint32_t(vp[1]));
        static bool traceSet = false;
        if (!traceSet) { traceSet = true; InteropSetTrace([](const std::string& line) { Report(line + "\n", true); }); }   // (the risky first steps write themselves to the report before they run)
        static bool syncReported = false;
        if (ok && !syncReported) { syncReported = true; Report(std::string("--- first frame about to start ---\nbuild          ") + kBuildLabel + "\nsync           " + InteropSyncMode() + "\n", true); }   // (written before the first frame: it survives a crash)
        ok = ok && InteropRender(f, items, err);
        static bool syncConfirmed = false;   // the line above may be provisional (no Vulkan device yet): this one is what the device decided
        if (ok && !syncConfirmed) { syncConfirmed = true; Report("sync (device)  " + InteropSyncMode() + "\n", true); }
        if (ok && lighter) AskRepaint(WindowFromDC(wglGetCurrentDC()), 300);
        // the first further frame waits a moment, so that a view in motion is left alone
        else if (ok && InteropWantsMore()) AskRepaint(WindowFromDC(wglGetCurrentDC()), InteropRefined() <= 1 ? 150 : 10);
        // a volume's density comes from nodes whose sliders Softimage reports only when they are let go: while a button is held the view is read again
        else if (ok && MirrorShowsVolumes() && ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000)) AskRepaint(WindowFromDC(wglGetCurrentDC()), 100);
        rendered = NowMs();
        if (!ok) {
            // a lost device (the GPU faulted or was reset) cannot be used again: everything is made anew, at most three times a minute
            static std::vector<double> restarts;
            restarts.erase(std::remove_if(restarts.begin(), restarts.end(), [&](double at) { return start - at > 60000.0; }), restarts.end());
            const bool lost = err.find("(-4)") != std::string::npos;
            Report("renderer FAILED: " + err + "\n" + (lost ? InteropFaultReport() + "\n" : std::string()), true);
            if (lost && restarts.size() < 3) {
                restarts.push_back(start);
                Log("the Vulkan device was lost (GPU fault): starting it again");
                InteropShutdown();
                MirrorReset();
                g_reported = false;
                AskRepaint(WindowFromDC(wglGetCurrentDC()), 200);
            } else g_failed = true;
        }
        else if (!g_reported) {
            g_reported = true;
            std::ostringstream o;
            o << "--- custom view mode ---\nVulkan device  " << InteropDeviceName() << "\nviewport       " << vp[0] << " " << vp[1] << " " << vp[2] << " " << vp[3] << "\n";
            if (!InteropPinnedNote().empty()) o << InteropPinnedNote() << "\n";
            o << "ray tracing    " << (InteropHasRayTracing() ? "available" : "not available: bounce light and traced reflections are off") << "\n";
            Report(o.str(), true);
        }
    }
    LiveTimingFrame();
    // XSI's own drawing on top, hidden where a mesh is in front: selection highlight, nulls, curves, bones, cameras
    if (g_failed) seq.RenderSceneUsingMode(XSI::siWireframe, XSI::siRenderDefault);
    else {
        const XSI::CRefArray overlay = MirrorOverlayObjects();
        if (overlay.GetCount() > 0) seq.RenderListUsingMode(overlay, XSI::siWireframe);
    }
    CountRedraw(work, start, synced - start, rendered - synced, NowMs() - rendered);
}

PLUGIN_EXPORT void XsiVulkan_Term(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVulkan_InitInstance(XSI::CRef, LPVOID*) {}
PLUGIN_EXPORT void XsiVulkan_TermInstance(XSI::CRef, LPVOID*) {}

// ---- spike 5: reading the scene ----
PLUGIN_EXPORT XSI::CStatus XsiVkSceneTiming_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkSceneTiming_Execute(XSI::CRef&) { SceneTiming(); return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkInstances_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Command command = context.GetSource();
    command.EnableReturnValue(true);
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkInstances_Execute(XSI::CRef& ref) {
    XSI::Context context(ref);
    context.PutAttribute(L"ReturnValue", XSI::CValue(XSI::CString(MirrorInstanceReport().c_str())));
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkStale_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Command command = context.GetSource();
    command.EnableReturnValue(true);
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkStale_Execute(XSI::CRef& ref) {
    XSI::Context context(ref);
    context.PutAttribute(L"ReturnValue", XSI::CValue(XSI::CString(MirrorStaleReport().c_str())));
    return XSI::CStatus::OK;
}
// What an FX Tree comes to as a graph and a plan (Tree, Output): for trying a tree without the viewport.
PLUGIN_EXPORT XSI::CStatus XsiVkFxTree_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Command command = context.GetSource();
    command.EnableReturnValue(true);
    command.GetArguments().Add(L"Tree", L"FxTree");
    command.GetArguments().Add(L"Output", L"");
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkFxTree_Execute(XSI::CRef& ref) {
    XSI::Context context(ref);
    const XSI::CValueArray arguments = context.GetAttribute(L"Arguments");
    const std::wstring tree = arguments.GetCount() > 0 ? XSI::CString(arguments[0]).GetWideString() : L"FxTree";
    const std::wstring output = arguments.GetCount() > 1 ? XSI::CString(arguments[1]).GetWideString() : L"";
    const std::string text = FxTreeDescribe(tree, output);
    context.PutAttribute(L"ReturnValue", XSI::CValue(XSI::CString(text.c_str())));
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Execute(XSI::CRef&) { LiveTimingToggle(); return XSI::CStatus::OK; }

// Command and event callbacks take CRef& (the host's own object). Declared by value, x64 makes the callee destroy it
// and XSI crashes afterwards. Display callbacks above really do take CRef by value, as in the SDK sample.
// Events mark the mirrored scene as changed (and are counted for the timing report); False lets the event carry on.
PLUGIN_EXPORT XSI::CStatus XsiVkValue_OnEvent(XSI::CRef& ctx) {
    CountEvent("value", ctx);
    if (!OnlyViewChange(ctx)) {
        XSI::Context context(ctx);
        const XSI::CRef object = context.GetAttribute(L"Object");
        const bool valid = object.IsValid();
        if (valid) FxTreeNoteChange(object.GetAsText().GetAsciiString());
        MirrorValueChanged(valid ? object.GetAsText().GetAsciiString() : "", valid && object.IsA(XSI::siShaderParameterID));
    }
    return XSI::CStatus::False;
}
PLUGIN_EXPORT XSI::CStatus XsiVkTime_OnEvent(XSI::CRef& ctx) { CountEvent("time", ctx); FxTreeTimeChanged(); MirrorSceneChanged(kTimeChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkAdded_OnEvent(XSI::CRef& ctx) { CountEvent("added", ctx); FxTreeDirty(); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkRemoved_OnEvent(XSI::CRef& ctx) { CountEvent("removed", ctx); FxTreeDirty(); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkNested_OnEvent(XSI::CRef& ctx) { CountEvent("nested", ctx); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkSceneOpened_OnEvent(XSI::CRef&) { FxTreeReset(); MirrorReset(); IsolationReset(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkNewScene_OnEvent(XSI::CRef&) { FxTreeReset(); MirrorReset(); IsolationReset(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkCommand_OnEvent(XSI::CRef& ref) {
    XSI::Context context(ref);
    const XSI::Command command(context.GetAttribute(L"Command"));
    // IsolateSelected, IsolateAll, IsolateToggleSelected, IsolateAddSelected, IsolateRemoveSelected
    if (command.IsValid() && std::wcsncmp(command.GetScriptingName().GetWideString(), L"Isolate", 7) == 0) IsolationChanged();
    if (command.IsValid() && std::wcsstr(command.GetScriptingName().GetWideString(), L"FxOp")) {      // an FX Tree was edited
        FxTreeDirty();
        MirrorSceneChanged(kTimeChanged);
    }
    return XSI::CStatus::False;
}

PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Execute(XSI::CRef&) { if (g_failed) g_restartDevice = true; g_failed = false; MirrorReset(); return XSI::CStatus::OK; }

// For a hotkey: puts the view under the mouse in the XsiVulkan mode. The script sets what Softimage's own SetDisplayMode
// procedure sets (that one cannot be called from a plug-in): the mode's name on the view's camera, and its display
// levels (10 = a realtime shader pass).
const wchar_t* const kSetViewScript = LR"vbs(
Set vkViews = Application.Desktop.ActiveLayout.Views("vm")
vkLetter = vkViews.GetAttributeValue("viewportundermouse")
If vkLetter = "" Then vkLetter = vkViews.GetAttributeValue("focusedviewport")
vkCamera = vkViews.GetAttributeValue("activecamera:" & vkLetter)
If Application.Dictionary.GetObject(vkCamera & ".camdisp", False) Is Nothing Then vkCamera = "Views.View" & vkLetter & "." & vkCamera & "Camera"
vkDisplay = vkCamera & ".camdisp."
Application.SetValue vkDisplay & "viewportmodename", "XsiVulkan"
Application.SetValue vkDisplay & "wrfrmdpthcueenab", 0
vkFast = Application.GetValue(vkDisplay & "fastmanip")
For Each vkItem In Array("statunselnear", "statunselfar", "statsel")
    Application.SetValue vkDisplay & vkItem, 10
Next
For Each vkItem In Array("intunselnear", "intunselfar", "playbackunselnear", "playbackunselfar", "playbacksel", "intsel")
    If vkFast Then Application.SetValue vkDisplay & vkItem, 0 Else Application.SetValue vkDisplay & vkItem, 10
Next
For Each vkItem In Array("statunselnear_res", "statunselfar_res", "statsel_res", "intsel_res")
    Application.SetValue vkDisplay & vkItem, 0
Next
For Each vkItem In Array("intunselnear_res", "intunselfar_res", "playbackunselnear_res", "playbackunselfar_res", "playbacksel_res")
    If vkFast Then Application.SetValue vkDisplay & vkItem, 1 Else Application.SetValue vkDisplay & vkItem, 0
Next
)vbs";

PLUGIN_EXPORT XSI::CStatus XsiVkSetView_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Command command = context.GetSource();
    command.PutDescription(L"Put the view under the mouse in the XsiVulkan display mode");
    command.PutTooltip(L"Vulkan viewport");
    command.SetFlag(XSI::siSupportsKeyAssignment, true);
    command.SetFlag(XSI::siCannotBeUsedInBatch, true);
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkSetView_Execute(XSI::CRef&) {
    const XSI::CStatus st = XSI::Application().ExecuteScriptCode(kSetViewScript, L"VBScript");
    if (st != XSI::CStatus::OK) Log("XsiVkSetView: the view mode could not be set");
    return st;
}

// The add-on's settings and commands, where a view's display mode is chosen.
PLUGIN_EXPORT XSI::CStatus XsiVkViewMenu_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Menu menu = context.GetSource();
    menu.PutName(L"Vulkan View Options");
    XSI::MenuItem item;
    menu.AddCommandItem(L"Effects (shadows, reflections, refraction)...", L"XsiVkEffectsSettings", item);
    menu.AddCommandItem(L"Environment (HDR lighting, background)...", L"XsiVkEnvironmentSettings", item);
    menu.AddCommandItem(L"Post effects (glow, depth of field, color)...", L"XsiVkPostSettings", item);
    menu.AddSeparatorItem();
    menu.AddCommandItem(L"Flip normal map green", L"XsiVkFlipNormals", item);
    menu.AddCommandItem(L"Re-read the scene", L"XsiVkRefresh", item);
    return XSI::CStatus::OK;
}

// ---- Megascans (Quixel Bridge) ----
PLUGIN_EXPORT XSI::CStatus XsiVkIdle_OnEvent(XSI::CRef&) {
    // Switched off: a view that is open but has nothing new to draw does not draw either, so this freed the scene under an idle
    // view, and the next redraw read everything again (seconds on a big scene). Kept for when views can be told apart by mode.
    if (kIdleReleaseOn && g_lastDraw > 0 && !MirrorReleased() && NowMs() - g_lastDraw > kIdleReleaseMs) {
        MirrorRelease();
        Log("no XsiVulkan view has drawn for 30 s: the renderer's copy of the scene was freed");
    }
    return XSI::CStatus::False;
}

PLUGIN_EXPORT XSI::CStatus XsiVkFxTimer_OnEvent(XSI::CRef&) {
    if (FxTreeTick()) MirrorSceneChanged(kTimeChanged);
    return XSI::CStatus::False;
}

PLUGIN_EXPORT XSI::CStatus XsiVkBridge_OnEvent(XSI::CRef&) {
    CheckRenderStall();
    MegascansTick();
    CheckRenderStall();   // reports a freeze the import ran into
    return XSI::CStatus::False;
}

PLUGIN_EXPORT XSI::CStatus XsiVkImportMegascans_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Command command = context.GetSource();
    command.PutDescription(L"Import a Megascans asset description (.json)");
    command.GetArguments().Add(L"File", L"");
    return XSI::CStatus::OK;
}
PLUGIN_EXPORT XSI::CStatus XsiVkImportMegascans_Execute(XSI::CRef& ref) {
    XSI::Context context(ref);
    const XSI::CValueArray arguments = context.GetAttribute(L"Arguments");
    std::wstring file = arguments.GetCount() > 0 ? XSI::CString(arguments[0]).GetWideString() : L"";
    if (file.empty() && XSI::Application().IsInteractive()) file = MegascansAskForFile();
    if (file.empty()) return XSI::CStatus::OK;
    return MegascansImportFile(file) ? XSI::CStatus::OK : XSI::CStatus::Fail;
}

PLUGIN_EXPORT XSI::CStatus XsiVkMegascansLink_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkMegascansLink_Execute(XSI::CRef&) {
    if (MegascansLinked()) { MegascansStopLink(); Log("Megascans link off"); }
    else MegascansStartLink();
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XsiVkMegascansMenu_Init(XSI::CRef& ref) {
    XSI::Context context(ref);
    XSI::Menu menu = context.GetSource();
    menu.PutName(L"Megascans (Quixel Bridge)");
    XSI::MenuItem item;
    menu.AddCommandItem(L"Import asset file (.json)...", L"XsiVkImportMegascans", item);
    menu.AddCommandItem(L"Bridge link on / off", L"XsiVkMegascansLink", item);
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Execute(XSI::CRef&) { MirrorTraceToggle(); return XSI::CStatus::OK; }

PLUGIN_EXPORT XSI::CStatus XsiVkStats_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkStats_Execute(XSI::CRef&) {
    if (!g_stats.on) {
        g_stats = Stats{}; g_stats.on = true;
        InteropSetGpuTiming(true);   // the GPU time of each pass, from timestamps, over the same frames
        MirrorPhasesOn(true);
        Report("redraw statistics ON: use the XsiVulkan view, then run XsiVkStats again\n", true);
    }
    else {
        g_stats.on = false;
        const std::string gpu = InteropGpuTimes();
        InteropSetGpuTiming(false);
        const std::string phases = MirrorPhaseText();
        MirrorPhasesOn(false);
        Report(StatsText() + phases + gpu, true);
    }
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XsiVkFlipNormals_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkFlipNormals_Execute(XSI::CRef&) {
    g_invertNormalY = !g_invertNormalY;
    Report(std::string("normal map green channel ") + (g_invertNormalY ? "inverted" : "as stored") + " (move the view to see it)\n", true);
    return XSI::CStatus::OK;
}
