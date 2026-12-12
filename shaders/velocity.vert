#version 450
// Motion blur, velocity pass: a mesh drawn where it is now, with how far each point moves on the screen over the next part of the shutter.
// push: the clip space position now (projection * view * model), and the same point a little later (the view and the model at that time).
layout(push_constant) uniform Push { mat4 now; mat4 later; } pc;
layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec3 inLater;   // the same point a little later, in the mesh's own space (a deforming mesh; else the point itself)
layout(location = 0) out vec4 vNow;
layout(location = 1) out vec4 vLater;
#ifdef PLACED
#include "place.glsl"   // velocity_placed.vert: an instanced item, as in mesh.vert, each instance a little later at its later place
#endif
void main() {
#ifdef PLACED
    const Place place = places[gl_InstanceIndex];
    const vec3 position = placed(place.rows, inPosition), later = placed(place.later, inLater);
#else
    const vec3 position = inPosition, later = inLater;
#endif
    vec4 c = pc.now * vec4(position, 1.0);
    c.z = (c.z + c.w) * 0.5;   // as in mesh.vert
    gl_Position = c;
    vNow = c;
    vLater = pc.later * vec4(later, 1.0);
}
