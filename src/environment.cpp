#include "environment.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

const float kPi = 3.14159265358979f;
const int kBaseWidth = 512, kBaseHeight = 256, kLevels = 6, kSamples = 96;

bool ReadLine(FILE* f, std::string& line) {
    line.clear();
    for (int c = fgetc(f); c != EOF; c = fgetc(f)) {
        if (c == '\n') return true;
        if (line.size() < 4096) line += char(c);
    }
    return false;
}

// one scanline of RGBE pixels, run-length encoded per channel ("new" format) or plain
bool ReadScanline(FILE* f, std::vector<unsigned char>& rgbe, int width) {
    unsigned char head[4];
    if (fread(head, 1, 4, f) != 4) return false;
    if (width < 8 || width > 32767 || head[0] != 2 || head[1] != 2 || (head[2] & 0x80)) {   // plain pixels
        std::memcpy(rgbe.data(), head, 4);
        return fread(rgbe.data() + 4, 1, size_t(width - 1) * 4, f) == size_t(width - 1) * 4;
    }
    if (((head[2] << 8) | head[3]) != width) return false;
    for (int channel = 0; channel < 4; ++channel) {
        for (int x = 0; x < width;) {
            const int code = fgetc(f);
            if (code == EOF) return false;
            const int count = code > 128 ? code - 128 : code;
            if (count == 0 || x + count > width) return false;
            if (code > 128) {
                const int value = fgetc(f);
                if (value == EOF) return false;
                for (int i = 0; i < count; ++i) rgbe[size_t(x++) * 4 + channel] = (unsigned char)value;
            } else {
                for (int i = 0; i < count; ++i) {
                    const int value = fgetc(f);
                    if (value == EOF) return false;
                    rgbe[size_t(x++) * 4 + channel] = (unsigned char)value;
                }
            }
        }
    }
    return true;
}

// area average of the source over each destination pixel
EnvironmentLevel Resize(const EnvironmentLevel& in, int width, int height) {
    EnvironmentLevel out{width, height, std::vector<float>(size_t(width) * height * 3, 0.0f)};
    for (int y = 0; y < height; ++y) {
        const int y0 = int((long long)y * in.height / height), y1 = (std::max)(y0 + 1, int((long long)(y + 1) * in.height / height));
        for (int x = 0; x < width; ++x) {
            const int x0 = int((long long)x * in.width / width), x1 = (std::max)(x0 + 1, int((long long)(x + 1) * in.width / width));
            float sum[3] = {0, 0, 0};
            for (int j = y0; j < y1; ++j)
                for (int i = x0; i < x1; ++i)
                    for (int k = 0; k < 3; ++k) sum[k] += in.rgb[(size_t(j) * in.width + i) * 3 + k];
            for (int k = 0; k < 3; ++k) out.rgb[(size_t(y) * width + x) * 3 + k] = sum[k] / float((x1 - x0) * (y1 - y0));
        }
    }
    return out;
}

void Direction(float u, float v, float d[3]) {
    const float phi = (u - 0.5f) * 2.0f * kPi, theta = v * kPi, s = std::sin(theta);
    d[0] = s * std::sin(phi); d[1] = std::cos(theta); d[2] = -s * std::cos(phi);
}

// bilinear lookup in a level; wraps around, clamps at the poles
void Sample(const EnvironmentLevel& l, const float d[3], float out[3]) {
    const float u = std::atan2(d[0], -d[2]) / (2.0f * kPi) + 0.5f, v = std::acos((std::max)(-1.0f, (std::min)(1.0f, d[1]))) / kPi;
    const float x = u * l.width - 0.5f, y = (std::max)(0.0f, (std::min)(float(l.height - 1), v * l.height - 0.5f));
    const int x0 = int(std::floor(x)), y0 = int(y), y1 = (std::min)(y0 + 1, l.height - 1);
    const float fx = x - x0, fy = y - y0;
    const int a = ((x0 % l.width) + l.width) % l.width, b = (a + 1) % l.width;
    for (int k = 0; k < 3; ++k) {
        const float top = l.rgb[(size_t(y0) * l.width + a) * 3 + k] * (1 - fx) + l.rgb[(size_t(y0) * l.width + b) * 3 + k] * fx;
        const float bottom = l.rgb[(size_t(y1) * l.width + a) * 3 + k] * (1 - fx) + l.rgb[(size_t(y1) * l.width + b) * 3 + k] * fx;
        out[k] = top * (1 - fy) + bottom * fy;
    }
}

