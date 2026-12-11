#version 450
// Writes the screen space movement (in units of the picture's width and height) from now to later.
layout(location = 0) in vec4 vNow;
layout(location = 1) in vec4 vLater;
layout(location = 0) out vec4 oVelocity;
void main() {
    vec2 v = vec2(0.0);
    if (vLater.w > 1e-4 && vNow.w > 1e-4) v = (vLater.xy / vLater.w - vNow.xy / vNow.w) * 0.5;
    oVelocity = vec4(v, 0.0, 1.0);
}
