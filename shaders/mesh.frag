#version 450
// color.a >= 0: XSI's Phong-style materials, 4 * exponent + mode (0 constant, 1 lit, 2 and 3 with a normal map).
// color.a < 0: PBR, -(1 + 1 normal map + 2 green turned over + 4 height map); n0.w roughness, n1.w metallic, n2.w depth.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0; vec4 n1; vec4 n2; vec4 color; } pc;
layout(set = 0, binding = 0) uniform sampler2D baseMap;        // white pixels stand in for missing maps
layout(set = 0, binding = 1) uniform sampler2D normalMap;
layout(set = 0, binding = 2) uniform sampler2D specularMap;
layout(set = 0, binding = 3) uniform sampler2D roughnessMap;
layout(set = 0, binding = 4) uniform sampler2D metallicMap;
layout(set = 0, binding = 5) uniform sampler2D aoMap;
layout(set = 0, binding = 6) uniform sampler2D heightMap;
layout(set = 0, binding = 7) uniform sampler2D emissiveMap;
layout(set = 0, binding = 8) uniform sampler2D alphaMap;       // where the alpha comes from (the albedo picture unless another is wired)
layout(set = 0, binding = 9) uniform sampler2D maskMap;         // where the upper layer shows (white)
layout(set = 0, binding = 10) uniform sampler2D baseMapB;
layout(set = 0, binding = 11) uniform sampler2D normalMapB;
layout(set = 0, binding = 12) uniform sampler2D roughnessMapB;
layout(set = 0, binding = 13) uniform sampler2D angleMap;     // what changes with the angle of view: a column each, a row an angle
#include "scene.glsl"
#include "shadow.glsl"
#ifdef RAY_SHADOWS
#include "rt.glsl"
#endif
layout(set = 1, binding = 3) uniform sampler2D occlusionMap;   // screen space: ambient occlusion, contact shadows
layout(set = 1, binding = 5) uniform sampler2D bounceMap;      // traced bounce light (used when scene.trace.x)
layout(set = 1, binding = 7) uniform sampler2D backMap;        // the farthest depth of the scattering surfaces (their thickness)
struct Extra { vec4 scatter; vec4 radius; vec4 emission; vec4 glass; vec4 shade; vec4 maps; vec4 coat; vec4 coatTint; vec4 sheen; vec4 sheenTint; vec4 tile; vec4 tileB; vec4 tileMask; vec4 layers; vec4 edge; vec4 behind; vec4 angle; vec4 angleMore; vec4 toon; vec4 hair; vec4 hairB; vec4 hairC; };   // interop.cpp: GpuExtra
// scatter: subsurface colour (linear; negative: the surface colour), amount; radius: per channel in world units, specular bias
// maps: occlusion strength, normal scale, packed map bits (2 roughness from green, 4 metallic from blue, 8 alpha from the grey of its picture), alpha factor
// glass.z: alpha mode (1 mask, 2 blend), glass.w: mask cutoff
// coat: weight, roughness, index of refraction; coatTint: colour the light takes through it
// sheen: weight, roughness, anisotropy, anisotropy rotation (turns); sheenTint: colour
// toon: kind (1 a diffuse toon, 2 a glossy one), size and smoothness in radians, share of the surface
// hair: kind (1 Hair reflection, 2 Hair transmission, 3 Principled Hair), share, offset (radians; the tilt, negated), index of refraction;
// hairB: the two roughnesses (Hair) or variance, azimuthal scale and coat's variance (Principled); hairC: absorption (Principled), and
// in w whether the surface is a tube along a strand (1) or a mesh (0)
// glass: transmission (0 in every pass but the one for see-through surfaces), index of refraction; shade: off the specular tint
layout(set = 1, binding = 6, std430) readonly buffer Extras { Extra extras[]; };
layout(location = 2) flat in uint vItem;
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUV;
layout(location = 3) in vec4 vColour;      // vertex colour, multiplies the base colour (white: none)
#ifdef LAYER
// A see-through surface behind the nearest one (mesh_layer_*.frag): shaded as ever, then given out as one colour to lay over
// what is behind it (premultiplied), the farthest first. What the shading writes below stays in the shader.
#define OUTPUT(n)
layout(location = 0) out vec4 oLayer;
layout(set = 1, binding = 15) uniform sampler2D frontDepthMap;   // the nearest see-through surfaces, which the last pass draws
#else
#define OUTPUT(n) layout(location = n) out
#endif
OUTPUT(0) vec4 oColor;      // a: 1 a finished display colour, 2 linear light (PBR, finished by the last pass)
OUTPUT(1) vec4 oReflect;    // PBR: how strongly the surroundings reflect, roughness
OUTPUT(2) vec4 oNormal;     // view space, with normal maps
OUTPUT(3) float oDepth;     // window depth for the host's depth buffer
OUTPUT(4) vec4 oScatterLight;   // subsurface surfaces: the diffuse light arriving, before the colour; a: 1 here
OUTPUT(5) vec4 oScatterRadius;  // how far it spreads under the surface, per channel
OUTPUT(6) vec4 oScatterColour;  // the colour it comes out with
bool gFront = true;             // the outside of the surface is seen

// this pixel's position in view space; the stored depth is GL window depth
vec3 viewPosition() {
    const vec4 h = scene.inverseProjection * vec4(gl_FragCoord.xy / scene.info.xy * 2.0 - 1.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    return h.xyz / h.w;
}

// Directions of +u and +v on the surface, from how position and UV change across the screen (per triangle), so no
// tangent data is needed and mirrored UVs work by themselves. Both come out zero where there are no UVs.
void tangents(vec3 n, vec3 p, out vec3 t, out vec3 b) {
    const vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    const vec2 duv1 = dFdx(vUV), duv2 = dFdy(vUV);
    const vec3 across2 = cross(dp2, n), across1 = cross(n, dp1);
    const float side = dot(cross(dp1, dp2), n) < 0.0 ? -1.0 : 1.0;
    t = side * (across2 * duv1.x + across1 * duv2.x);
    b = side * (across2 * duv1.y + across1 * duv2.y);
}

vec3 tilt(vec3 n, vec3 t, vec3 b, vec3 m, bool invertGreen) {
    if (invertGreen) m.y = -m.y;
    const float longest = max(dot(t, t), dot(b, b));
    if (longest <= 0.0) return n;
    return normalize(mat3(t * inversesqrt(longest), b * inversesqrt(longest), n) * m);
}

// Phong highlight of light coming from direction l, seen from direction v
float highlight(vec3 n, vec3 l, vec3 v, float exponent) {
    if (dot(n, l) <= 0.0) return 0.0;
    return pow(max(dot(reflect(-l, n), v), 1e-6), max(exponent, 1.0));
}

// the layers on top of the base, set for each surface before pbr() (weights 0: none)
float gCoat = 0.0, gCoatRough = 0.03, gCoatF0 = 0.04, gSheen = 0.0, gSheenRough = 0.5, gAniso = 0.0, gAnisoTurn = 0.0, gMirrorRough = 0.0;
vec3 gCoatTint = vec3(1.0), gSheenTint = vec3(1.0), gT = vec3(0.0);
vec3 gEdge = vec3(1.0), gBehind = vec3(0.0);   // a metal's colour towards grazing (F82); what a translucent surface lets through
float gDiffuseShare = 1.0;
vec4 gToon = vec4(0.0);   // a Toon shader: kind (1 diffuse, 2 glossy), size, smoothness (radians), share
vec3 gToonColour = vec3(1.0);
vec4 gHair = vec4(0.0), gHairB = vec4(0.0), gHairC = vec4(0.0);   // a Hair shader (the Extra's hair, hairB, hairC)
vec3 gHairColour = vec3(1.0), gStrand = vec3(0.0);   // its colour; the direction of the strand (the surface's v direction)
int gSheenKind = 0;   // 0: the PBR node's (Charlie); 1: Cycles Principled's, which dims what is under it; 2: a Sheen shader's

// Schlick's reflectance; none at all for a surface that reflects nothing head on (a diffuse or translucent shader)
vec3 fresnelOf(vec3 f0, float c) {
    vec3 f = f0 + (clamp(50.0 * max(f0.r, max(f0.g, f0.b)), 0.0, 1.0) - f0) * pow(1.0 - c, 5.0);
    if (gEdge != vec3(1.0)) {   // Lazanyi's term: at 82 degrees the reflectance times the edge tint, as Cycles' F82 does
        const vec3 at82 = f0 + (1.0 - f0) * pow(6.0 / 7.0, 5.0);
        f = max(f - at82 * (1.0 - gEdge) / (pow(6.0 / 7.0, 6.0) / 7.0) * (c * pow(1.0 - c, 6.0)), vec3(0.0));
    }
    return f;
}

// the coat's GGX highlight (a dielectric of its own roughness over everything else)
vec3 coatLobe(vec3 n, vec3 v, vec3 l, vec3 radiance) {
    const float nl = dot(n, l);
    if (nl <= 0.0) return vec3(0.0);
    const vec3 h = normalize(l + v);
    const float nv = max(dot(n, v), 1e-4), nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
    const float r = clamp(gCoatRough, 0.045, 1.0), a = r * r, a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0, k = (r + 1.0) * (r + 1.0) / 8.0;
    const float f = gCoatF0 + (1.0 - gCoatF0) * pow(1.0 - vh, 5.0);
    return vec3(gCoat * f * a2 / (kPi * d * d) / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k)) * 0.25) * radiance * nl;
}

