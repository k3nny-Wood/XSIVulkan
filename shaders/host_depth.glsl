// The depth the host's overlays are drawn against, while temporal anti-aliasing shifts the picture by a part of a pixel: drawn
// again without the shift, as mesh.frag writes it (pushed back a little, more on steep surfaces, so that the host's wireframe lying
// on the surface stays on top). With MASKED, alpha masked surfaces are cut out as in depth_mask.frag.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;   // n0.w: cutoff, n1.w: alpha factor; n0.xyz, n1.x: tiling
#ifdef MASKED
layout(set = 0, binding = 0) uniform sampler2D alphaMap;
layout(location = 1) in vec2 vUV;
#endif
layout(location = 0) out float oDepth;
void main() {
    oDepth = gl_FragCoord.z + 1.5 * fwidth(gl_FragCoord.z) + 1.2e-7;
#ifdef MASKED
    const vec4 t = texture(alphaMap, vUV * pc.n0.xy + vec2(pc.n0.z, pc.n1.x));
    if (pc.n1.w * (pc.n2.w > 0.5 ? (t.r + t.g + t.b) / 3.0 : t.a) < pc.n0.w) discard;
#endif
}
