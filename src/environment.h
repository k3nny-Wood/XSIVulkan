// HDR environment lighting: reads a Radiance .hdr panorama and prepares what the shader needs from it.
// The panorama is latitude-longitude with Y up, the first row at the top.
#pragma once
#include <string>
#include <vector>

struct EnvironmentLevel { int width = 0, height = 0; std::vector<float> rgb; };   // 3 floats per pixel, linear light

struct EnvironmentData {
    float diffuse[9][3] = {};   // spherical harmonics: evaluated for a normal they give irradiance / pi
    EnvironmentLevel background;   // the panorama itself, at most 4096 wide
    std::vector<EnvironmentLevel> specular;   // mip chain, each level blurred for a rougher surface (0 = mirror, last = 1)
    // For shadows cast by the sky: its bright parts (suns, lamps, windows) as lights from one direction each, and the
    // diffuse light of what is left. A sky without such parts has none, and `rest` is then `diffuse`.
    std::vector<float> lamps;     // 8 floats each: direction in the panorama, angular radius, irradiance / pi, 0
    float rest[9][3] = {};
    float lampThreshold = 0.0f;   // the luminance above which the sky counts as bright
};

// Reads the values as sRGB, those above 1 too: what Sycles does to a picture whose Color Space is "color", .hdr files
// included.
void AsSrgbPicture(EnvironmentLevel& image);

bool LoadHdr(const std::wstring& path, EnvironmentLevel& image, std::string& err);
// `lamps`: how many lights the bright parts become at most.
void PrepareEnvironment(const EnvironmentLevel& image, EnvironmentData& out, int lamps = 32);
// The same for one colour all around (quick enough to follow a colour being dragged).
void ConstantEnvironment(const float rgb[3], EnvironmentData& out);
