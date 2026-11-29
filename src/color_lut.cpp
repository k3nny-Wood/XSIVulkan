#include "color_lut.h"
#include <windows.h>
#include <cmath>
#include <memory>

namespace {

// OpenColorIO is used through the functions its DLL exports (version 2.3, built with Microsoft's compiler), so
// neither its headers nor an import library are needed. A function returning a shared_ptr by value takes the place
// to put it as a hidden argument: the first one for a static function, the one after `this` for a member function.
using Ptr = std::shared_ptr<void>;
struct Ocio {
    void (*createFromFile)(Ptr*, const char*);
    void (*createViewTransform)(Ptr*);
    void (*createLookTransform)(Ptr*);
    void (*viewSource)(void*, const char*);
    void (*viewDisplay)(void*, const char*);
    void (*viewName)(void*, const char*);
    void (*lookSource)(void*, const char*);
    void (*lookTarget)(void*, const char*);
    void (*lookNames)(void*, const char*);
    const char* (*display)(const void*, int);
    int (*viewCount)(const void*, const char*);
    const char* (*view)(const void*, const char*, int);
    int (*lookCount)(const void*);
    const char* (*look)(const void*, int);
    void (*processor)(const void*, Ptr*, const Ptr&);
    void (*cpuProcessor)(const void*, Ptr*);
    void (*apply)(const void*, float*);
};

template <class F> bool Find(HMODULE dll, const char* name, F& out, std::string& err) {
    out = reinterpret_cast<F>(GetProcAddress(dll, name));
    if (!out) err = std::string("the colour library has no function ") + name;
    return out != nullptr;
}

bool Load(const std::wstring& library, Ocio& o, std::string& err) {
    HMODULE dll = GetModuleHandleW(L"OpenColorIO_2_3.dll");   // the renderer may have loaded it already
    if (!dll) dll = LoadLibraryExW(library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) { err = "the colour library could not be loaded"; return false; }
#define OCIO_NAME "@OpenColorIO_v2_3@@"
#define OCIO_MADE "?AV?$shared_ptr@"
    return Find(dll, "?CreateFromFile@Config" OCIO_NAME "SA?AV?$shared_ptr@$$CBVConfig@OpenColorIO_v2_3@@@std@@PEBD@Z", o.createFromFile, err) &&
           Find(dll, "?Create@DisplayViewTransform" OCIO_NAME "SA?AV?$shared_ptr@VDisplayViewTransform@OpenColorIO_v2_3@@@std@@XZ", o.createViewTransform, err) &&
           Find(dll, "?Create@LookTransform" OCIO_NAME "SA?AV?$shared_ptr@VLookTransform@OpenColorIO_v2_3@@@std@@XZ", o.createLookTransform, err) &&
           Find(dll, "?setSrc@DisplayViewTransform" OCIO_NAME "QEAAXPEBD@Z", o.viewSource, err) &&
           Find(dll, "?setDisplay@DisplayViewTransform" OCIO_NAME "QEAAXPEBD@Z", o.viewDisplay, err) &&
           Find(dll, "?setView@DisplayViewTransform" OCIO_NAME "QEAAXPEBD@Z", o.viewName, err) &&
           Find(dll, "?setSrc@LookTransform" OCIO_NAME "QEAAXPEBD@Z", o.lookSource, err) &&
           Find(dll, "?setDst@LookTransform" OCIO_NAME "QEAAXPEBD@Z", o.lookTarget, err) &&
           Find(dll, "?setLooks@LookTransform" OCIO_NAME "QEAAXPEBD@Z", o.lookNames, err) &&
           Find(dll, "?getDisplay@Config" OCIO_NAME "QEBAPEBDH@Z", o.display, err) &&
           Find(dll, "?getNumViews@Config" OCIO_NAME "QEBAHPEBD@Z", o.viewCount, err) &&
           Find(dll, "?getView@Config" OCIO_NAME "QEBAPEBDPEBDH@Z", o.view, err) &&
           Find(dll, "?getNumLooks@Config" OCIO_NAME "QEBAHXZ", o.lookCount, err) &&
           Find(dll, "?getLookNameByIndex@Config" OCIO_NAME "QEBAPEBDH@Z", o.look, err) &&
           Find(dll, "?getProcessor@Config" OCIO_NAME "QEBA?AV?$shared_ptr@$$CBVProcessor@OpenColorIO_v2_3@@@std@@AEBV?$shared_ptr@$$CBVTransform@OpenColorIO_v2_3@@@4@@Z", o.processor, err) &&
           Find(dll, "?getDefaultCPUProcessor@Processor" OCIO_NAME "QEBA?AV?$shared_ptr@$$CBVCPUProcessor@OpenColorIO_v2_3@@@std@@XZ", o.cpuProcessor, err) &&
           Find(dll, "?applyRGB@CPUProcessor" OCIO_NAME "QEBAXPEAM@Z", o.apply, err);
#undef OCIO_NAME
#undef OCIO_MADE
}

std::string Narrow(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n > 0 ? n - 1 : 0), 0);
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, &out[0], n, nullptr, nullptr);
    return out;
}

}  // namespace

