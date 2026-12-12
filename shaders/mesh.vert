#version 450
// Scene meshes. mvp uses the host's OpenGL matrices (projection * view * model), so clip space arrives in GL convention.
// n0..n2 are the columns of the normal matrix (object normals -> view space); their w: the specular colour.
// color.a: 4 * Phong exponent + mode (0 constant, 1 lit, 2 and 3 with a normal map).
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColour;   // vertex colour (white where the mesh has none)
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUV;
layout(location = 2) flat out uint vItem;
layout(location = 3) out vec4 vColour;   // which drawn item this is (its extra material values)
invariant gl_Position;   // the depth passes and the shading pass must agree exactly
#ifdef PLACED
// mesh_placed.vert: an instanced item, each instance's place taking the mesh into the item's space first (the push constants hold
// what they hold for the item as a whole)
#include "place.glsl"
#endif
void main() {
#ifdef PLACED
    const Place place = places[gl_InstanceIndex];
    const vec3 position = placed(place.rows, inPosition);
    const mat3 a = transpose(mat3(place.rows[0].xyz, place.rows[1].xyz, place.rows[2].xyz));
    const vec3 normal = mat3(cross(a[1], a[2]), cross(a[2], a[0]), cross(a[0], a[1])) * inNormal;   // the cofactors, as NormalMatrix in interop.cpp
    vItem = place.item.x;
#else
    const vec3 position = inPosition, normal = inNormal;
    vItem = uint(gl_InstanceIndex);
#endif
    vec4 c = pc.mvp * vec4(position, 1.0);
    c.z = (c.z + c.w) * 0.5;   // GL depth [-w, w] -> Vulkan [0, w]; the stored value equals GL window depth
    gl_Position = c;           // no Y flip: Vulkan's row 0 is GL texture row 0 (bottom of the screen)
    vNormal = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * normal;
    vUV = inUV;
    vColour = inColour;
}
