// IES profiles: the numbers Cycles' parser makes of the files, and the lookups in the directions that are easy to know.
#include "ies.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

static int failures = 0;
static void Check(bool ok, const char* what) { if (!ok) { ++failures; std::printf("FAIL: %s\n", what); } }

int main(int argc, char** argv) {
    // a made-up type C file: 3 vertical angles 0, 45, 90; one horizontal angle; 100, 50, 0 candela, factor 1
    const std::string text =
        "IESNA:LM-63-2002\n[TEST] t\nTILT=NONE\n1 1000 1.0 3 1 1 2 0 0 0\n1.0 1.0 10\n0 45 90\n0\n100 50 0\n";
    IESFile ies;
    Check(ies.load(text), "a small type C file loads");
    const float k = 0.0706650768394f;
    Check(std::fabs(ies.lookupDirection(0, 0, -1) - 100 * k) < 1e-3f * 100 * k, "straight down is the first value");
    Check(ies.lookupDirection(0, 0, 1) == 0.0f, "straight up is dark (the file stops at 90 degrees)");
    const float s = std::sqrt(0.5f);
    Check(std::fabs(ies.lookupDirection(s, 0, -s) - 50 * k) < 0.02f * 50 * k, "45 degrees off the axis is the middle value");
    Check(std::fabs(ies.lookupDirection(0, s, -s) - ies.lookupDirection(s, 0, -s)) < 1e-4f, "one horizontal angle: the same all round");
    Check(!ies.load("not an ies file"), "a text that is no profile is refused");
    float out[8 * 4];
    ies.load(text);
    ies.bake(8, 4, 2.0f, out);
    Check(std::fabs(out[0] - 2.0f * ies.lookup(0.5f / 8 * 6.2831853f, 0.5f / 4 * 3.14159265f)) < 1e-4f, "bake is the lookup, scaled");
    for (int i = 1; i < argc; ++i) {   // files given: they all load and are brightest in front
        std::ifstream in(argv[i], std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        IESFile f;
        const bool ok = f.load(ss.str());
        std::printf("%s: %s, down %.3f, 45 deg %.3f, sideways %.3f\n", argv[i], ok ? "loads" : "REFUSED", ok ? f.lookupDirection(0, 0, -1) : 0.f, ok ? f.lookupDirection(s, 0, -s) : 0.f, ok ? f.lookupDirection(1, 0, -0.001f) : 0.f);
        Check(ok, "a given file loads");
    }
    if (failures) { std::printf("%d failures\n", failures); return 1; }
    std::printf("ies tests passed\n");
    return 0;
}
