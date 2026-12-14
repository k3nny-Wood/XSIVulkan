// Softimage's own shaders, run from its sibase.dll on values handed to them: the procedural textures and the colour and
// scalar nodes, exactly as the renderer computes them. A shader gets a state of zeros and its parameters in the order its
// definition has them, so only shaders that need nothing else of the renderer can be run (the noise is mental ray's, which
// Softimage itself exports). No Softimage SDK or Vulkan here.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

// A colour (red, green, blue, alpha; screen values) at a place of the surface's UVs.
using XsiGraph = std::function<void(float u, float v, float rgba[4])>;

// One parameter of a shader, in the definition's order: `words` 4 byte values (1 a number, 3 a vector, 4 a colour), whole
// numbers and switches as integers. `source`, where something is wired in, takes the place of `value`.
struct XsiParameter {
    std::string name;
    int words = 1;
    bool whole = false;
    float value[4] = {0, 0, 0, 0};
    XsiGraph source;
};

// Whether the shaders can be run here (inside Softimage).
bool XsiShadersAvailable();

// Calls a shader of sibase.dll. `out` is filled with NaN where the shader wrote nothing (up to 8 values). `normal` is the
// state's normal (null: none); `full` hands it a zeroed block wherever it may look for more of the renderer's state.
// False: there is no such shader, or it asked for something that is not there.
bool XsiCall(const char* function, const void* parameters, float out[8], const float* normal = nullptr, bool full = false);

// The node for a colour or scalar shader by its program name ("sib_color_2mix"), from its parameters in order. Empty: not
// one that can be run.
XsiGraph XsiNodeGraph(const std::string& program, std::vector<XsiParameter> parameters);