void Basis(const float d[3], float y[9]) {
    const float x = d[0], u = d[1], z = d[2];
    y[0] = 0.282095f; y[1] = 0.488603f * u; y[2] = 0.488603f * z; y[3] = 0.488603f * x;
    y[4] = 1.092548f * x * u; y[5] = 1.092548f * u * z; y[6] = 0.315392f * (3.0f * z * z - 1.0f);
    y[7] = 1.092548f * x * z; y[8] = 0.546274f * (x * x - u * u);
}

}  // namespace

bool LoadHdr(const std::wstring& path, EnvironmentLevel& image, std::string& err) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) { err = "the file cannot be opened"; return false; }
    auto fail = [&](const char* why) { err = why; fclose(f); return false; };
    std::string line;
    if (!ReadLine(f, line) || line.compare(0, 2, "#?") != 0) return fail("not a Radiance .hdr file");
    bool rgbe = false;
    while (ReadLine(f, line) && !line.empty() && line != "\r") if (line.find("32-bit_rle_rgbe") != std::string::npos) rgbe = true;
    if (!rgbe) return fail("only the 32-bit_rle_rgbe format is read");
    int width = 0, height = 0;
    if (!ReadLine(f, line) || sscanf_s(line.c_str(), "-Y %d +X %d", &height, &width) != 2) return fail("only the usual -Y +X orientation is read");
    if (width < 2 || height < 2 || width > 16384 || height > 8192) return fail("unsupported size");
    image.width = width; image.height = height;
    image.rgb.assign(size_t(width) * height * 3, 0.0f);
    std::vector<unsigned char> row(size_t(width) * 4);
    for (int y = 0; y < height; ++y) {
        if (!ReadScanline(f, row, width)) return fail("the pixel data is damaged or cut short");
        for (int x = 0; x < width; ++x) {
            const unsigned char* p = &row[size_t(x) * 4];
            if (!p[3]) continue;
            const float scale = std::ldexp(1.0f, int(p[3]) - 136);
            for (int k = 0; k < 3; ++k) image.rgb[(size_t(y) * width + x) * 3 + k] = (std::min)(p[k] * scale, 60000.0f);
        }
    }
    fclose(f);
    return true;
}

void ConstantEnvironment(const float rgb[3], EnvironmentData& out) {
    out = EnvironmentData{};
    auto filled = [&](int w, int h) {
        EnvironmentLevel l{w, h, std::vector<float>(size_t(w) * h * 3)};
        for (size_t i = 0; i < l.rgb.size(); ++i) l.rgb[i] = rgb[i % 3];
        return l;
    };
    out.background = filled(4, 2);
    for (int level = 0; level < kLevels; ++level) out.specular.push_back(filled(kBaseWidth >> level, kBaseHeight >> level));
    for (int k = 0; k < 3; ++k) out.diffuse[0][k] = rgb[k] / 0.282095f;   // the constant harmonic alone
}

