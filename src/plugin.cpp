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
#include <xsi_menu.h>
#include <xsi_menuitem.h>
#include <xsi_pluginregistrar.h>
#include <xsi_status.h>
#include "gl_api.h"
#include "interop.h"
#include "scene_mirror.h"
#include "scene_timing.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#define PLUGIN_EXPORT extern "C" __declspec(dllexport)

void Report(const std::string& text, bool append);   // defined below; shared with scene_timing.cpp

namespace {

bool g_audited = false, g_failed = false, g_reported = false;
bool g_invertNormalY = false;   // XsiVkFlipNormals

// XsiVkStats: where the time of each redraw goes, and how often redraws really happen.
struct Bucket { int redraws = 0; double sync = 0, render = 0, overlay = 0; };
struct Stats { bool on = false; double first = 0, last = 0; int redraws = 0; std::map<std::string, Bucket> work; } g_stats;

double NowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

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

}  // namespace

void Report(const std::string& text, bool append) {
    FILE* f = nullptr;
    if (fopen_s(&f, ReportPath().c_str(), append ? "a" : "w") == 0 && f) { fputs(text.c_str(), f); fclose(f); }
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) if (line.size() < 400) Log(line);   // the long extension list stays in the file
}

PLUGIN_EXPORT XSI::CStatus XSILoadPlugin(XSI::PluginRegistrar& reg) {
    reg.PutAuthor(L"XsiVulkanViewport");
    reg.PutName(L"XsiVulkanViewport");
    reg.PutVersion(0, 1);
    reg.RegisterDisplayCallback(L"XsiVkAudit");
    reg.RegisterDisplayPass(L"XsiVulkan");
    reg.RegisterCommand(L"XsiVkSceneTiming", L"XsiVkSceneTiming");
    reg.RegisterCommand(L"XsiVkLiveTiming", L"XsiVkLiveTiming");
    reg.RegisterEvent(L"XsiVkValue", XSI::siOnValueChange);
    reg.RegisterEvent(L"XsiVkTime", XSI::siOnTimeChange);
    reg.RegisterEvent(L"XsiVkAdded", XSI::siOnObjectAdded);
    reg.RegisterEvent(L"XsiVkRemoved", XSI::siOnObjectRemoved);
    reg.RegisterEvent(L"XsiVkNested", XSI::siOnNestedObjectsChange);   // something gained or lost a child (also by undo)
    reg.RegisterEvent(L"XsiVkSceneOpened", XSI::siOnEndSceneOpen);
    reg.RegisterEvent(L"XsiVkNewScene", XSI::siOnEndNewScene);
    reg.RegisterCommand(L"XsiVkRefresh", L"XsiVkRefresh");
    reg.RegisterCommand(L"XsiVkSetView", L"XsiVkSetView");
    reg.RegisterMenu(XSI::siMenuVMDisplayID, L"XsiVkViewMenu", true, false);   // in a viewport's display mode menu
    reg.RegisterCommand(L"XsiVkTrace", L"XsiVkTrace");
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
    MirrorReset();
    InteropShutdown();
    return XSI::CStatus::OK;
}

// ---- spike 2: what does the viewport's context offer? ----
PLUGIN_EXPORT void XsiVkAudit_Init(XSI::CRef ref, LPVOID*) {
    XSI::GraphicSequencerContext ctx = ref;
    XSI::CGraphicSequencer seq = ctx.GetGraphicSequencer();
    seq.RegisterDisplayCallback(L"XsiVkAudit", 0, XSI::siPostBeginFrame, XSI::siAll, L"");
}

PLUGIN_EXPORT void XsiVkAudit_Execute(XSI::CRef, LPVOID*) {
    if (g_audited || !wglGetCurrentContext()) return;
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
    double synced = start, rendered = start;
    if (!g_failed && wglGetCurrentContext()) {
        GLint vp[4] = {};
        GLfloat mv[16], pr[16];
        glGetIntegerv(GL_VIEWPORT, vp);
        glGetFloatv(GL_MODELVIEW_MATRIX, mv);
        glGetFloatv(GL_PROJECTION_MATRIX, pr);
        ViewFrame f{};
        std::memcpy(f.view, mv, sizeof mv);
        std::memcpy(f.projection, pr, sizeof pr);
        f.width = vp[2]; f.height = vp[3];
        f.invertNormalY = g_invertNormalY ? 1 : 0;

        // no clear here: whatever XSI has drawn into the frame before this pass (grid, background) stays
        std::vector<DrawItem> items;
        std::string err;
        bool ok = MirrorSync(items, err, &work);
        synced = NowMs();
        if (ok) { MirrorLights(f); MirrorEffects(f); ok = MirrorEnvironment(f, err); }
        ok = ok && InteropRender(f, items, err);
        rendered = NowMs();
        if (!ok) { g_failed = true; Report("renderer FAILED: " + err + "\n", true); }
        else if (!g_reported) {
            g_reported = true;
            std::ostringstream o;
            o << "--- custom view mode ---\nVulkan device  " << InteropDeviceName() << "\nviewport       " << vp[0] << " " << vp[1] << " " << vp[2] << " " << vp[3] << "\n";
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
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkLiveTiming_Execute(XSI::CRef&) { LiveTimingToggle(); return XSI::CStatus::OK; }

// Command and event callbacks take CRef& (the host's own object). Declared by value, x64 makes the callee destroy it
// and XSI crashes afterwards. Display callbacks above really do take CRef by value, as in the SDK sample.
// Events mark the mirrored scene as changed (and are counted for the timing report); False lets the event carry on.
PLUGIN_EXPORT XSI::CStatus XsiVkValue_OnEvent(XSI::CRef& ctx) { CountEvent("value", ctx); if (!OnlyViewChange(ctx)) MirrorSceneChanged(kValueChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkTime_OnEvent(XSI::CRef& ctx) { CountEvent("time", ctx); MirrorSceneChanged(kTimeChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkAdded_OnEvent(XSI::CRef& ctx) { CountEvent("added", ctx); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkRemoved_OnEvent(XSI::CRef& ctx) { CountEvent("removed", ctx); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkNested_OnEvent(XSI::CRef& ctx) { CountEvent("nested", ctx); MirrorSceneChanged(kListChanged); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkSceneOpened_OnEvent(XSI::CRef&) { MirrorReset(); return XSI::CStatus::False; }
PLUGIN_EXPORT XSI::CStatus XsiVkNewScene_OnEvent(XSI::CRef&) { MirrorReset(); return XSI::CStatus::False; }

PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkRefresh_Execute(XSI::CRef&) { g_failed = false; MirrorReset(); return XSI::CStatus::OK; }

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

PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkTrace_Execute(XSI::CRef&) { MirrorTraceToggle(); return XSI::CStatus::OK; }

PLUGIN_EXPORT XSI::CStatus XsiVkStats_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkStats_Execute(XSI::CRef&) {
    if (!g_stats.on) { g_stats = Stats{}; g_stats.on = true; Report("redraw statistics ON: use the XsiVulkan view, then run XsiVkStats again\n", true); }
    else { g_stats.on = false; Report(StatsText(), true); }
    return XSI::CStatus::OK;
}

PLUGIN_EXPORT XSI::CStatus XsiVkFlipNormals_Init(XSI::CRef&) { return XSI::CStatus::OK; }
PLUGIN_EXPORT XSI::CStatus XsiVkFlipNormals_Execute(XSI::CRef&) {
    g_invertNormalY = !g_invertNormalY;
    Report(std::string("normal map green channel ") + (g_invertNormalY ? "inverted" : "as stored") + " (move the view to see it)\n", true);
    return XSI::CStatus::OK;
}