// fabric's grazing glow (Charlie distribution, Neubelt's visibility), tinted
vec3 sheenLobe(vec3 n, vec3 v, vec3 l, vec3 radiance) {
    const float nl = dot(n, l);
    if (nl <= 0.0) return vec3(0.0);
    const vec3 h = normalize(l + v);
    const float nv = max(dot(n, v), 1e-4), nh = clamp(dot(n, h), 0.0, 1.0);
    const float r = clamp(gSheenRough, 0.07, 1.0), inverse = 1.0 / r, sine = sqrt(max(1.0 - nh * nh, 0.0));
    const float d = (2.0 + inverse) * pow(sine, inverse) / (2.0 * kPi), visible = 1.0 / (4.0 * (nl + nv - nl * nv));
    return gSheen * gSheenTint * (d * visible * nl) * radiance;
}

// Cycles' microfiber sheen (Zeltner, Burley and Chiang's fitted transform of a cosine lobe): its table sampled at 8 x 8,
// cosine to the eye across, roughness down; per entry the transform's two numbers and how much the lobe reflects in all
const vec3 kSheenTable[64] = vec3[64](
    vec3(0.0141, 0.0006, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000), vec3(0.0000, 0.0000, 0.0000),
    vec3(0.0453, -0.1296, 0.6488), vec3(0.0721, -0.0045, 0.0714), vec3(0.0949, -0.0101, 0.0034), vec3(0.1316, -0.0204, 0.0004), vec3(0.1724, -0.0316, 0.0001), vec3(0.2404, -0.0356, 0.0000), vec3(0.3566, -0.0324, 0.0000), vec3(0.4318, -0.0017, 0.0000),
    vec3(0.0940, -0.1742, 0.6985), vec3(0.1985, -0.0310, 0.3251), vec3(0.2426, -0.0177, 0.1091), vec3(0.2650, -0.0213, 0.0307), vec3(0.2863, -0.0299, 0.0089), vec3(0.3138, -0.0401, 0.0030), vec3(0.3541, -0.0460, 0.0012), vec3(0.4143, 0.0004, 0.0006),
    vec3(0.1743, -0.1774, 0.6954), vec3(0.2966, -0.1117, 0.4553), vec3(0.3626, -0.0508, 0.2661), vec3(0.3955, -0.0382, 0.1392), vec3(0.4199, -0.0367, 0.0685), vec3(0.4436, -0.0383, 0.0326), vec3(0.4728, -0.0380, 0.0155), vec3(0.5145, -0.0001, 0.0074),
    vec3(0.2876, -0.1643, 0.6945), vec3(0.4150, -0.1405, 0.5295), vec3(0.4852, -0.1030, 0.3825), vec3(0.5259, -0.0751, 0.2600), vec3(0.5531, -0.0577, 0.1706), vec3(0.5759, -0.0463, 0.1079), vec3(0.5981, -0.0373, 0.0666), vec3(0.6239, 0.0001, 0.0390),
    vec3(0.4280, -0.1363, 0.7030), vec3(0.5569, -0.1267, 0.5836), vec3(0.6188, -0.1047, 0.4714), vec3(0.6550, -0.0873, 0.3667), vec3(0.6806, -0.0725, 0.2796), vec3(0.7010, -0.0582, 0.2102), vec3(0.7180, -0.0417, 0.1562), vec3(0.7325, 0.0000, 0.1133),
    vec3(0.5894, -0.0816, 0.7229), vec3(0.6986, -0.0772, 0.6314), vec3(0.7466, -0.0684, 0.5424), vec3(0.7718, -0.0603, 0.4567), vec3(0.7878, -0.0521, 0.3815), vec3(0.7992, -0.0427, 0.3184), vec3(0.8084, -0.0304, 0.2661), vec3(0.8167, 0.0000, 0.2222),
    vec3(0.7236, 0.0000, 0.7497), vec3(0.8046, -0.0000, 0.6758), vec3(0.8398, -0.0000, 0.6009), vec3(0.8568, -0.0000, 0.5304), vec3(0.8662, -0.0000, 0.4699), vec3(0.8730, 0.0000, 0.4186), vec3(0.8765, 0.0000, 0.3770), vec3(0.8796, 0.0000, 0.3419));
