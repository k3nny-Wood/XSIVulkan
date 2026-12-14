#include "xsi_shaders.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace {

HMODULE Library() {
    static HMODULE library = [] {
        HMODULE found = GetModuleHandleW(L"sibase.dll");
        if (found) return found;
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);   // ...\Application\bin\XSI.exe
        std::wstring folder(path);
        folder = folder.substr(0, folder.find_last_of(L"\\/") + 1);
        return LoadLibraryExW((folder + L"nt-x86-64\\sibase.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    }();
    return library;
}

using Shader = int (*)(float* out, void* state, const void* parameters);

// (on its own: a function with __try may hold nothing that has to be destroyed)
bool Guarded(Shader shader, float* out, void* state, const void* parameters) {
    __try {
        shader(out, state, parameters);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// Where a shader finds things in the renderer's state (mental ray 3.12, x64).
constexpr size_t kStateNormal = 0xD0, kStateOptions = 0x138;
struct State {
    alignas(16) uint8_t bytes[8192] = {}, options[4096] = {}, other[16384] = {};
    State() { void* at = options; std::memcpy(bytes + kStateOptions, &at, sizeof at); }
};

// The mixer of eight asks the renderer how many colours it has. The mixer of two has the same settings (a base, then seven
// times colour, mode, weight, alpha and in use) and does not: it lays one layer after the other onto what is there.
XsiGraph EightMix(std::vector<XsiParameter> all) {
    auto named = [&](const std::string& name) -> const XsiParameter* {
        for (const XsiParameter& p : all) if (p.name == name) return &p;
        return nullptr;
    };
    const XsiParameter* base = named("base_color");
    if (!base) return {};
    XsiGraph mixed = base->source ? base->source : XsiGraph([value = *base](float, float, float rgba[4]) { std::memcpy(rgba, value.value, sizeof value.value); });
    const XsiParameter* size = named("mixersize");   // the colours that count, the base among them (measured)
    const int layers = size ? (std::min)(int(size->value[0]) - 1, 7) : 7;
    for (int layer = 1; layer <= layers; ++layer) {
        const XsiParameter* inuse = named("inuse" + std::to_string(layer));
        if (!inuse || inuse->value[0] < 0.5f) continue;
        std::vector<XsiParameter> one = all;   // the same settings, this layer in the first place
        for (XsiParameter& p : one) {
            if (p.name == "mixersize") p.value[0] = 2.0f;
            else if (p.name == "base_color") p.source = mixed;
            else
                for (const char* part : {"color", "mode", "weight", "alpha", "inuse"})
                    if (p.name == part + std::string("1")) {
                        const XsiParameter* from = named(part + std::to_string(layer));
                        if (from) { std::memcpy(p.value, from->value, sizeof p.value); p.source = from->source; }
                    }
        }
        const XsiGraph next = XsiNodeGraph("sib_color_2mix", std::move(one));
        if (!next) return {};
        mixed = next;
    }
    return mixed;
}

} // namespace

bool XsiShadersAvailable() {
    static const bool available = GetProcAddress(GetModuleHandleW(nullptr), "mi_noise_3d") && Library();
    return available;
}

bool XsiCall(const char* function, const void* parameters, float out[8], const float* normal, bool full) {
    const HMODULE library = Library();
    const Shader shader = library ? reinterpret_cast<Shader>(GetProcAddress(library, function)) : nullptr;
    if (!shader) return false;
    static thread_local std::unique_ptr<State> plain, filled;
    std::unique_ptr<State>& state = full ? filled : plain;
    if (!state) {
        state = std::make_unique<State>();
        if (full)
            for (size_t at = 0; at < 0x400; at += 8)
                if (at != kStateOptions) { void* other = state->other; std::memcpy(state->bytes + at, &other, sizeof other); }
    }
    if (!full) {
        const float none[3] = {0, 0, 0};
        std::memcpy(state->bytes + kStateNormal, normal ? normal : none, sizeof none);
    }
    for (int k = 0; k < 8; ++k) out[k] = std::numeric_limits<float>::quiet_NaN();
    return Guarded(shader, out, state->bytes, parameters);
}

XsiGraph XsiNodeGraph(const std::string& program, std::vector<XsiParameter> parameters) {
    if (program == "sib_color_8mix") return EightMix(std::move(parameters));
    const std::string function = program;
    if (program == "sib_color_passthrough") {
        for (const XsiParameter& p : parameters)
            if (p.name == "input") {
                if (p.source) return p.source;
                XsiParameter kept = p;
                return [kept](float, float, float rgba[4]) { std::memcpy(rgba, kept.value, sizeof kept.value); };
            }
        return {};
    }
    const char* known[] = {"sib_color_2mix", "sib_color_math_basic", "sib_color_math_unary", "sib_color_math_exponent", "sib_color_correction",
        "sib_color_invert", "sib_color_hls_adjust", "sib_color_exposure_gamma", "sib_color_gain", "sib_color_bias", "sib_color_balance",
        "sib_scalar_to_color", "sib_scalar_math_basic", "sib_scalar_math_unary", "sib_scalar_math_exponent", "sib_scalar_invert",
        "sib_color_combine", "sib_color_smoothrange", "sib_color_switch", "sib_color_X_color", "sib_color_X_scalar", "sib_color_mix_color",
        "sib_color_to_vector", "sib_vector_to_color"};
    bool can = false;
    for (const char* name : known) can = can || function == name;
    if (!can || !XsiShadersAvailable()) return {};
    const bool full = function == "sib_color_hls_adjust";
    return [function, parameters = std::move(parameters), full](float u, float v, float rgba[4]) {
        float block[512];
        size_t used = 0;
        for (const XsiParameter& p : parameters) {
            if (used + p.words > 512) break;
            float value[4] = {p.value[0], p.value[1], p.value[2], p.value[3]};
            if (p.source) p.source(u, v, value);
            for (int k = 0; k < p.words; ++k) {
                if (p.whole) { const int32_t n = p.source ? int32_t(value[0] > 0.5f) : int32_t(value[0]); std::memcpy(&block[used++], &n, 4); }
                else block[used++] = value[k];
            }
        }
        float out[8];
        if (!XsiCall(function.c_str(), block, out, nullptr, full) || std::isnan(out[0])) { rgba[0] = rgba[1] = rgba[2] = 0.0f; rgba[3] = 1.0f; return; }
        if (std::isnan(out[1])) { rgba[0] = rgba[1] = rgba[2] = out[0]; rgba[3] = 1.0f; return; }   // a number
        rgba[0] = out[0]; rgba[1] = out[1]; rgba[2] = out[2]; rgba[3] = std::isnan(out[3]) ? 1.0f : out[3];
    };
}
