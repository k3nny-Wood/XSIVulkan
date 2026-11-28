#version 450
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;
layout(location = 0) in vec3 vNormal;
layout(location = 0) out vec4 oColor;
layout(location = 1) out float oDepth;   // depth travels to OpenGL as an ordinary R32F colour image
void main() {
    // headlight, two sided: a placeholder until real lights and materials arrive
    const float len = length(vNormal);
    const float facing = len > 1e-12 ? abs(vNormal.z) / len : 1.0;
    oColor = vec4(pc.color.rgb * (0.25 + 0.75 * facing), 1.0);
    // pushed back a little (more on steep surfaces) so the host's wireframe lying on the surface stays on top
    oDepth = gl_FragCoord.z + 1.5 * fwidth(gl_FragCoord.z) + 1.2e-7;
}
