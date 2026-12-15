#pragma once
#include <cstdint>
#include <memory>
#include <vector>

// The Sycles add-on's colour nodes (cycMixColor, cycMixRGB, cycMixFloat, cycBrightContrast, cycInvert,
// cycColorCurves and cycRGBCurves), worked out by the processor into one picture. The work is done on linear light, as Cycles does it,
// with its formulas.

// RGBA bytes, bottom row first.
struct MixPicture { int width = 0, height = 0; std::vector<uint8_t> rgba; };

enum class MixType { Mix, Add, Multiply, Screen, Overlay, Subtract, Divide, Difference, Darken, Lighten, Dodge, Burn, Hue, Saturation, Value, Color, SoftLight, LinearLight, Exclusion };

struct MixNode;

// What feeds an input: a node, else a picture, else a value.
struct MixInput {
    float value[3] = {0, 0, 0};                   // linear
    std::shared_ptr<const MixPicture> picture;
    bool srgb = false;                            // the picture holds screen colours
    bool alpha = false;                           // the picture's alpha is what is wired
    std::shared_ptr<const MixNode> node;
};

enum class MixKind { Mix, BrightContrast, Invert, Curves };

// Mix: factor, a, b. BrightContrast: a is the colour, factor the brightness, b the contrast. Invert and Curves: factor
// and the colour a.
struct MixNode {
    MixKind kind = MixKind::Mix;
    MixType type = MixType::Mix;
    bool clampFactor = true, clampResult = false;
    MixInput factor, a, b;
    // Curves: for red, green and blue, the curve's values at equal steps from `first` to `last`; beyond them it holds, or runs on straight
    std::vector<float> curve[3];
    float first = 0, last = 1;
    bool extrapolate = false;
};

// A colour counts by its brightness where a number is wanted.
float MixNumber(const float c[3]);

// The value of a Curves node's curve of one channel at `at`.
float CurveAt(const MixNode& n, int channel, float at);

// The value at a place of the texture (u to the right, v upwards, both 0 to 1).
void MixEvaluate(const MixInput& input, float u, float v, float out[3]);

// The size of the largest picture feeding the input; false when it is a plain value.
bool MixSize(const MixInput& input, int& width, int& height);

// The whole input as a picture, as screen colours (`srgb`) or as one number in each of red, green and blue.
void MixBake(const MixInput& input, bool srgb, int width, int height, std::vector<uint8_t>& rgba);
