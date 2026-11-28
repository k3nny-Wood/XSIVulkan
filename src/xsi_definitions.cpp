// What the add-on defines inside Softimage: the "Vulkan PBR" Render Tree node and the environment settings property.
// (Registered in plugin.cpp.)
#include <windows.h>
#include <xsi_application.h>
#include <xsi_color4f.h>
#include <xsi_context.h>
#include <xsi_customproperty.h>
#include <xsi_decl.h>
#include <xsi_factory.h>
#include <xsi_model.h>
#include <xsi_parameter.h>
#include <xsi_ppgitem.h>
#include <xsi_ppglayout.h>
#include <xsi_property.h>
#include <xsi_shaderdef.h>
#include <xsi_shaderparamdef.h>
#include <xsi_shaderparamdefcontainer.h>
#include <xsi_shaderparamdefoptions.h>
#include <xsi_status.h>
#include "scene_timing.h"
#include <initializer_list>

#define PLUGIN_EXPORT extern "C" __declspec(dllexport)

using namespace XSI;

namespace {

CRef Options(const wchar_t* label, bool texturable) {
    const CRef ref = Application().GetFactory().CreateShaderParamDefOptions();
    ShaderParamDefOptions options(ref);
    options.SetLongName(label);
    options.SetTexturable(texturable);
    return ref;
}

void Colour(ShaderParamDefContainer& inputs, const wchar_t* name, const wchar_t* label, float r, float g, float b) {
    const CRef ref = Options(label, true);
    ShaderParamDefOptions(ref).SetDefaultValue(CValue(MATH::CColor4f(r, g, b, 1.0f)));
    inputs.AddParamDef(name, siShaderDataTypeColor4, ref);
}

void Number(ShaderParamDefContainer& inputs, const wchar_t* name, const wchar_t* label, double value, double top) {
    const CRef ref = Options(label, true);
    ShaderParamDefOptions options(ref);
    options.SetDefaultValue(CValue(value));
    options.SetSoftLimit(CValue(0.0), CValue(top));
    inputs.AddParamDef(name, siShaderDataTypeScalar, ref);
}

// Adds a property of the add-on to the scene root if it is not there yet, and opens it.
CStatus OpenRootProperty(const wchar_t* type) {
    Application application;
    Model root = application.GetActiveSceneRoot();
    CRef found = root.GetProperties().GetItem(type);
    if (!found.IsValid()) {
        Property made;
        if (root.AddProperty(type, false, type, made) != CStatus::OK) { Report("the settings property could not be added\n", true); return CStatus::Fail; }
        found = made.GetRef();
    }
    CValueArray arguments(1);
    arguments[0] = CValue(found);
    CValue result;
    application.ExecuteCommand(L"InspectObj", arguments, result);
    return CStatus::OK;
}

}  // namespace

