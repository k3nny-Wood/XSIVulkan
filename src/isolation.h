#pragma once
#include <windows.h>
#include <xsi_graphicsequencer.h>
#include <xsi_ref.h>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

// A view's Isolate Selection. Softimage keeps what a view has isolated to itself: no object changes and the SDK has no
// question for it. But its drawing of the whole scene leaves out what is not isolated, while its drawing of a given
// object does not. Both are asked for in OpenGL's feedback mode, which returns the lines that would be drawn instead of
// drawing them: an object whose lines are missing from the scene's is not isolated. Softimage skips what the camera
// does not see, so such objects are settled when they come into view.

using IsolationCandidates = std::vector<std::pair<uint32_t, XSI::CRef>>;   // object id and the object

void IsolationChanged();   // an isolate command has run
void IsolationReset();     // another scene

// The ids among `candidates` (the objects that would be shown without isolation) that the current view leaves out.
// Call while the view's matrices are current; `moved` tells that its camera has changed since its last redraw.
std::set<uint32_t> IsolationHidden(const XSI::CGraphicSequencer& sequencer, const IsolationCandidates& candidates, bool moved);