vec3 sheenFit(float nv) {
    const float x = clamp(nv, 0.0, 1.0) * 7.0, y = clamp(gSheenRough, 0.0, 1.0) * 7.0;
    const int i = min(int(x), 6), j = min(int(y), 6);
    const int at = j * 8 + i;
    return mix(mix(kSheenTable[at], kSheenTable[at + 1], x - float(i)), mix(kSheenTable[at + 8], kSheenTable[at + 9], x - float(i)), y - float(j));
}
vec3 microfiberLobe(vec3 n, vec3 v, vec3 l, vec3 radiance) {
    const float nl = dot(n, l), nv = dot(n, v);
    if (nl <= 0.0) return vec3(0.0);
    const vec3 flat_ = v - n * nv;   // the lobe leans along the view's direction on the surface
    const vec3 t = dot(flat_, flat_) > 1e-10 ? normalize(flat_) : normalize(cross(n, abs(n.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    const vec3 fit = sheenFit(nv), o = vec3(dot(l, t), dot(l, cross(n, t)), nl);
    const float u = fit.x * o.x + fit.y * o.z, w = fit.x * o.y, long2 = max(u * u + w * w + o.z * o.z, 1e-8), scale = fit.x / long2;
    return gSheen * gSheenTint * (fit.z * scale * scale * nl / kPi) * radiance;
}

// Cycles' Toon BSDF: full strength within `size` of the axis (the normal, or the mirror direction), falling off over `smooth`
// further, spread over the cone it covers, with no cosine (bsdf_toon.h). `c` is the cosine of the angle off the axis.
float toonLobe(float c) {
    const float size = gToon.y, smoothed = gToon.z, angle = acos(clamp(c, -1.0, 1.0));
    const float cone = min(size + smoothed, 1.5707964);
    if (angle >= cone) return 0.0;
    const float strength = angle < size ? 1.0 : smoothed > 0.0 ? 1.0 - (angle - size) / smoothed : 0.0;
    return strength / (2.0 * kPi * max(1.0 - cos(cone), 1e-5));
}

// Cycles' hair shaders, as light from one direction `l` gives them (no cosine: bsdf_hair.h, bsdf_principled_hair_chiang.h).
// `x` is the strand's direction, `w` that to the eye, `n` the surface's normal (a tube's: where across it the eye looks).
float hairCosFromSin(float s) { return sqrt(max(1.0 - s * s, 0.0)); }
vec3 simpleHair(vec3 x, vec3 w, vec3 l, vec3 n) {
    const bool transmission = gHair.x > 1.5;
    if ((dot(n, l) < 0.0) != transmission) return vec3(0.0);
    const float offset = gHairC.w > 0.5 ? gHair.z : 0.0, r1 = gHairB.x, r2 = gHairB.y;   // (a mesh has no offset)
    const float iz = dot(x, w);
    const vec3 locy = normalize(w - x * iz);
    const float thetaR = 0.5 * kPi - acos(clamp(iz, -1.0, 1.0));
    const float woZ = dot(x, l);
    const vec3 woY = normalize(l - x * woZ);
    const float thetaI = 0.5 * kPi - acos(clamp(woZ, -1.0, 1.0));
    if (0.5 * kPi - abs(thetaI) < 0.001) return vec3(0.0);
    const float costhetaI = cos(thetaI), i1 = 1.0 / r1, i2 = 1.0 / r2;
    const float aR = atan(((0.5 * kPi + thetaR) * 0.5 - offset) * i1), bR = atan(((-0.5 * kPi + thetaR) * 0.5 - offset) * i1);
    const float thetaH = (thetaI + thetaR) * 0.5, t = thetaH - offset;
    const float thetaPdf = r1 / (2.0 * (t * t + r1 * r1) * (aR - bR) * costhetaI);
    float value;
    if (!transmission) {
        const float cosphi = dot(woY, locy);
        if (cosphi < 0.0) return vec3(0.0);
        float phi = acos(clamp(cosphi, -1.0, 1.0)) * i2;
        phi = abs(phi) < kPi ? phi : kPi;
        value = cos(phi * 0.5) * 0.25 * i2 * thetaPdf;
    } else {
        const float phi = acos(clamp(dot(woY, locy), -1.0, 1.0));
        const float cTT = 2.0 * atan(0.5 * kPi / r2), p = kPi - abs(phi);
        // (the transmission's own angle range, bsdf_hair_transmission_eval)
        const float aTT = atan(((0.5 * kPi + thetaR) * 0.5 - offset) * i1), bTT = atan(((-0.5 * kPi + thetaR) * 0.5 - offset) * i1);
        value = r2 / (cTT * (p * p + r2 * r2)) * r1 / (2.0 * (t * t + r1 * r1) * (aTT - bTT) * costhetaI);
    }
    return vec3(max(value, 0.0));
}

float hairBessel(float x) {
    x *= x;
    float val = 1.0 + 0.25 * x, power = x * x, factorial = 1.0, quad = 16.0;
    for (int i = 2; i < 10; ++i) {
        factorial *= float(i * i);
        val += power / (quad * factorial);
        power *= x; quad *= 4.0;
    }
    return val;
}
float hairLogBessel(float x) { return x > 12.0 ? x + 0.5 * (1.0 / (8.0 * x) - 1.8378771 - log(x)) : log(hairBessel(x)); }
float hairLogistic(float x, float s) { const float e = exp(-abs(x) / s); return e / (s * (1.0 + e) * (1.0 + e)); }
float hairLongitudinal(float sinI, float cosI, float sinO, float cosO, float v) {
    const float inv = 1.0 / v, cosArg = cosI * cosO * inv, sinArg = sinI * sinO * inv;
    if (v <= 0.1) return exp(hairLogBessel(cosArg) - sinArg - inv + 0.6931 + log(0.5 * inv));
    return exp(-sinArg) * hairBessel(cosArg) / (sinh(inv) * 2.0 * v);
}
float hairAzimuthal(float phi, int p, float s, float gammaO, float gammaT) {
    const float d = 2.0 * float(p) * gammaT - 2.0 * gammaO + float(p) * kPi;
    const float a = phi - d + kPi, wrapped = a - 2.0 * kPi * floor(a / (2.0 * kPi)) - kPi;
    const float cdf = -kPi / s > 88.0 ? 0.0 : 1.0 / (1.0 + exp(kPi / s));
    return hairLogistic(wrapped, s) / max(1.0 - 2.0 * cdf, 1e-6);
}
float hairFresnel(float cosi, float eta) {
    const float c = abs(cosi);
    float g = eta * eta - 1.0 + c * c;
    if (g <= 0.0) return 1.0;
    g = sqrt(g);
    const float a = (g - c) / (g + c), b = (c * (g + c) - 1.0) / (c * (g - c) + 1.0);
    return 0.5 * a * a * (1.0 + b * b);
}
vec3 chiangHair(vec3 x, vec3 w, vec3 l, vec3 ng) {
    const float v = gHairB.x, s = gHairB.y, m0 = gHairB.z, alpha = gHair.z, eta = gHair.w;
    const vec3 y = normalize(cross(x, w)), z = normalize(cross(x, y));
    const vec3 localO = vec3(dot(w, x), dot(w, y), dot(w, z)), localI = vec3(dot(l, x), dot(l, y), dot(l, z));
    const float sinO = localO.x, cosO = hairCosFromSin(sinO), phiO = atan(localO.z, localO.y);
    const float sinTo = sinO / eta, cosTo = hairCosFromSin(sinTo);
    const float sinGo = dot(cross(ng, x), z), cosGo = hairCosFromSin(sinGo), gammaO = asin(clamp(sinGo, -1.0, 1.0));
    const float sinGt = sinGo * cosO / sqrt(max(eta * eta - sinO * sinO, 1e-6)), cosGt = hairCosFromSin(sinGt), gammaT = asin(clamp(sinGt, -1.0, 1.0));
    const vec3 T = exp(-gHairC.rgb * (2.0 * cosGt / max(cosTo, 1e-4)));
    const float f = hairFresnel(cosO * cosGo, eta);
    vec3 ap[4];
    ap[0] = vec3(f);
    vec3 col = (1.0 - f) * (1.0 - f) * T;
    ap[1] = col;
    col *= T * f; ap[2] = col;
    col *= T * f / max(vec3(1.0) - T * f, vec3(1e-6)); ap[3] = col;
    const float sinI = localI.x, cosI = hairCosFromSin(sinI), phi = atan(localI.z, localI.y) - phiO;
    // tilted angles of each bounce (hair_alpha_angles)
    const float s1 = sin(alpha), c1 = hairCosFromSin(s1), s2 = 2.0 * s1 * c1, c2 = c1 * c1 - s1 * s1, s4 = 2.0 * s2 * c2, c4 = c2 * c2 - s2 * s2;
    float angles[6];
    angles[0] = sinO * c2 - cosO * s2; angles[1] = abs(cosO * c2 + sinO * s2);
    angles[2] = sinO * c1 + cosO * s1; angles[3] = abs(cosO * c1 - sinO * s1);
    angles[4] = sinO * c4 + cosO * s4; angles[5] = abs(cosO * c4 - sinO * s4);
    vec3 result = vec3(0.0);
    for (int i = 0; i < 3; ++i) {
        const float mp = hairLongitudinal(sinI, cosI, angles[2 * i], angles[2 * i + 1], i == 0 ? m0 : i == 1 ? 0.25 * v : 4.0 * v);
        result += ap[i] * mp * hairAzimuthal(phi, i, s, gammaO, gammaT);
    }
    result += ap[3] * hairLongitudinal(sinI, cosI, sinO, cosO, 4.0 * v) * (0.5 / kPi);
    return result;
}
// the hair shader's reflectance for light from `l`, times the colour that goes with it
vec3 hairLight(vec3 n, vec3 v, vec3 l) {
    if (dot(gStrand, gStrand) < 1e-12) return vec3(0.0);
    const vec3 x = normalize(gStrand);
    return gHair.x > 2.5 ? chiangHair(x, v, l, n) : gHairColour * simpleHair(x, v, l, n);
}

// metallic-roughness: the GGX highlight, returned, and Lambert's diffuse light without the surface colour in `diffuse`
// The highlight is that of light from `s`, with the surface's roughness widened by `wider` (both for area lights).
vec3 reflectance(vec3 n, vec3 v, vec3 l, vec3 s, float wider, vec3 radiance, vec3 f0, float roughness, float metallic, inout vec3 diffuse) {
    const float nl = dot(n, l);
    if (nl <= 0.0) return vec3(0.0);
    const vec3 h = normalize(s + v);
    const float nv = max(dot(n, v), 1e-4), nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
    const float a = clamp(roughness * roughness + wider, 0.0, 1.0), a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0, k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
    const vec3 f = fresnelOf(f0, vh);
    float distribution = a2 / (kPi * d * d);
    const vec3 along = gT - n * dot(n, gT);
    if (gAniso > 0.0 && dot(along, along) > 1e-12) {   // stretched along the surface's u direction (turned by the rotation), as Cycles does
        const vec3 u0 = normalize(along);
        const float turn = gAnisoTurn * 2.0 * kPi;
        const vec3 u = u0 * cos(turn) + cross(n, u0) * sin(turn), w = cross(n, u);
        const float aspect = sqrt(1.0 - 0.9 * gAniso), ax = max(a / aspect, 1e-3), ay = max(a * aspect, 1e-3);
        const float tu = dot(u, h) / ax, tw = dot(w, h) / ay, q = tu * tu + tw * tw + nh * nh;
        distribution = 1.0 / (kPi * ax * ay * q * q);
    }
    const float shadowing = 1.0 / ((nv * (1.0 - k) + k) * (nl * (1.0 - k) + k)) * 0.25;
    diffuse += (1.0 - f) * (1.0 - metallic) / kPi * radiance * nl;
    return f * distribution * shadowing * radiance * nl;
}

vec3 gContact = vec3(1.0);   // contact shadows at this pixel: the sky's sun, two scene lights
vec3 gFace = vec3(0.0);      // the triangle's own normal, facing the eye: shadow rays start off it
// a scene light's shadow, with its contact shadow
float shadowAt(int i, vec3 p, vec3 n) {
    const float mapped = shadowOf(i, p, lightAt(i).color.w < -1.5 ? gFace : n);
    const int which = i == int(floor(scene.contact.y + 0.5)) ? 1 : i == int(floor(scene.contact.z + 0.5)) ? 2 : 0;
    return which == 0 ? mapped : min(mapped, mix(1.0, gContact[which], scene.shadowing.y));
}

// the light arriving from all around, already shaded by what is in the way
vec3 bounced() { return textureLod(bounceMap, gl_FragCoord.xy / scene.info.xy, 0.0).rgb; }
// What the surroundings send onto a surface (divided by pi): traced bounce light when that is on, and the sky's bright
// parts with their shadows when those are. A surface seen through takes the plain environment.
vec3 fromAround(vec3 n, float occlusion, bool through) {
    const bool shadows = scene.skyInfo.x > 0.5 && !through;
    // (the contact shadow takes the sun's share only; where the traced shadow is darker already it adds nothing)
    const vec3 lamps = shadows ? lampLight(n) * min(textureLod(bounceMap, gl_FragCoord.xy / scene.info.xy, 0.0).a, 1.0 - scene.sun.w * (1.0 - gContact.x)) : vec3(0.0);
    if (scene.trace.x > 0.5 && !through) return bounced() + lamps;
    return shadows ? restIrradiance(n) * occlusion + lamps : irradiance(n) * occlusion;
}
bool seeThrough = false;   // glass: the screen space images belong to what is behind it

// Traced reflections find what is in the way themselves: occlusion from the screen is not taken off them again.
float mirrorSees(float roughness) { return scene.trace.y > 0.5 ? 1.0 - smoothstep(0.35, 0.65, roughness) : 0.0; }

// Direct and surrounding light: the highlights are returned, the diffuse light (still without the surface colour) goes
// to `diffuse`, and what the surroundings mirror is left to the last pass as `weight`.
vec3 pbr(vec3 n, vec3 p, vec3 v, vec3 f0, float roughness, float metallic, float ao, float occlusion, out vec3 diffuse, out vec3 weight) {
    vec3 colour = vec3(0.0), coatColour = vec3(0.0), behind = vec3(0.0), sheen = vec3(0.0);
    diffuse = vec3(0.0);
    gMirrorRough = roughness;
    const int count = int(scene.info.z), near = lightsNear(gl_FragCoord.xy / scene.info.xy);
    const float direct = mix(1.0, occlusion, scene.sizes.w);
    // light strengths are XSI's colours times pi, so a white matt surface facing a white light comes out white
    for (int k = 0; k < near; ++k) {
        const int i = lightNear(k);
        float reach;
        const vec3 l = towardsLight(i, p, reach);
        if (reach <= 0.0) continue;
        const float hairShare = gHair.x > 0.5 ? gHair.y : 0.0;
        if (hairShare > 0.0) {   // a hair shader: light from every side (the far one through the strand), not shadowed by its own tube
            const float open = shadowAt(i, p, dot(n, l) > 0.0 ? n : -n) * direct;
            const Light hl = lightAt(i);
            if (int(hl.positionType.w + 0.5) == 3 && hl.shape.x > 0.5 && hl.axisV.w > 0.0) {
                // an area light: a hair's highlight is narrow, so it is found where the strand meets the light's whole width, by
                // points over its surface (new ones each frame, which a still view averages): radiance color / area, each point
                // weighted by the solid angle it covers
                const vec2 start = vec2(fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453 + scene.skyInfo.w * 0.7548777),
                                        fract(sin(dot(gl_FragCoord.yx, vec2(39.3468, 11.1357))) * 24634.6345 + scene.skyInfo.w * 0.5698403));
                vec3 sum = vec3(0.0);
                for (int k = 0; k < 16; ++k) {
                    const vec2 at = fract(start + float(k) * vec2(0.7548777, 0.5698403)) * 2.0 - 1.0;
                    const vec3 to = hl.positionType.xyz + hl.axisU.xyz * at.x + hl.axisV.xyz * at.y - p;
                    const float far2 = dot(to, to);
                    const vec3 wi = to * inversesqrt(far2);
                    const float facing = dot(-wi, hl.directionCone.xyz);
                    if (facing > 0.0) sum += hairLight(n, v, wi) * (facing / far2);
                }
                colour += hairShare * hl.color.rgb * sum * (open / 16.0);
            } else colour += hairShare * hl.color.rgb * (kPi * reach * open) * hairLight(n, v, l);
            if (hairShare > 0.999) continue;
        }
        const float keep = 1.0 - hairShare;
        if (dot(n, l) <= 0.0) {   // the far side's light, through a translucent surface (which must not shadow itself)
            if (gBehind != vec3(0.0)) behind += lightAt(i).color.rgb * (-dot(n, l) * reach * shadowOf(i, p, lightAt(i).color.w < -1.5 ? -gFace : -n) * direct);
            continue;
        }
        const float open = shadowAt(i, p, n) * direct;
        vec3 s = l;
        float wider = 0.0, shown = 1.0;   // how much of the highlight is worked out here
        const Light light = lightAt(i);
        if (int(light.positionType.w + 0.5) == 3) {
            const vec3 centre = light.positionType.xyz, across = light.axisU.xyz, down = light.axisV.xyz, r = reflect(-v, n);
            const float along = dot(r, light.directionCone.xyz), t = abs(along) > 1e-5 ? dot(centre - p, light.directionCone.xyz) / along : -1.0;
            const vec3 hit = t > 0.0 ? p + r * t - centre : vec3(0.0);
            const vec3 to = centre + across * clamp(dot(hit, across) / dot(across, across), -1.0, 1.0) + down * clamp(dot(hit, down) / dot(down, down), -1.0, 1.0) - p;
            s = normalize(to);
            wider = sqrt(light.axisV.w / kPi) / (2.0 * length(to));
            if (light.shape.x > 0.5) shown = 1.0 - lampShare(roughness);   // the rest is what the surface mirrors
        }
        const vec3 radiance = light.color.rgb * (kPi * reach * open * keep);
        vec3 lambert = vec3(0.0);
        const vec3 ggx = shown * reflectance(n, v, l, s, wider, radiance, f0, roughness, metallic, lambert);
        colour += gToon.x > 1.5 ? ggx * (1.0 - gToon.w) : ggx;
        if (gToon.x > 0.5) {
            const float share = gToon.w;
            if (gToon.x < 1.5) lambert = mix(lambert, radiance * toonLobe(dot(n, l)), share);   // a diffuse toon replaces Lambert's light
            else if (dot(n, v) > 0.0) colour += share * gToonColour * radiance * toonLobe(dot(reflect(-v, n), l));
        }
        diffuse += lambert;
        if (gSheen > 0.0) {
            if (gSheenKind == 0) colour += sheenLobe(n, v, l, radiance);
            else sheen += microfiberLobe(n, v, l, radiance);
        }
        if (gCoat > 0.0) coatColour += coatLobe(n, v, l, radiance);   // the area light's own shape is not followed here
    }
    if (scene.environment.x > 0.5) {
        const float nv = max(dot(n, v), 0.0);
        // Karis' fit of the split-sum BRDF table
        const vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
        const float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
        const vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
        vec3 f = f0 * ab.x + ab.y * clamp(50.0 * max(f0.r, max(f0.g, f0.b)), 0.0, 1.0);
        if (gEdge != vec3(1.0)) f *= fresnelOf(f0, nv) / max(f0 + (1.0 - f0) * pow(1.0 - nv, 5.0), vec3(1e-4));
        const vec3 around = fromAround(n, occlusion, seeThrough);
        diffuse += around * (1.0 - metallic) * (1.0 - f) * ao;
        weight = f * (ao * mix(occlusion, 1.0, mirrorSees(roughness)));
    } else {
        if (count == 0) colour += reflectance(n, v, v, v, 0.0, vec3(0.75 * kPi * direct), f0, roughness, metallic, diffuse);   // headlight
        vec3 around = scene.trace.x > 0.5 && !seeThrough ? bounced() : vec3(kAmbient * occlusion);
        if (gHair.x > 2.5) around *= 0.15;   // a world with no light in it: a sparse strand shows hardly any fill (Cycles' black world is black)
        diffuse += around * (1.0 - metallic) * ao;
        weight = f0 * (ao * mix(occlusion, 1.0, mirrorSees(roughness)));
    }
    diffuse *= gDiffuseShare;
    if (gBehind != vec3(0.0)) {
        if (scene.environment.x > 0.5) behind += fromAround(-n, occlusion, true);
        else behind += vec3(kAmbient * occlusion);
    }
    const float nvs = max(dot(n, v), 0.0);
    if (gSheen > 0.0) {   // fabric: a glow at grazing angles from the light all around
        const vec3 around = scene.environment.x > 0.5 ? fromAround(n, occlusion, seeThrough) : vec3(kAmbient * occlusion);
        if (gSheenKind == 0) colour += gSheen * gSheenTint * around * (0.5 * pow(1.0 - nvs, 3.0)) * ao;
        else {
            const float albedo = sheenFit(nvs).z;
            sheen += gSheen * gSheenTint * around * albedo * ao;
            if (gSheenKind == 1) {   // Principled: the sheen takes its light from the layers under it
                const float under = 1.0 - clamp(gSheen * max(gSheenTint.r, max(gSheenTint.g, gSheenTint.b)) * albedo, 0.0, 1.0);
                colour *= under; diffuse *= under; weight *= under;
            }
        }
    }
    colour += sheen;
    if (gCoat > 0.0) {   // a clear dielectric layer on top: its own highlight and mirror, the rest seen through it
        const float fresnel = gCoatF0 + (1.0 - gCoatF0) * pow(1.0 - nvs, 5.0), covered = gCoat * fresnel;
        const vec3 through = (1.0 - covered) * mix(vec3(1.0), gCoatTint, gCoat);
        const vec4 r = gCoatRough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
        const float a004 = min(r.x * r.x, exp2(-9.28 * nvs)) * r.x + r.y;
        const vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
        const vec3 mirror = vec3(gCoat * (gCoatF0 * ab.x + ab.y)) * mix(occlusion, 1.0, mirrorSees(gCoatRough));
        const vec3 base = weight * through;
        const float share = dot(mirror, vec3(1.0 / 3.0)) / max(dot(mirror + base, vec3(1.0 / 3.0)), 1e-5);
        colour = colour * through + coatColour;
        diffuse *= through;
        weight = base + mirror;
        gMirrorRough = mix(roughness, gCoatRough, share);   // one mirror image for both layers: as sharp as the coat where that dominates
    }
    return colour + gBehind * behind * ao;
}

// Thin parts of a scattering surface, fitted to Cycles' random walk on slabs of 0.4 to 16 radii, lit from either side.
// Per channel, with s Burley's shape factor for the colour and r the radius: of the light falling on the front, the
// share 1 - exp(-0.65 s thickness / r) of a thick surface's comes back (the rest leaves at the far side: thin red parts
// look darker and bluer); of the light falling on the far side, exp(-0.26 s thickness / r) comes through, whatever the
// colour. `diffuse` is light without the colour.
void thinParts(vec3 n, vec3 p, vec3 radius, vec3 colour, float metallic, float occlusion, inout vec3 diffuse) {
    const vec2 uv = gl_FragCoord.xy / scene.info.xy;
    const float depth = textureLod(backMap, uv, 0.0).r;
    if (depth <= 0.0 || depth >= 0.999999) return;
    const vec3 behind = viewAt(uv, depth);
    const float thickness = length(behind - p);
    if (thickness <= scene.sizes.x * 2e-4) return;   // a single sheet has no far side
    const vec3 a = clamp(colour, 0.0, 0.99), shape = 1.9 - a + 3.5 * (a - 0.8) * (a - 0.8);
    const vec3 depths = shape * thickness / max(radius, vec3(1e-5));
    const vec3 through = exp(-0.26 * depths);
    diffuse *= 1.0 - exp(-0.65 * depths);
    if (through.r + through.g + through.b < 0.002) return;
    vec3 back = scene.environment.x > 0.5 ? irradiance(-n) : vec3(kAmbient * occlusion);
    const int near = lightsNear(uv);   // (the far side is along the same ray)
    for (int k = 0; k < near; ++k) {
        const int i = lightNear(k);
        float reach;
        const vec3 l = towardsLight(i, behind, reach);
        const float facing = dot(-n, l);
        if (facing > 0.0 && reach > 0.0) back += lightAt(i).color.rgb * (facing * reach * shadowOf(i, behind, -n));
    }
    // the surface colour is put on later: divided by it here
    diffuse += back * through * ((1.0 - metallic) / max(colour, vec3(0.02)));
}

// Shifts the UVs as if the height map had depth: the view ray is followed down into it (parallax occlusion).
vec2 parallax(vec3 n, vec3 t, vec3 b, vec3 v, float depth, vec2 dx, vec2 dy) {
    if (dot(t, t) <= 0.0 || dot(b, b) <= 0.0) return vUV;
    const vec3 view = vec3(dot(v, normalize(t)), dot(v, normalize(b)), max(dot(v, n), 0.2));
    const int steps = int(mix(40.0, 12.0, clamp(view.z, 0.0, 1.0)));
    const vec2 stride = -view.xy / view.z * depth / float(steps);
    vec2 uv = vUV;
    float layer = 0.0, here = 1.0 - textureGrad(heightMap, uv, dx, dy).r, before = here;
    for (int i = 0; i < steps && layer < here; ++i) {
        uv += stride;
        layer += 1.0 / float(steps);
        before = here;
        here = 1.0 - textureGrad(heightMap, uv, dx, dy).r;
    }
    if (layer <= 0.0) return uv;
    const float over = here - layer, under = before - (layer - 1.0 / float(steps));   // meet between the last two steps
    return uv - stride * clamp(over / (over - under - 1e-6), 0.0, 1.0);
}

// A debug view (scene.debug.x, interop.h: DebugView) shows what the surface is made of, as a finished colour: 1 the albedo
// (vertex colours and layers included), 2 the normal in world space (with normal maps), 3 roughness, 4 ambient occlusion
// (the material's map times the screen's), 5 a checker on the UVs, 6 texel density: texels of the albedo picture across one
// pixel, green one, blue fewer (the picture is stretched), red more (finer than the screen can show). `span` is how the
// picture's UVs change across one pixel. False: no debug view, shade as usual.
bool debugView(vec3 albedo, vec3 n, float roughness, float ao, vec2 span[2]) {
    const int view = int(scene.debug.x + 0.5);
    if (view == 0) return false;
    vec3 c = vec3(0.5);
    if (view == 1) c = clamp(albedo, 0.0, 1.0);
    else if (view == 2) c = toWorld(n) * 0.5 + 0.5;
    else if (view == 3) c = vec3(roughness);
    else if (view == 4) c = vec3(clamp(ao, 0.0, 1.0));
    else if (view == 5) {
        const vec2 inside = fract(vUV), cell = floor(vUV * 8.0);
        c = vec3(mod(cell.x + cell.y, 2.0) > 0.5 ? 0.85 : 0.3) * vec3(0.55 + 0.45 * inside.x, 0.55 + 0.45 * inside.y, 0.55);   // redder along u, greener along v
        const vec2 edge = fwidth(vUV) * 1.5;   // the edges of each 0..1 square
        if (inside.x < edge.x || inside.y < edge.y || inside.x > 1.0 - edge.x || inside.y > 1.0 - edge.y) c = vec3(0.05);
    } else if (view == 6) {
        const vec2 size = vec2(textureSize(baseMap, 0));
        if (size.x > 1.0 || size.y > 1.0) {   // (a white pixel stands in for a missing picture: grey)
            const vec2 x = span[0] * size, y = span[1] * size;
            const float across = sqrt(max(dot(x, x), dot(y, y)));   // as the mip level is chosen
            const float s = clamp(log2(max(across, 1e-6)) * 0.5, -1.0, 1.0);   // -1: a quarter texel per pixel, 1: four texels
            c = s < 0.0 ? mix(vec3(0.1, 0.8, 0.2), vec3(0.1, 0.3, 1.0), -s) : mix(vec3(0.1, 0.8, 0.2), vec3(1.0, 0.15, 0.1), s);
        }
    }
    oColor = vec4(c, 1.0);
    oReflect = vec4(0.0);
    oNormal = vec4(n, 0.0);
    return true;
}

// A plain material's own colour. XSI's Snow texture lies where the surface faces up, roughened by the noise in its picture:
// scatter is the snow colour and its thickness, emission the ground colour and the threshold, radius.x the depth decay.
vec3 painted(vec2 uv, vec3 n) {
    const vec3 picture = texture(baseMap, uv).rgb;
    const Extra extra = extras[vItem];
    if (extra.radius.y < 0.5) return picture * pc.color.rgb;
    const float deep = (toWorld(n).y - (picture.r - 0.5) - 1.0 + extra.emission.a) * extra.radius.x;
    return mix(extra.emission.rgb, extra.scatter.rgb, clamp(deep, 0.0, 1.0) * extra.scatter.a) * pc.color.rgb;
}

// A value painted for eight angles of view, at the one the surface is seen at (`seen`: the cosine). The rows lie at
// cosines (row / 7)^2; `column` of `columns`, from 0.
vec3 atAngle(float column, float columns, vec2 uv, vec2 dx, vec2 dy, float seen, bool colour) {
    const float k = sqrt(clamp(seen, 0.0, 1.0)) * 7.0, row = min(floor(k), 6.0);
    const float cell = float(textureSize(angleMap, 0).y) / 8.0;
    const vec2 cells = vec2(columns, 8.0), inside = clamp(fract(uv), vec2(0.5 / cell), vec2(1.0 - 0.5 / cell));
    const vec3 a = textureGrad(angleMap, (vec2(column, row) + inside) / cells, dx / cells, dy / cells).rgb;
    const vec3 b = textureGrad(angleMap, (vec2(column, row + 1.0) + inside) / cells, dx / cells, dy / cells).rgb;
    return colour ? toScreen(mix(toLinear(a), toLinear(b), k - row)) : mix(a, b, k - row);   // (colours mix as light)
}

void shadeSurface() {
    const vec2 uvSpan[2] = vec2[2](dFdx(vUV), dFdy(vUV));   // (taken here, where every pixel of the triangle runs)
    const float len = length(vNormal);
    vec3 n = len > 1e-12 ? vNormal / len : vec3(0.0, 0.0, 1.0);
    // pushed back a little (more on steep surfaces) so the host's wireframe lying on the surface stays on top
    oDepth = gl_FragCoord.z + 1.5 * fwidth(gl_FragCoord.z) + 1.2e-7;
    oReflect = vec4(0.0);
    oScatterLight = vec4(0.0);
    oScatterRadius = vec4(0.0);
    oScatterColour = vec4(0.0);
    oNormal = vec4(n, 0.0);
    const bool physical = pc.color.a < 0.0;
    const float flags = -pc.color.a - 1.0;
    const float mode = physical ? 0.0 : mod(pc.color.a, 4.0), exponent = physical ? 0.0 : floor(pc.color.a / 4.0);
    const vec3 specular = vec3(pc.n0.w, pc.n1.w, pc.n2.w);
    // a plain material's colour picture lies on the UVs by its tiling (the other maps have theirs baked in)
    const vec2 paintUV = vUV * extras[vItem].tile.xy + extras[vItem].tile.zw;
    if (!physical && mode <= 0.5) {   // constant materials
        oColor = vec4(painted(paintUV, n) * vColour.rgb, 1.0);
        if (extras[vItem].glass.z > 0.5) {   // transparency: cut out, or mixed with what is behind
            const float alpha = clamp(extras[vItem].maps.w * texture(alphaMap, vUV).a, 0.0, 1.0);
            if (extras[vItem].glass.z < 1.5 && alpha < extras[vItem].glass.w) discard;
            if (extras[vItem].glass.z > 1.5) {
                const vec3 eye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-viewPosition());
                gFront = dot(n, eye) >= 0.0;
                oScatterColour = vec4(1.0, 1.0, 1.0, 1.0 - alpha);
                const float index = max(extras[vItem].glass.y, 1.0);
                oNormal = vec4(gFront ? n : -n, gFront ? index : -index);
            }
        }
        if (scene.debug.x > 0.5) {
            const float screenAo = scene.effects.x > 0.5 ? texture(occlusionMap, gl_FragCoord.xy / scene.info.xy).r : 1.0;
            debugView(oColor.rgb, n, 1.0, screenAo, uvSpan);
        }
        return;
    }
    const vec3 p = viewPosition();
    const vec3 toEye = scene.info.w > 0.5 ? vec3(0.0, 0.0, 1.0) : normalize(-p);
    vec3 face = cross(dFdx(p), dFdy(p));   // the triangle's own normal, turned towards the eye
    if (dot(face, toEye) < 0.0) face = -face;
    gFace = dot(face, face) > 0.0 ? normalize(face) : toEye;
    const bool front = dot(n, face) >= 0.0;   // false: the inside of a surface is seen
    gFront = front;
    seeThrough = (physical && extras[vItem].glass.x > 0.0) || extras[vItem].glass.z > 1.5;
    if (dot(n, face) < 0.0) n = -n;        // two sided
    vec3 t, b;
    tangents(n, p, t, b);
    const float occlusion = scene.effects.x > 0.5 && !seeThrough ? texture(occlusionMap, gl_FragCoord.xy / scene.info.xy).r : 1.0;
    if (scene.contact.x > 0.5 && !seeThrough) gContact = texture(occlusionMap, gl_FragCoord.xy / scene.info.xy).gba;
    if (physical) {
        const vec2 dx = dFdx(vUV), dy = dFdy(vUV);
        const bool hasNormal = mod(flags, 2.0) > 0.5, invert = mod(flags, 4.0) > 1.5, hasHeight = flags > 3.5;
        const vec2 uv = hasHeight && pc.n2.w > 0.0 ? parallax(n, t, b, toEye, pc.n2.w, dx, dy) : vUV;
        const Extra extra = extras[vItem];
        // the pictures lie on the UVs by their tiling; where there are two layers the mask says which shows
        const vec2 uvA = uv * extra.tile.xy + extra.tile.zw, dxA = dx * extra.tile.xy, dyA = dy * extra.tile.xy;
        const vec2 uvB = uv * extra.tileB.xy + extra.tileB.zw, dxB = dx * extra.tileB.xy, dyB = dy * extra.tileB.xy;
        const float where = extra.layers.x > 0.5 ? textureGrad(maskMap, uv * extra.tileMask.xy + extra.tileMask.zw, dx * extra.tileMask.xy, dy * extra.tileMask.xy).r : 0.0;
        const vec3 surface = n;
        if (hasNormal) {
            vec3 m = textureGrad(normalMap, uvA, dxA, dyA).xyz * 2.0 - 1.0;
            m.xy *= sign(extra.tile.xy);   // a mirrored tiling leans the other way
            if (extra.layers.z > 0.5 && !(extra.coat.w > 0.0) && extra.coat.w > -4.5) {   // (else normalMapB holds a Bump node's slopes)
                vec3 above = textureGrad(normalMapB, uvB, dxB, dyB).xyz * 2.0 - 1.0;
                above.xy *= sign(extra.tileB.xy);
                m = mix(m, above, where);
            }
            m.xy *= extra.maps.y;
            n = tilt(n, t, b, m, invert);
        }
        if (extra.coat.w > 0.0) {   // a Cycles Bump node: its heights' slopes per UV, steepest at coat.w, over the normal map
            const float area = abs(dot(cross(dFdx(p), dFdy(p)), surface));
            if (area > 0.0 && dot(t, t) > 0.0 && dot(b, b) > 0.0) {
                const vec2 slope = (textureGrad(normalMapB, uv, dx, dy).xy * 2.0 - 1.0) * extra.coat.w * vec2(length(t), length(b)) / area;
                n = normalize(n - normalize(t) * slope.x - normalize(b) * slope.y);
            }
        }
        if (extra.coat.w < -4.5) {   // a Bevel or Set Normal node: a world direction a pixel in normalMapB
            const vec3 w = transpose(mat3(scene.inverseView)) * (textureGrad(normalMapB, uv, dx, dy).xyz * 2.0 - 1.0);
            if (dot(w, w) > 1e-6) n = normalize(gFront ? w : -w);   // (the picture holds the outside's direction)
        }
        vec4 baseTexel = textureGrad(baseMap, uvA, dxA, dyA);
        const float seen = abs(dot(n, toEye)), columns = extra.angleMore.y;
        if (extra.angle.x > 0.5) baseTexel = vec4(atAngle(extra.angle.x - 1.0, columns, uv, dx, dy, seen, true), 1.0);
        // vertex colours a Cycles node names come linear (bit 16): they blend between points as the render's do
        const bool linearColours = (int(extra.maps.z + 0.5) & 16) != 0;
        vec3 albedo = toLinear(clamp(baseTexel.rgb * pc.color.rgb * (linearColours ? vec3(1.0) : vColour.rgb), 0.0, 1.0));
        if (linearColours) albedo *= vColour.rgb;
        if (extra.layers.y > 0.5) albedo = mix(albedo, toLinear(clamp(textureGrad(baseMapB, uvB, dxB, dyB).rgb * pc.color.rgb, 0.0, 1.0)), where);
        vec4 alphaTexel = textureGrad(alphaMap, uvA, dxA, dyA);
        if (extra.angle.w > 0.5) alphaTexel = vec4(atAngle(extra.angle.w - 1.0, columns, uv, dx, dy, seen, false), 1.0);
        const bool greyAlpha = (int(extras[vItem].maps.z + 0.5) & 8) != 0;
        const float mode = extras[vItem].glass.z, alpha = clamp(extras[vItem].maps.w * (greyAlpha ? (alphaTexel.r + alphaTexel.g + alphaTexel.b) / 3.0 : alphaTexel.a), 0.0, 1.0);
        if (mode > 0.5 && mode < 1.5 && alpha < extras[vItem].glass.w) discard;   // alpha mask
        const bool blend = mode > 1.5;
        const int packedBits = int(extra.maps.z + 0.5) & 7;
        vec3 rough = textureGrad(roughnessMap, uvA, dxA, dyA).rgb;
        if (extra.layers.w > 0.5) rough = mix(rough, textureGrad(roughnessMapB, uvB, dxB, dyB).rgb, where);
        vec3 metal = textureGrad(metallicMap, uvA, dxA, dyA).rgb;
        if (extra.angle.y > 0.5) rough = atAngle(extra.angle.y - 1.0, columns, uv, dx, dy, seen, false);
        if (extra.angle.z > 0.5) metal = atAngle(extra.angle.z - 1.0, columns, uv, dx, dy, seen, false);
        vec3 glows = textureGrad(emissiveMap, uvA, dxA, dyA).rgb;
        if (extra.angleMore.x > 0.5) glows = atAngle(extra.angleMore.x - 1.0, columns, uv, dx, dy, seen, true);
        const float roughness = clamp(pc.n0.w * ((packedBits & 2) != 0 ? rough.g : rough.r), 0.045, 1.0);
        const float metallic = clamp(pc.n1.w * ((packedBits & 4) != 0 ? metal.b : metal.r), 0.0, 1.0);
        const float ao = mix(1.0, textureGrad(aoMap, uvA, dxA, dyA).r, extra.maps.x);
        const vec2 pictureSpan[2] = vec2[2](uvSpan[0] * extra.tile.xy, uvSpan[1] * extra.tile.xy);
        if (debugView(toScreen(albedo), n, roughness, ao * occlusion, pictureSpan)) return;
        const vec3 f0 = mix(0.04 * max(1.0 + extra.radius.w, 0.0) * max(1.0 - extra.shade.rgb, 0.0), albedo, metallic);
        gCoat = extra.coat.x; gCoatRough = extra.coat.y; gCoatTint = extra.coatTint.rgb;
        { const float c = (max(extra.coat.z, 1.0) - 1.0) / (max(extra.coat.z, 1.0) + 1.0); gCoatF0 = c * c; }
        gSheen = extra.sheen.x; gSheenRough = extra.sheen.y; gSheenTint = extra.sheenTint.rgb;
        gAniso = extra.sheen.z; gAnisoTurn = extra.sheen.w; gT = t;
        gSheenKind = int(extra.sheenTint.w + 0.5);
        gEdge = extra.edge.rgb; gDiffuseShare = extra.edge.w;
        gToon = extra.toon; gToonColour = albedo;
        gHair = extra.hair; gHairB = extra.hairB; gHairC = extra.hairC; gHairColour = gHair.x > 2.5 ? sqrt(albedo) : albedo; gStrand = gHairC.w > 0.5 || gHair.x < 2.5 ? b : t;   // (a mesh with a Principled Hair shader: Cycles takes its u direction)
        gBehind = extra.behind.rgb + albedo * extra.behind.w;
        vec3 diffuse, weight;
        vec3 colour = pbr(n, p, toEye, f0, roughness, metallic, ao, occlusion, diffuse, weight) + extra.emission.rgb * toLinear(glows);
        const float through = blend ? 1.0 - alpha : seeThrough ? clamp(extra.glass.x * (1.0 - metallic), 0.0, 1.0) : 0.0;
        if (blend) { colour *= alpha; weight *= alpha; }   // the light the surface gives off counts by its alpha, as does its diffuse light below
        const float amount = seeThrough ? 0.0 : clamp(extra.scatter.a, 0.0, 1.0);
        // Two meanings of the amount, as in Cycles. With a subsurface colour (Principled before Cycles 4): all of the diffuse
        // light scatters, over the radius times the amount, in a mix of the two colours. Without: that share of the light
        // scatters, over the radius as it is.
        const bool byShare = extra.scatter.r < 0.0;
        const vec3 inner = byShare ? albedo : mix(albedo, extra.scatter.rgb, amount);
        const vec3 radius = extra.radius.rgb * (byShare ? 1.0 : amount);
        const float under = byShare ? amount : 1.0;
        diffuse *= 1.0 - through;   // what goes through the surface does not scatter back from it
        if (amount > 0.0 && max(radius.r, max(radius.g, radius.b)) > 0.0) {
            // under the surface: the light is spread first (the scattering pass) and coloured where it comes out
            vec3 entering = diffuse;
            thinParts(n, p, radius, inner * (1.0 - metallic), metallic, occlusion, entering);
            entering *= under * 0.85;   // a random walk returns less than a matt surface of the colour (measured)
            colour += albedo * diffuse * (1.0 - under);
            oScatterLight = vec4(entering, 1.0);
            oScatterRadius = vec4(radius, 0.0);
            oScatterColour = vec4(inner * (1.0 - metallic), 0.0);
        } else colour += inner * diffuse;
        oColor = vec4(colour, 2.0);
        oReflect = vec4(weight, gMirrorRough);
        oNormal = vec4(n, 0.0);
        if (seeThrough) {   // for the last pass: the colour given to what is behind, how much comes through, which way
            oScatterColour = vec4(blend ? vec3(1.0) : albedo, through);
            oNormal.a = front ? max(extra.glass.y, 1.0) : -max(extra.glass.y, 1.0);
        }
        return;
    }
    // a plain material's transparency: cut out (mode 1) or mixed with what is behind by the last pass (2)
    const float alphaMode = extras[vItem].glass.z;
    const float alpha = alphaMode > 0.5 ? clamp(extras[vItem].maps.w * texture(alphaMap, vUV).a, 0.0, 1.0) : 1.0;
    if (alphaMode > 0.5 && alphaMode < 1.5 && alpha < extras[vItem].glass.w) discard;
    const float steepest = extras[vItem].coat.w;   // above 0: a Bumpmap shader's height slopes per UV; below: see under
    const vec3 unbumped = n;
    if (mode > 1.5 && (steepest == 0.0 || steepest < -2.5)) {
        const vec3 mapped = tilt(n, t, b, texture(normalMap, vUV).xyz * 2.0 - 1.0, mode > 2.5);
        n = steepest < 0.0 ? normalize(n + mapped) : mapped;   // (-3: the shader's bump input adds it)
        // -4: an image with its own Bump wired into that input: the renderer adds the picture's colour too
        if (steepest < -3.5) n = normalize(mapped + transpose(mat3(scene.inverseView)) * texture(normalMapB, vUV).rgb);
    }
    if (mode > 1.5 && steepest > 0.0) {   // made slopes in the world: a UV unit is `area / length(t)` long along u
        const float area = abs(dot(cross(dFdx(p), dFdy(p)), n));
        if (area > 0.0 && dot(t, t) > 0.0 && dot(b, b) > 0.0) {
            const vec2 slope = (texture(normalMap, vUV).xy * 2.0 - 1.0) * steepest * vec2(length(t), length(b)) / area;
            n = normalize(n - normalize(t) * slope.x - normalize(b) * slope.y);
        }
    }
    const bool asColour = steepest < 0.0 && steepest > -2.5;
    if (mode > 1.5 && asColour) {   // a picture in a bump port: its colour is a world direction (XSI's renderer)
        // -1: it is the normal; -2: it is added to the normal. Black as the normal: turned away, so no light (and no NaN).
        const vec3 d = transpose(mat3(scene.inverseView)) * texture(normalMap, vUV).rgb;
        n = normalize(steepest > -1.5 ? d - 1e-5 * unbumped : n + d);
    }
    // (such normals can point anywhere: the screen space effects keep the surface's own)
    oNormal = vec4(asColour || steepest < -3.5 ? unbumped : n, 0.0);
    // (a Phong exponent as a roughness: the usual match of Blinn-Phong to GGX)
    if (debugView(painted(paintUV, unbumped) * vColour.rgb, n, sqrt(2.0 / (exponent + 2.0)), occlusion, uvSpan)) return;
    vec3 light, shine = vec3(0.0);
    // the environment, when there is one, replaces the fixed ambient level
    const vec3 ambient = scene.environment.x > 0.5 ? toScreen(clamp(irradiance(n), 0.0, 1.0)) : vec3(kAmbient);
    const float direct = mix(1.0, occlusion, scene.sizes.w);
    const int count = int(scene.info.z);
    const bool bouncing = scene.trace.x > 0.5;
    if (count == 0 && scene.environment.x < 0.5) {   // headlight
        light = (bouncing ? bounced() * (0.25 / kAmbient) : vec3(0.25 * occlusion)) + vec3(0.75 * abs(n.z) * direct);
        shine = vec3(highlight(n, toEye, toEye, exponent));
    } else {
        if (scene.environment.x > 0.5 && scene.skyInfo.x > 0.5) light = toScreen(clamp(fromAround(n, occlusion, false), 0.0, 1.0));
        else light = !bouncing ? ambient * occlusion : scene.environment.x > 0.5 ? toScreen(clamp(bounced(), 0.0, 1.0)) : bounced();
        vec3 measured = vec3(0.0);   // physical lights are linear light: added up first, then made a screen colour
        const int near = lightsNear(gl_FragCoord.xy / scene.info.xy);
        for (int k = 0; k < near; ++k) {
            const int i = lightNear(k);
            float reach;
            const vec3 l = towardsLight(i, p, reach);
            if (reach <= 0.0) continue;
            const float shadow = dot(n, l) > 0.0 ? shadowAt(i, p, n) : 1.0;
            const Light lamp = lightAt(i);
            const vec3 arriving = lamp.color.rgb * (max(dot(n, l), 0.0) * reach * shadow * direct);
            if (lamp.shape.x > 0.5) measured += arriving; else light += arriving;
            shine += lamp.color.rgb * (highlight(n, l, toEye, exponent) * min(reach, 1.0) * shadow);
        }
        light += toScreen(clamp(measured, 0.0, 1.0));
    }
    // XSI's Reflectivity: that share of the surface's own light gives way to what it mirrors (added by the last pass)
    const vec3 mirrors = extras[vItem].coatTint.rgb * texture(metallicMap, vUV).rgb;
    oColor = vec4(painted(paintUV, unbumped) * vColour.rgb * light * (1.0 - mirrors) + specular * texture(specularMap, vUV).rgb * shine, 1.0);
    if (max(mirrors.r, max(mirrors.g, mirrors.b)) > 0.0) {
        oReflect = vec4(mirrors, extras[vItem].coatTint.a);
        oNormal = vec4(n, 0.0);
    }
    if (seeThrough) {
        oColor.rgb = clamp(oColor.rgb, 0.0, 1.0);
        oScatterColour = vec4(1.0, 1.0, 1.0, 1.0 - alpha);
        const float index = max(extras[vItem].glass.y, 1.0);
        oNormal = vec4(n, front ? index : -index);
    }
}

#ifdef LAYER
void main() {
    // the nearest see-through surface at a pixel is left to the last pass; of the others, one side of the items at a time
    if (gl_FragCoord.z <= textureLod(frontDepthMap, gl_FragCoord.xy / scene.info.xy, 0.0).r) discard;
    shadeSurface();
    if (gFront != (LAYER == 1)) discard;
    const float alpha = 1.0 - oScatterColour.a;
    if (alpha <= 0.001) discard;
    // (a PBR surface's light is linear and already counted by its alpha)
    if (scene.trace2.y > 1.5) {   // PBR surfaces among them: mixed as light, as a renderer does; else in screen colours, as XSI does
        oLayer = vec4(oColor.a < 1.5 ? toLinear(clamp(oColor.rgb, 0.0, 1.0)) * alpha : oColor.rgb * scene.exposure.x, alpha);
        return;
    }
    const vec3 shown = oColor.a < 1.5 ? clamp(oColor.rgb, 0.0, 1.0) : toScreen(filmic(oColor.rgb / alpha * scene.exposure.x));
    oLayer = vec4(shown * alpha, alpha);
}
#else
void main() { shadeSurface(); }
#endif