// ---- the Render Tree node. Viewport only: there is no renderer definition yet (Cycles is to come). ----
PLUGIN_EXPORT CStatus XsiVulkanViewport_XsiVkPBR_1_0_DefineInfo(const CRef& in_context) {
    Context context(in_context);
    context.PutAttribute(L"Category", CValue(L"XsiVulkan"));
    context.PutAttribute(L"DisplayName", CValue(L"Vulkan PBR"));
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVulkanViewport_XsiVkPBR_1_0_Define(const CRef& in_context) {
    Context context(in_context);
    ShaderDef definition(context.GetAttribute(L"Definition"));
    definition.AddShaderFamily(siShaderFamilySurfaceMat, true);
    ShaderParamDefContainer inputs = definition.GetInputParamDefs();
    Colour(inputs, L"albedo", L"Albedo", 0.8f, 0.8f, 0.8f);
    Number(inputs, L"roughness", L"Roughness", 0.5, 1.0);
    Number(inputs, L"metallic", L"Metallic", 0.0, 1.0);
    Colour(inputs, L"normal_map", L"Normal map", 0.5f, 0.5f, 1.0f);
    const CRef flip = Options(L"Flip normal green", false);
    ShaderParamDefOptions(flip).SetDefaultValue(CValue(false));
    inputs.AddParamDef(L"flip_green", siShaderDataTypeBoolean, flip);
    Colour(inputs, L"ao_map", L"Ambient occlusion", 1.0f, 1.0f, 1.0f);
    Colour(inputs, L"height_map", L"Displacement (height)", 1.0f, 1.0f, 1.0f);
    Number(inputs, L"height_depth", L"Displacement depth", 0.03, 0.15);
    ShaderParamDefContainer outputs = definition.GetOutputParamDefs();
    outputs.AddParamDef(L"out", siShaderDataTypeColor4, Options(L"Surface", false));
    return CStatus::OK;
}

// ---- environment settings, kept on the scene root and saved with the scene ----
PLUGIN_EXPORT CStatus XsiVkEnvironment_Define(CRef& in_context) {
    Context context(in_context);
    CustomProperty property(context.GetSource());
    Parameter p;
    property.AddParameter(L"File", CValue::siString, siPersistable, L"HDR file", L"A Radiance .hdr panorama", L"", p);
    property.AddParameter(L"Intensity", CValue::siDouble, siPersistable | siAnimatable, L"Intensity", L"", 1.0, 0.0, 100.0, 0.0, 5.0, p);
    property.AddParameter(L"Rotation", CValue::siDouble, siPersistable | siAnimatable, L"Rotation", L"Degrees about Y", 0.0, -360.0, 360.0, 0.0, 360.0, p);
    property.AddParameter(L"Exposure", CValue::siDouble, siPersistable | siAnimatable, L"Exposure (PBR)", L"Stops", 0.0, -20.0, 20.0, -5.0, 5.0, p);
    property.AddParameter(L"ShowBackground", CValue::siBool, siPersistable | siAnimatable, L"Show background", L"Perspective views", true, p);
    property.AddParameter(L"BackgroundBlur", CValue::siDouble, siPersistable | siAnimatable, L"Background blur", L"", 0.0, 0.0, 1.0, 0.0, 1.0, p);
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkEnvironment_DefineLayout(CRef& in_context) {
    Context context(in_context);
    PPGLayout layout = context.GetSource();
    layout.Clear();
    layout.AddGroup(L"HDR environment");
    PPGItem file = layout.AddItem(L"File", L"HDR file", siControlFilePath);
    file.PutAttribute(siUIFileFilter, L"Radiance HDR (*.hdr)|*.hdr|All files (*.*)|*.*||");
    layout.AddItem(L"Intensity");
    layout.AddItem(L"Rotation");
    layout.AddItem(L"Exposure");
    layout.AddItem(L"ShowBackground", L"Show background");
    layout.AddItem(L"BackgroundBlur", L"Background blur");
    layout.EndGroup();
    return CStatus::OK;
}

// ---- effect settings, kept on the scene root and saved with the scene ----
PLUGIN_EXPORT CStatus XsiVkEffects_Define(CRef& in_context) {
    Context context(in_context);
    CustomProperty property(context.GetSource());
    Parameter p;
    const int saved = siPersistable | siAnimatable;
    auto flag = [&](const wchar_t* name, const wchar_t* label, bool value) { property.AddParameter(name, CValue::siBool, saved, label, L"", value, p); };
    auto real = [&](const wchar_t* name, const wchar_t* label, double value, double low, double high) { property.AddParameter(name, CValue::siDouble, saved, label, L"", value, low, high, low, high, p); };
    auto whole = [&](const wchar_t* name, const wchar_t* label, LONG value, LONG low, LONG high) { property.AddParameter(name, CValue::siInt4, saved, label, L"", value, low, high, low, high, p); };
    flag(L"Shadows", L"Shadows", true);
    whole(L"ShadowLights", L"Lights casting shadows", 3, 0, 8);
    real(L"ShadowSoftness", L"Softness", 2.0, 0.0, 16.0);
    real(L"ShadowStrength", L"Strength", 1.0, 0.0, 1.0);
    flag(L"GroundShadow", L"Ground shadow", false);
    real(L"GroundHeight", L"Ground height", 0.0, -100.0, 100.0);
    flag(L"AO", L"Ambient occlusion", true);
    real(L"AORadius", L"Radius (share of scene)", 0.05, 0.001, 0.5);
    real(L"AOStrength", L"Strength", 1.0, 0.0, 3.0);
    real(L"AODirect", L"Effect on direct light", 0.4, 0.0, 1.0);
    flag(L"BounceLight", L"Ray traced bounce light", true);
    whole(L"BounceRays", L"Rays per pixel", 8, 1, 64);
    real(L"BounceStrength", L"Strength", 1.0, 0.0, 4.0);
    flag(L"RayReflections", L"Ray traced reflections", true);
    whole(L"ReflectionRays", L"Rays per rough pixel", 4, 1, 32);
    flag(L"ScreenReflections", L"Screen space reflections", true);
    flag(L"Refraction", L"Refraction", true);
    flag(L"RayRefraction", L"Ray traced refraction", true);
    whole(L"RefractionRays", L"Rays per rough pixel", 4, 1, 16);
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkEffects_DefineLayout(CRef& in_context) {
    Context context(in_context);
    PPGLayout layout = context.GetSource();
    layout.Clear();
    auto group = [&](const wchar_t* title, std::initializer_list<const wchar_t*> names) {
        layout.AddGroup(title);
        for (const wchar_t* name : names) layout.AddItem(name);
        layout.EndGroup();
    };
    group(L"Shadows", {L"Shadows", L"ShadowLights", L"ShadowSoftness", L"ShadowStrength", L"GroundShadow", L"GroundHeight"});
    group(L"Ambient occlusion", {L"AO", L"AORadius", L"AOStrength", L"AODirect"});
    group(L"Bounce light (ray traced)", {L"BounceLight", L"BounceRays", L"BounceStrength"});
    group(L"Reflections (PBR materials)", {L"RayReflections", L"ReflectionRays", L"ScreenReflections"});
    group(L"Refraction (glass, transmission)", {L"Refraction", L"RayRefraction", L"RefractionRays"});
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkEffectsSettings_Init(CRef&) { return CStatus::OK; }
PLUGIN_EXPORT CStatus XsiVkEffectsSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkEffects"); }

PLUGIN_EXPORT CStatus XsiVkEnvironmentSettings_Init(CRef&) { return CStatus::OK; }

PLUGIN_EXPORT CStatus XsiVkEnvironmentSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkEnvironment"); }