bool BakeColourTable(const std::wstring& library, const std::wstring& config, const ColourView& view, std::vector<float>& rgb, std::string& names, std::string& err) {
    Ocio o{};
    if (!Load(library, o, err)) return false;
    try {
        Ptr c;
        o.createFromFile(&c, Narrow(config).c_str());
        if (!c) { err = "the colour configuration could not be read"; return false; }
        const char* source = "Linear Rec.709";   // the space Cycles renders in
        const char* display = o.display(c.get(), view.display);
        if (!display || !*display) display = o.display(c.get(), 0);
        const std::string displayName = display ? display : "";
        const int views = o.viewCount(c.get(), displayName.c_str());
        const char* chosen = o.view(c.get(), displayName.c_str(), view.view >= 0 && view.view < views ? view.view : 0);
        const std::string viewName = chosen ? chosen : "";
        std::string lookName;
        if (view.look > 0 && view.look <= o.lookCount(c.get())) { const char* l = o.look(c.get(), view.look - 1); lookName = l ? l : ""; }
        names = displayName + " / " + viewName + " / " + (lookName.empty() ? std::string("no look") : lookName);

        Ptr lookProcessor, lookCpu;
        if (!lookName.empty()) {
            Ptr t;
            o.createLookTransform(&t);
            o.lookSource(t.get(), source);
            o.lookTarget(t.get(), source);
            o.lookNames(t.get(), lookName.c_str());
            o.processor(c.get(), &lookProcessor, t);
            o.cpuProcessor(lookProcessor.get(), &lookCpu);
        }
        Ptr t, processor, cpu;
        o.createViewTransform(&t);
        o.viewSource(t.get(), source);
        o.viewDisplay(t.get(), displayName.c_str());
        o.viewName(t.get(), viewName.c_str());
        o.processor(c.get(), &processor, t);
        o.cpuProcessor(processor.get(), &cpu);

        const int n = kColourTableSize;
        float axis[kColourTableSize];
        const float span = std::log2((kColourTop + kColourFloor) / kColourFloor);
        for (int i = 0; i < n; ++i) axis[i] = kColourFloor * std::exp2(span * float(i) / float(n - 1)) - kColourFloor;
        const float power = 1.0f / (view.gamma > 0.001f ? view.gamma : 0.001f);
        rgb.resize(size_t(n) * n * n * 3);
        float* out = rgb.data();
        for (int b = 0; b < n; ++b)
            for (int g = 0; g < n; ++g)
                for (int r = 0; r < n; ++r, out += 3) {
                    float p[3] = {axis[r], axis[g], axis[b]};
                    if (lookCpu) o.apply(lookCpu.get(), p);
                    o.apply(cpu.get(), p);
                    for (int k = 0; k < 3; ++k) {
                        const float v = p[k] < 0.0f || p[k] != p[k] ? 0.0f : p[k] > 1.0f ? 1.0f : p[k];
                        out[k] = view.gamma == 1.0f ? v : std::pow(v, power);
                    }
                }
        return true;
    } catch (const std::exception& e) {
        err = std::string("colour library: ") + e.what();
    } catch (...) {
        err = "the colour library failed";
    }
    return false;
}