void PrepareEnvironment(const EnvironmentLevel& image, EnvironmentData& out) {
    out = EnvironmentData{};
    out.background = image.width > 4096 ? Resize(image, 4096, (std::max)(1, int((long long)image.height * 4096 / image.width))) : image;
    // plain downsampled copies of the panorama: the source the blurred levels are gathered from
    std::vector<EnvironmentLevel> source;
    source.push_back(Resize(image, kBaseWidth, kBaseHeight));
    while (source.back().height > 4) source.push_back(Resize(source.back(), source.back().width / 2, source.back().height / 2));

    // diffuse light: the panorama projected on spherical harmonics, then convolved with the cosine lobe
    const EnvironmentLevel& small = source[(std::min)(size_t(2), source.size() - 1)];
    double total = 0, sum[9][3] = {};
    for (int y = 0; y < small.height; ++y) {
        const double weight = std::sin(kPi * (y + 0.5) / small.height);
        for (int x = 0; x < small.width; ++x) {
            float d[3], basis[9];
            Direction((x + 0.5f) / small.width, (y + 0.5f) / small.height, d);
            Basis(d, basis);
            total += weight;
            for (int i = 0; i < 9; ++i) for (int k = 0; k < 3; ++k) sum[i][k] += weight * basis[i] * small.rgb[(size_t(y) * small.width + x) * 3 + k];
        }
    }
    for (int i = 0; i < 9; ++i) {
        const double lobe = i == 0 ? 1.0 : i < 4 ? 2.0 / 3.0 : 0.25;   // A_l / pi
        for (int k = 0; k < 3; ++k) out.diffuse[i][k] = float(sum[i][k] * 4.0 * kPi / total * lobe);
    }

    // specular light: level 0 as it is, each further level the GGX-weighted average for a growing roughness
    out.specular.push_back(source[0]);
    for (int level = 1; level < kLevels; ++level) {
        const int w = kBaseWidth >> level, h = kBaseHeight >> level;
        const float roughness = float(level) / float(kLevels - 1), a = roughness * roughness;
        EnvironmentLevel l{w, h, std::vector<float>(size_t(w) * h * 3, 0.0f)};
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float n[3];
                Direction((x + 0.5f) / w, (y + 0.5f) / h, n);
                float t[3] = {std::fabs(n[1]) < 0.99f ? n[2] : 0.0f, std::fabs(n[1]) < 0.99f ? 0.0f : -n[2], std::fabs(n[1]) < 0.99f ? -n[0] : n[1]};
                const float len = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                for (float& v : t) v /= len;
                const float b[3] = {n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0]};
                float acc[3] = {0, 0, 0}, weights = 0;
                for (int s = 0; s < kSamples; ++s) {
                    unsigned bits = unsigned(s);   // Hammersley point set
                    bits = (bits << 16) | (bits >> 16); bits = ((bits & 0x55555555u) << 1) | ((bits & 0xAAAAAAAAu) >> 1);
                    bits = ((bits & 0x33333333u) << 2) | ((bits & 0xCCCCCCCCu) >> 2); bits = ((bits & 0x0F0F0F0Fu) << 4) | ((bits & 0xF0F0F0F0u) >> 4);
                    bits = ((bits & 0x00FF00FFu) << 8) | ((bits & 0xFF00FF00u) >> 8);
                    const float u1 = (s + 0.5f) / kSamples, u2 = float(bits) * 2.3283064365386963e-10f;
                    const float cosT = std::sqrt((1.0f - u2) / (1.0f + (a * a - 1.0f) * u2)), sinT = std::sqrt((std::max)(0.0f, 1.0f - cosT * cosT));
                    const float hv[3] = {sinT * std::cos(2.0f * kPi * u1), sinT * std::sin(2.0f * kPi * u1), cosT};
                    float half[3], l3[3];
                    for (int k = 0; k < 3; ++k) half[k] = t[k] * hv[0] + b[k] * hv[1] + n[k] * hv[2];
                    const float nh = cosT;
                    for (int k = 0; k < 3; ++k) l3[k] = 2.0f * nh * half[k] - n[k];
                    const float nl = n[0] * l3[0] + n[1] * l3[1] + n[2] * l3[2];
                    if (nl <= 0.0f) continue;
                    // a sample that stands for a wide solid angle reads a blurrier copy, so small bright spots do not speckle
                    const float d = (nh * nh * (a * a - 1.0f) + 1.0f), pdf = a * a / (kPi * d * d) * 0.25f;
                    const float solid = 1.0f / (kSamples * pdf + 1e-6f), texel = 4.0f * kPi / (kBaseWidth * kBaseHeight);
                    int from = int(0.5f * std::log2((std::max)(solid / texel, 1.0f)) + 0.5f);
                    from = (std::min)(from, int(source.size()) - 1);
                    float c[3];
                    Sample(source[size_t(from)], l3, c);
                    for (int k = 0; k < 3; ++k) acc[k] += c[k] * nl;
                    weights += nl;
                }
                for (int k = 0; k < 3; ++k) l.rgb[(size_t(y) * w + x) * 3 + k] = weights > 0 ? acc[k] / weights : 0.0f;
            }
        }
        out.specular.push_back(std::move(l));
    }
}
