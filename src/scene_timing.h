// Spike 5: how fast can the add-on read evaluated geometry, and what tells it that the scene changed?
#pragma once
#include <xsi_ref.h>
#include <string>

void Report(const std::string& text, bool append);   // report file + script editor (plugin.cpp)
void CountEvent(const char* kind, const XSI::CRef& context);
void LiveTimingFrame();     // called by the view pass on every redraw; does nothing unless live timing is on
void LiveTimingToggle();
void SceneTiming();         // reads the meshes at each frame of the playback range
