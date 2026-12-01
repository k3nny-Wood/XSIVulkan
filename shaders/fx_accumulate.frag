#version 450
// Adds a frame of a still view to the average of those before it. inputs: the frame, the average so far (light, then
// colours shown as they are), both times their coverage. p0: -, -, this frame's share.
#include "fx.glsl"
layout(location = 1) out vec4 oShown;
void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec4 now = texelFetch(inputs[0], pixel, 0);
    const bool shown = now.a > 1.5;
    const float cover = shown ? now.a - 2.0 : now.a;
    vec4 value = vec4(max(now.rgb, vec3(0.0)) * cover, cover);
    if (any(isnan(value)) || any(isinf(value))) value = vec4(0.0);
    const float share = fx.p[0].z;
    oColor = shown ? vec4(0.0) : value;
    oShown = shown ? value : vec4(0.0);
    if (share < 1.0) {
        oColor = mix(texelFetch(inputs[1], pixel, 0), oColor, share);
        oShown = mix(texelFetch(inputs[2], pixel, 0), oShown, share);
    }
}
