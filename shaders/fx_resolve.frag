#version 450
// The average back as the picture the effects read. A pixel that is partly light and partly colour shown as it is (an
// edge between the two) is tone mapped here and goes on as a shown colour. inputs: light, shown, ..., 5 the tone table.
#include "fx.glsl"
#include "tonemap.glsl"
void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec4 light = texelFetch(inputs[0], pixel, 0), shown = texelFetch(inputs[1], pixel, 0);
    if (shown.a < 0.002) oColor = vec4(light.rgb / max(light.a, 1e-6), light.a);
    else if (light.a < 0.002) oColor = vec4(shown.rgb / shown.a, shown.a + 2.0);
    else {
        const float cover = light.a + shown.a;
        const vec3 screen = (toneMapped(light.rgb / light.a) * light.a + toScreen(clamp(shown.rgb / shown.a, 0.0, 1.0)) * shown.a) / cover;
        oColor = vec4(toLinear(clamp(screen, 0.0, 1.0)), min(cover, 1.0) + 2.0);
    }
}
