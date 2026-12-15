#include "color_mix.h"
#include <algorithm>
#include <cmath>
#include <thread>

namespace {

float Clamp(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
float ToLinear(float c) { return c < 0.04045f ? (c < 0 ? 0 : c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float ToScreen(float c) { return c < 0.0031308f ? (c < 0 ? 0 : c * 12.92f) : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

struct Tables {
    float linear[256];
    uint8_t screen[65537];   // by value * 65536
    Tables() {
        for (int i = 0; i < 256; ++i) linear[i] = ToLinear(i / 255.0f);
        for (int i = 0; i <= 65536; ++i) screen[i] = uint8_t(Clamp(ToScreen(i / 65536.0f)) * 255.0f + 0.5f);
    }
};
const Tables& T() { static const Tables tables; return tables; }

void ToHsv(const float c[3], float hsv[3]) {
    const float high = (std::max)({c[0], c[1], c[2]}), low = (std::min)({c[0], c[1], c[2]}), range = high - low;
    float h = 0, s = high != 0 ? range / high : 0;
    if (s != 0) {
        const float r = (high - c[0]) / range, g = (high - c[1]) / range, b = (high - c[2]) / range;
        h = c[0] == high ? b - g : c[1] == high ? 2.0f + r - b : 4.0f + g - r;
        h /= 6.0f;
        if (h < 0) h += 1.0f;
    }
    hsv[0] = h; hsv[1] = s; hsv[2] = high;
}

void ToRgb(const float hsv[3], float c[3]) {
    float h = hsv[0];
    const float s = hsv[1], v = hsv[2];
    if (s == 0) { c[0] = c[1] = c[2] = v; return; }
    if (h == 1.0f) h = 0;
    h *= 6.0f;
    const float i = std::floor(h), f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    const float r[6][3] = {{v, t, p}, {q, v, p}, {p, v, t}, {p, q, v}, {t, p, v}, {v, p, q}};
    const int k = (std::max)((std::min)(int(i), 5), 0);
    c[0] = r[k][0]; c[1] = r[k][1]; c[2] = r[k][2];
}

void Blend(MixType type, float t, const float a[3], const float b[3], float out[3]) {
    const float tm = 1.0f - t;
    if (type == MixType::Hue || type == MixType::Saturation || type == MixType::Value || type == MixType::Color) {
        float ha[3], hb[3], made[3];
        ToHsv(a, ha); ToHsv(b, hb);
        for (int i = 0; i < 3; ++i) out[i] = a[i];
        if (type == MixType::Value) { ha[2] = tm * ha[2] + t * hb[2]; ToRgb(ha, out); }
        else if (type == MixType::Saturation) { if (ha[1] != 0) { ha[1] = tm * ha[1] + t * hb[1]; ToRgb(ha, out); } }
        else if (hb[1] != 0) {
            ha[0] = hb[0];
            if (type == MixType::Color) ha[1] = hb[1];
            ToRgb(ha, made);
            for (int i = 0; i < 3; ++i) out[i] = tm * a[i] + t * made[i];
        }
        return;
    }
    for (int i = 0; i < 3; ++i) {
        const float x = a[i], y = b[i];
        float r = x;
        switch (type) {
        case MixType::Mix: r = tm * x + t * y; break;
        case MixType::Add: r = x + t * y; break;
        case MixType::Multiply: r = x * (tm + t * y); break;
        case MixType::Screen: r = 1 - (tm + t * (1 - y)) * (1 - x); break;
        case MixType::Overlay: r = x < 0.5f ? x * (tm + 2 * t * y) : 1 - (tm + 2 * t * (1 - y)) * (1 - x); break;
        case MixType::Subtract: r = x - t * y; break;
        case MixType::Divide: r = y != 0 ? tm * x + t * x / y : x; break;
        case MixType::Difference: r = tm * x + t * std::fabs(x - y); break;
        case MixType::Exclusion: r = (std::max)(tm * x + t * (x + y - 2 * x * y), 0.0f); break;
        case MixType::Darken: r = tm * x + t * (std::min)(x, y); break;
        case MixType::Lighten: r = tm * x + t * (std::max)(x, y); break;
        case MixType::Dodge:
            if (x != 0) { const float d = 1 - t * y; r = d <= 0 ? 1 : (std::min)(x / d, 1.0f); }
            break;
        case MixType::Burn: {
            const float d = tm + t * y;
            r = d <= 0 ? 0 : Clamp(1 - (1 - x) / d);
            break;
        }
        case MixType::SoftLight: r = tm * x + t * ((1 - x) * y * x + x * (1 - (1 - y) * (1 - x))); break;
        case MixType::LinearLight: r = y > 0.5f ? x + t * (2 * (y - 0.5f)) : x + t * (2 * y - 1); break;
        default: break;
        }
        out[i] = r;
    }
}

float Lookup(const MixNode& n, int channel, float at) {
    const std::vector<float>& curve = n.curve[channel];
    const int size = int(curve.size());
    float f = (at - n.first) / (n.last - n.first);
    if (!(f == f)) f = 0;
    if ((f < 0 || f > 1) && n.extrapolate) {
        const float end = f < 0 ? curve[0] : curve[size - 1], step = end - (f < 0 ? curve[1] : curve[size - 2]);
        return end + step * (f < 0 ? -f : f - 1) * (size - 1);
    }
    f = Clamp(f) * (size - 1);
    const int i = (std::min)(int(f), size - 1);
    const float part = f - i;
    return part > 0 && i + 1 < size ? (1 - part) * curve[i] + part * curve[i + 1] : curve[i];
}

void Sample(const MixInput& in, float u, float v, float out[3]) {
    const MixPicture& p = *in.picture;
    const float x = u * p.width - 0.5f, y = v * p.height - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y), ax = x - fx, ay = y - fy;
    out[0] = out[1] = out[2] = 0;
    for (int k = 0; k < 4; ++k) {
        const float weight = ((k & 1) ? ax : 1 - ax) * ((k & 2) ? ay : 1 - ay);
        if (weight <= 0.0005f) continue;   // a picture of the output's size is read at its own pixels
        int px = int(fx) + (k & 1), py = int(fy) + (k >> 1);
        px = (px % p.width + p.width) % p.width;   // textures repeat
        py = (py % p.height + p.height) % p.height;
        const uint8_t* c = &p.rgba[(size_t(py) * p.width + px) * 4];
        if (in.alpha) { for (int i = 0; i < 3; ++i) out[i] += weight * c[3] / 255.0f; }
        else for (int i = 0; i < 3; ++i) out[i] += weight * (in.srgb ? T().linear[c[i]] : c[i] / 255.0f);
    }
}

}  // namespace

float CurveAt(const MixNode& n, int channel, float at) { return Lookup(n, channel, at); }

float MixNumber(const float c[3]) { return c[0] == c[1] && c[1] == c[2] ? c[0] : 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

void MixEvaluate(const MixInput& input, float u, float v, float out[3]) {
    if (input.node) {
        const MixNode& n = *input.node;
        float factor[3], a[3], b[3];
        MixEvaluate(n.factor, u, v, factor);
        MixEvaluate(n.a, u, v, a);
        MixEvaluate(n.b, u, v, b);
        float t = MixNumber(factor);
        if (n.kind == MixKind::BrightContrast) {
            const float contrast = MixNumber(b), scale = 1 + contrast, shift = t - contrast * 0.5f;
            for (int i = 0; i < 3; ++i) out[i] = (std::max)(scale * a[i] + shift, 0.0f);
        } else if (n.kind == MixKind::Invert) {
            for (int i = 0; i < 3; ++i) out[i] = (1 - t) * a[i] + t * (1 - a[i]);
        } else if (n.kind == MixKind::Curves) {
            for (int i = 0; i < 3; ++i) out[i] = n.curve[i].size() < 2 || n.last <= n.first ? a[i] : (1 - t) * a[i] + t * Lookup(n, i, a[i]);
        } else {
            if (n.clampFactor) t = Clamp(t);
            Blend(n.type, t, a, b, out);
            if (n.clampResult) for (int i = 0; i < 3; ++i) out[i] = Clamp(out[i]);
        }
    } else if (input.picture) Sample(input, u, v, out);
    else for (int i = 0; i < 3; ++i) out[i] = input.value[i];
}

bool MixSize(const MixInput& input, int& width, int& height) {
    if (input.node) {
        bool any = false;
        for (const MixInput* in : {&input.node->factor, &input.node->a, &input.node->b}) any = MixSize(*in, width, height) || any;
        return any;
    }
    if (!input.picture) return false;
    width = (std::max)(width, input.picture->width);
    height = (std::max)(height, input.picture->height);
    return true;
}

void MixBake(const MixInput& input, bool srgb, int width, int height, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(width) * height * 4, 255);
    T();   // made before the threads
    auto rows = [&](int first, int step) {
        for (int y = first; y < height; y += step) {
            uint8_t* out = &rgba[size_t(y) * width * 4];
            for (int x = 0; x < width; ++x, out += 4) {
                float c[3];
                MixEvaluate(input, (x + 0.5f) / width, (y + 0.5f) / height, c);
                if (!srgb) c[0] = c[1] = c[2] = MixNumber(c);
                for (int i = 0; i < 3; ++i) out[i] = srgb ? T().screen[int(Clamp(c[i]) * 65536.0f + 0.5f)] : uint8_t(Clamp(c[i]) * 255.0f + 0.5f);
            }
        }
    };
    const int count = width * height < 65536 ? 1 : int((std::max)((std::min)(std::thread::hardware_concurrency(), 32u), 1u));
    std::vector<std::thread> threads;
    for (int i = 1; i < count; ++i) threads.emplace_back(rows, i, count);
    rows(0, count);
    for (std::thread& t : threads) t.join();
}
