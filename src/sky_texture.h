// The Cycles Sky Texture node on the CPU: Preetham, Hosek-Wilkie and Nishita (single and multiple scattering), after
// kernel/svm/sky.h and the node's precompute in scene/shader_nodes.cpp. The atmosphere code is Blender's own (third_party/sky).
#pragma once
#include <vector>

namespace skytex {

struct Params {
    int type = 3;                       // 0 Preetham, 1 Hosek-Wilkie, 2 single scattering, 3 multiple scattering
    float sunDirection[3] = {0, 0, 1};  // Preetham and Hosek-Wilkie, in the sky's own frame (Z up)
    float turbidity = 2.2f, groundAlbedo = 0.3f;
    bool sunDisc = true;
    float sunSize = 0.009512f;          // angular diameter, radians
    float sunIntensity = 1.0f;
    float sunElevation = 0.2617994f, sunRotation = 0.0f;   // radians
    float altitude = 0.0f, air = 1.0f, dust = 1.0f, ozone = 1.0f;
};

class Sky {
public:
    explicit Sky(const Params& p);
    // The colour (linear, Rec. 709) seen in direction `dir` of the sky's frame (Z up); it need not be normalised.
    void Eval(const float dir[3], float rgb[3]) const;
private:
    Params p_;
    float theta_ = 0, phi_ = 0, radiance_[3] = {}, config_[3][9] = {};   // Preetham and Hosek-Wilkie
    float bottom_[3] = {}, top_[3] = {}, earth_ = 0;                      // Nishita: the sun's two ends, the horizon's depression
    std::vector<float> table_;                                            // Nishita: a 512x256 table of sky colour, 3 floats a pixel
};

}  // namespace skytex
