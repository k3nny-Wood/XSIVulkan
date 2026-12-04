#version 450
// The picture as it is shown, for an FX Tree that works on what Softimage's FX Tree works on (display values, not linear light):
// the tone map of the view (fx.p[0].z, as in fx_composite.frag) applied to the linear picture; colours that are shown as they are
// (the alpha above 1.5) stay linear and are encoded after the tree.
#include "fx.glsl"
#include "tonemap.glsl"
void main() {
    const vec2 uv = gl_FragCoord.xy / fx.p[0].xy;
    const vec4 c = textureLod(inputs[0], uv, 0.0);
    oColor = c.a > 1.5 ? c : vec4(toneMapped(c.rgb), c.a);
}
