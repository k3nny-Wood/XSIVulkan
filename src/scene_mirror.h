// Keeps the renderer's copy of the scene's polygon meshes current.
#pragma once
#include <xsi_ref.h>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>
#include "interop.h"
#include "isolation.h"

// What changed decides how much is re-read at the next redraw.
enum MirrorChange {
    kTimeChanged = 1,    // the frame: meshes whose points moved
    kValueChanged = 2,   // a parameter: every visible mesh
    kListChanged = 4,    // objects added or removed: the list of objects too
};
void MirrorSceneChanged(MirrorChange what);
// A volume is shown (the view is redrawn while a mouse button is held, as a slider elsewhere may be changing it).
bool MirrorShowsVolumes();
// A parameter changed: its full name says what has to be read again. `shaderParameter`: it belongs to a shader.
void MirrorValueChanged(const std::string& name, bool shaderParameter);
// Diagnostic: how many visible meshes differ from what Softimage has now (0 when the view is up to date).
std::string MirrorStaleReport();
void MirrorReset();          // another scene: forget every mesh
void MirrorRelease();        // no view draws any more: free the renderer's copies and stop following the scene
bool MirrorReleased();       // until the next redraw

// Called inside the view pass (GL context current). Fills the meshes to draw.
// `work` names what this redraw had to do: "rescan", "value", "time", "drag" or "idle".
// `navigating`: this view's camera has moved since its last redraw, so a held mouse button is moving the camera and
// not editing the scene.
// `leftOut` is asked, once the scene has been read, which of the objects that would show are not to (Isolate Selection).
using MirrorFilter = std::function<std::set<uint32_t>(const IsolationCandidates&)>;
bool MirrorSync(std::vector<DrawItem>& items, std::string& err, const char** work, bool navigating = false, const MirrorFilter& leftOut = {});

// The camera of the view about to be drawn (OpenGL matrices, the picture's height in pixels): true displacement splits
// meshes finely near it. `view` names the viewport; `navigating` as above. True when a redraw should be asked for
// shortly, to split anew once the camera is at rest.
bool MirrorCamera(const float viewMatrix[16], const float projection[16], int height, uintptr_t view, bool navigating);

// Diagnostic: every mesh the view would draw, one line each: "mesh" or "shown" (by an instance), who draws it, the mesh,
// and the 16 numbers of its place.
std::string MirrorInstanceReport();

// XsiVkStats: time the parts of reading the scene, and tell the averages
void MirrorPhasesOn(bool on);
std::string MirrorPhaseText();

// Diagnostic: while on, each redraw whose selection or mesh state differs from the one before is written to the report.
void MirrorTraceToggle();

// The scene's lights, read at every redraw so that they can be dragged.
void MirrorLights(ViewFrame& frame);

// The environment: a Cycles background (Sycles add-on) if the scene has one, else the file set in the scene root's
// XsiVkEnvironment property. Loaded when the picture changes.
bool MirrorEnvironment(ViewFrame& frame, std::string& err);

// The scene's Cycles background (Sycles add-on), if it has one: its image ("" for a plain colour), strength and turn
// about Y in degrees.
bool MirrorBackgroundValues(std::wstring& file, double& strength, double& rotation);

// Shadows, occlusion, reflections and bounce light, from the scene root's XsiVkEffects property (defaults without it).
void MirrorEffects(ViewFrame& frame);
// The effects settings for a moving view: 0 when the picture stays whole while the view moves, otherwise the share of
// the resolution (percent, 25..100); `noRays`: ray tracing and refinement are left out too.
int MirrorMovingQuality(bool& noRays);

// Match Cycles (XsiVkEffects, on unless switched off; only when the scene renders with Cycles): called last, sets the
// exposure and view transform of the render's colour management. MirrorLights and MirrorEnvironment follow it too.
bool MirrorMatchCycles(ViewFrame& frame, std::string& err);

// What XSI should still draw itself, as wireframe: selected objects and everything that is not a polygon mesh.
XSI::CRefArray MirrorOverlayObjects();
