#version 450
// Depth passes for alpha masked surfaces: a texel whose alpha (base picture times the factor) is under the cutoff leaves no depth.
// A cutoff under 0 is an alpha blended surface in a shadow map: it leaves depth in that share of the texels (an ordered pattern),
// so that the map's filtering gives a shadow as strong as the surface is solid.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;   // n0.w: cutoff, n1.w: alpha factor; n0.xyz, n1.x: tiling
layout(set = 0, binding = 0) uniform sampler2D alphaMap;   // the alpha picture (the descriptor set puts it in the first place here)
layout(location = 1) in vec2 vUV;
void main() {
    const vec4 t = texture(alphaMap, vUV * pc.n0.xy + vec2(pc.n0.z, pc.n1.x));   // the material's tiling
    const float alpha = pc.n1.w * (pc.n2.w > 0.5 ? (t.r + t.g + t.b) / 3.0 : t.a);   // n2.w: read the grey, not the alpha channel
    float cutoff = pc.n0.w;
    if (cutoff < 0.0) {
        const ivec2 p = ivec2(gl_FragCoord.xy) & 3;
        const int order[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
        cutoff = (float(order[p.y * 4 + p.x]) + 0.5) / 16.0;
    }
    if (alpha < cutoff) discard;
}
