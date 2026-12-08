#version 450
// Depth passes for alpha masked surfaces: a texel whose alpha (base picture times the factor) is under the cutoff leaves no depth.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;   // n0.w: cutoff, n1.w: alpha factor; n0.xyz, n1.x: tiling
layout(set = 0, binding = 0) uniform sampler2D alphaMap;   // the alpha picture (the descriptor set puts it in the first place here)
layout(location = 1) in vec2 vUV;
void main() {
    const vec4 t = texture(alphaMap, vUV * pc.n0.xy + vec2(pc.n0.z, pc.n1.x));   // the material's tiling
    if (pc.n1.w * (pc.n2.w > 0.5 ? (t.r + t.g + t.b) / 3.0 : t.a) < pc.n0.w) discard;   // n2.w: read the grey, not the alpha channel
}
