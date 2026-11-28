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
};

bool LoadHdr(const std::wstring& path, EnvironmentLevel& image, std::string& err);
void PrepareEnvironment(const EnvironmentLevel& image, EnvironmentData& out);
// The same for one colour all around (quick enough to follow a colour being dragged).
void ConstantEnvironment(const float rgb[3], EnvironmentData& out);
