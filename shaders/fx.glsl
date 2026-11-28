// What the post effect passes share (after ISX's): the scene block, their inputs and their values.
#include "scene.glsl"
layout(push_constant) uniform Values { vec4 p[6]; } fx;
layout(set = 0, binding = 0) uniform sampler2D inputs[6];
layout(location = 0) out vec4 oColor;
