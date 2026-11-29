// A Cycles render's view transform (AgX, Filmic, ...) as a table the viewport can look colours up in. The table is
// made by the OpenColorIO library and configuration that come with the renderer, so it is the same transform.
#pragma once
#include <string>
#include <vector>

// The table's axes are logarithmic: position = log2((light + kColourFloor) / kColourFloor) / log2((kColourTop +
// kColourFloor) / kColourFloor). shaders/fx_composite.frag has the same numbers.
constexpr int kColourTableSize = 65;
constexpr float kColourFloor = 1.0f / 1024.0f, kColourTop = 256.0f;

struct ColourView {
    int display, view, look;   // positions in the configuration's lists; look 0: none, i: the i-th look
    float gamma;               // applied after the view, as Cycles does
};

// kColourTableSize^3 colours made for the screen, red changing fastest, then green, then blue.
// library: OpenColorIO_2_3.dll; config: config.ocio. names gets "display / view / look".
bool BakeColourTable(const std::wstring& library, const std::wstring& config, const ColourView& view, std::vector<float>& rgb, std::string& names, std::string& err);
