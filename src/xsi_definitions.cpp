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
#include "scene_mirror.h"
#include "scene_timing.h"
#include <xsi_plugin.h>
#include <xsi_ppgeventcontext.h>
#include <cwchar>
#include <string>
#include <initializer_list>
#include <utility>
#include <vector>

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

// A number that is only set, not wired: a hard range, and the same as the soft one.
void Plain(ShaderParamDefContainer& inputs, const wchar_t* name, const wchar_t* label, double value, double low, double high) {
    const CRef ref = Options(label, false);
    ShaderParamDefOptions options(ref);
    options.SetDefaultValue(CValue(value));
    options.SetHardLimit(CValue(low), CValue(high));
    options.SetSoftLimit(CValue(low), CValue(high));
    inputs.AddParamDef(name, siShaderDataTypeScalar, ref);
}

// Adds a property of the add-on to the scene root if it is not there yet, and opens it. A property made before the
// setting `newest` existed (a scene saved with an older version) is made again, keeping its values.
CStatus OpenRootProperty(const wchar_t* type, const wchar_t* newest = nullptr) {
    Application application;
    Model root = application.GetActiveSceneRoot();
    CRef found = root.GetProperties().GetItem(type);
    std::vector<std::pair<CString, CValue>> kept;
    if (found.IsValid() && newest) {
        const CustomProperty old(found);
        if (!Parameter(old.GetParameters().GetItem(newest)).IsValid()) {
            const CParameterRefArray& parameters = old.GetParameters();
            for (LONG i = 0; i < parameters.GetCount(); ++i) { const Parameter one(parameters[i]); kept.push_back({one.GetScriptName(), one.GetValue()}); }
            CValueArray arguments(1);
            arguments[0] = CValue(old.GetFullName());
            CValue result;
            application.ExecuteCommand(L"DeleteObj", arguments, result);
            found = CRef();
        }
    }
    if (!found.IsValid()) {
        Property made;
        if (root.AddProperty(type, false, type, made) != CStatus::OK) { Report("the settings property could not be added\n", true); return CStatus::Fail; }
        found = made.GetRef();
        for (const auto& value : kept) { Parameter one(made.GetParameters().GetItem(value.first)); if (one.IsValid()) one.PutValue(value.second); }
    }
    CValueArray arguments(1);
    arguments[0] = CValue(found);
    CValue result;
    application.ExecuteCommand(L"InspectObj", arguments, result);
    return CStatus::OK;
}

// ---- the page and the Cycles background (Sycles add-on) kept the same ----
// Makes the scene's Cycles Background (creating one if there is none) show the page's file at its intensity and turn:
// cycEnvironmentTexture -> cycBackground -> the object's material, with texture coordinate and mapping nodes for a turn.
const wchar_t* const kBackgroundScript = LR"vbs(
Function VkProgram(vkShader, vkPart)
    VkProgram = False
    If Not vkShader Is Nothing Then VkProgram = InStr(1, vkShader.ProgID, vkPart, 1) > 0
End Function

Function VkFeeding(vkShader, vkPort)
    Set VkFeeding = Nothing
    Set vkParam = vkShader.Parameters(vkPort)
    Set vkSource = vkParam.Source
    If Not vkSource Is Nothing Then Set VkFeeding = vkSource.Parent
End Function

Sub VkSync()
    Set vkRoot = Application.ActiveProject.ActiveScene.Root
    Set vkObject = Nothing
    For Each vkChild In vkRoot.FindChildren("*", "", "", True)
        If vkChild.Type = "cyclesBackground" Then
            If Application.GetValue(vkChild.FullName & ".visibility.rendvis") Then Set vkObject = vkChild
        End If
    Next
    If vkObject Is Nothing Then
        If vkFile = "" Then Exit Sub
        Set vkObject = Application.GetPrim("cyclesBackground", "cyclesBackground", vkRoot)
    End If

    Set vkSurface = Nothing
    Set vkMaterial = vkObject.Material
    Set vkSource = vkMaterial.Parameters("surface").Source
    If Not vkSource Is Nothing Then Set vkSurface = vkSource.Parent
    If Not VkProgram(vkSurface, "CyclesBackground") Then
        Set vkMaterial = vkObject.AddMaterial("Phong")
        vkPath = vkMaterial.FullName
        Set vkSurface = Application.CreateShaderFromProgID("CyclesShadersPlugin.CyclesBackground.1.0", vkPath, "cycBackground")
        Application.SIConnectShaderToCnxPoint vkSurface.FullName & ".outBackground", vkPath & ".surface", False
        Application.DisconnectAndDeleteOrUnnestShaders vkPath & ".Phong", vkPath
    End If
    vkPath = vkMaterial.FullName
    Application.SetValue vkSurface.FullName & ".Strength", vkStrength

    Set vkTexture = VkFeeding(vkSurface, "Color")
    If Not VkProgram(vkTexture, "CyclesEnvironmentTexture") Then
        If vkFile = "" Then Exit Sub
        Set vkTexture = Application.CreateShaderFromProgID("CyclesShadersPlugin.CyclesEnvironmentTexture.1.0", vkPath, "cycEnvironmentTexture")
        Application.SIConnectShaderToCnxPoint vkTexture.FullName & ".outColor", vkSurface.FullName & ".Color", False
        vkNewImage = True
    End If
    If vkNewImage And vkFile <> "" Then
        Set vkMade = Application.SICreateImageClip2(vkFile)
        Application.SIConnectShaderToCnxPoint vkMade(0).FullName, vkTexture.FullName & ".image", False
        ' A panorama of light holds linear values: left at "color", Sycles reads them as sRGB and lights far brighter.
        ' Chosen when the picture changes only, so that a choice made on the node afterwards stays.
        vkSpace = "color"
        vkEnding = LCase(Right(vkFile, 4))
        If vkEnding = ".hdr" Or vkEnding = ".exr" Then vkSpace = "none"
        Application.SetValue vkTexture.FullName & ".ColorSpace", vkSpace
    End If

    Set vkMapping = VkFeeding(vkTexture, "Vector")
    If Not VkProgram(vkMapping, "CyclesMapping") Then
        If vkRotation = 0 Then Exit Sub
        Set vkCoordinates = Application.CreateShaderFromProgID("CyclesShadersPlugin.CyclesTextureCoordinate.1.0", vkPath, "cycTextureCoordinate")
        Set vkMapping = Application.CreateShaderFromProgID("CyclesShadersPlugin.CyclesMapping.1.0", vkPath, "cycMapping")
        Application.SIConnectShaderToCnxPoint vkCoordinates.FullName & ".outGenerated", vkMapping.FullName & ".Vector", False
        Application.SIConnectShaderToCnxPoint vkMapping.FullName & ".outVector", vkTexture.FullName & ".Vector", False
    End If
    If Application.GetValue(vkMapping.FullName & ".Type") = "Texture" Then vkRotation = -vkRotation
    Application.SetValue vkMapping.FullName & ".RotationY", vkRotation
End Sub

VkSync
)vbs";

bool HasSycles() {
    const CRefArray plugins = Application().GetPlugins();
    for (LONG i = 0; i < plugins.GetCount(); ++i)
        if (Plugin(plugins[i]).GetName() == L"CyclesShadersPlugin") return true;
    return false;
}

CStatus SyncBackground() {
    const Property settings(Application().GetActiveSceneRoot().GetProperties().GetItem(L"XsiVkEnvironment"));
    if (!settings.IsValid() || !HasSycles()) return CStatus::OK;
    std::wstring file = CString(settings.GetParameterValue(L"File")).GetWideString();
    const double strength = double(settings.GetParameterValue(L"Intensity")), rotation = double(settings.GetParameterValue(L"Rotation"));
    std::wstring shown;
    double shownStrength = 0, shownRotation = 0;
    const bool there = MirrorBackgroundValues(shown, shownStrength, shownRotation);
    std::wstring quoted;
    for (wchar_t c : file) { quoted += c; if (c == L'"') quoted += c; }
    wchar_t numbers[160];
    swprintf_s(numbers, L"vkStrength = %.9g\nvkRotation = %.9g\nvkNewImage = %ls\n", strength, rotation, !there || shown != file ? L"True" : L"False");
    const std::wstring script = L"vkFile = \"" + quoted + L"\"\n" + numbers + kBackgroundScript;
    const CStatus st = Application().ExecuteScriptCode(CString(script.c_str()), L"VBScript");
    if (st != CStatus::OK) Report("the Cycles background could not be updated from the environment page\n", true);
    return st;
}

// Puts the scene's Cycles background on the page, so that the page shows what is rendered.
void ReadBackground(CustomProperty& property) {
    std::wstring file;
    double strength = 0, rotation = 0;
    if (!MirrorBackgroundValues(file, strength, rotation)) return;
    property.PutParameterValue(L"File", CString(file.c_str()));
    property.PutParameterValue(L"Intensity", strength);
    property.PutParameterValue(L"Rotation", rotation);
}

}  // namespace

PLUGIN_EXPORT CStatus XsiVkEnvironment_PPGEvent(CRef& in_context) {
    PPGEventContext context(in_context);
    if (context.GetEventID() == PPGEventContext::siOnInit) {
        const CRefArray inspected = context.GetInspectedObjects();
        for (LONG i = 0; i < inspected.GetCount(); ++i) { CustomProperty property(inspected[i]); if (property.IsValid()) ReadBackground(property); }
    } else if (context.GetEventID() == PPGEventContext::siParameterChange) {
        const Parameter changed(context.GetSource());
        const CString name = changed.GetScriptName();
        if (name == L"File" || name == L"Intensity" || name == L"Rotation") SyncBackground();
    }
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkSyncBackground_Init(CRef&) { return CStatus::OK; }
PLUGIN_EXPORT CStatus XsiVkSyncBackground_Execute(CRef&) { return SyncBackground(); }

namespace {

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
    {   // glTF's baseColorFactor, which multiplies a picture on Albedo (black: none)
        const CRef tintRef = Options(L"Albedo tint (multiplies a picture; black: none)", false);
        ShaderParamDefOptions(tintRef).SetDefaultValue(CValue(MATH::CColor4f(1.0f, 1.0f, 1.0f, 1.0f)));
        inputs.AddParamDef(L"albedo_tint", siShaderDataTypeColor4, tintRef);
    }
    Number(inputs, L"roughness", L"Roughness", 0.5, 1.0);
    Number(inputs, L"metallic", L"Metallic", 0.0, 1.0);
    Colour(inputs, L"normal_map", L"Normal map", 0.5f, 0.5f, 1.0f);
    const CRef flip = Options(L"Flip normal green", false);
    ShaderParamDefOptions(flip).SetDefaultValue(CValue(false));
    inputs.AddParamDef(L"flip_green", siShaderDataTypeBoolean, flip);
    Colour(inputs, L"ao_map", L"Ambient occlusion", 1.0f, 1.0f, 1.0f);
    Colour(inputs, L"height_map", L"Displacement (height)", 1.0f, 1.0f, 1.0f);
    Number(inputs, L"height_depth", L"Displacement depth", 0.03, 0.15);
    // glTF 2.0 (names as in the glTF specification, and its KHR_materials_* extensions). Added after the older inputs, so
    // that nodes saved with them load as before.
    Colour(inputs, L"emissive", L"Emissive", 0.0f, 0.0f, 0.0f);
    Plain(inputs, L"emissive_strength", L"Emissive strength (KHR_materials_emissive_strength)", 1.0, 0.0, 100.0);
    Colour(inputs, L"orm_map", L"Packed map: occlusion (R), roughness (G), metallic (B)", 1.0f, 1.0f, 1.0f);
    Plain(inputs, L"ao_strength", L"Occlusion strength", 1.0, 0.0, 1.0);
    Plain(inputs, L"normal_scale", L"Normal scale", 1.0, 0.0, 4.0);
    Plain(inputs, L"ior", L"IOR (KHR_materials_ior)", 1.5, 1.0, 3.0);
    Plain(inputs, L"specular", L"Specular (KHR_materials_specular)", 1.0, 0.0, 1.0);
    const CRef tint = Options(L"Specular color", false);
    ShaderParamDefOptions(tint).SetDefaultValue(CValue(MATH::CColor4f(1.0f, 1.0f, 1.0f, 1.0f)));
    inputs.AddParamDef(L"specular_color", siShaderDataTypeColor4, tint);
    Plain(inputs, L"transmission", L"Transmission (KHR_materials_transmission)", 0.0, 0.0, 1.0);
    // glTF alphaMode: 0 OPAQUE, 1 MASK, 2 BLEND; the alpha is the albedo picture's alpha times Opacity
    Plain(inputs, L"alpha_mode", L"Alpha mode (0 opaque, 1 mask, 2 blend)", 0.0, 0.0, 2.0);
    Plain(inputs, L"opacity", L"Opacity (base colour alpha factor)", 1.0, 0.0, 1.0);
    Plain(inputs, L"alpha_cutoff", L"Alpha cutoff (mask)", 0.5, 0.0, 1.0);
    // layers on the base (Principled BSDF's Coat, Sheen and Anisotropic; glTF's KHR_materials_clearcoat, _sheen and _anisotropy)
    Plain(inputs, L"coat", L"Clearcoat (KHR_materials_clearcoat)", 0.0, 0.0, 1.0);
    Plain(inputs, L"coat_roughness", L"Clearcoat roughness", 0.03, 0.0, 1.0);
    Plain(inputs, L"coat_ior", L"Clearcoat IOR", 1.5, 1.0, 3.0);
    {
        const CRef tintRef = Options(L"Clearcoat tint (black: none)", false);
        ShaderParamDefOptions(tintRef).SetDefaultValue(CValue(MATH::CColor4f(1.0f, 1.0f, 1.0f, 1.0f)));
        inputs.AddParamDef(L"coat_tint", siShaderDataTypeColor4, tintRef);
        const CRef sheenRef = Options(L"Sheen colour (KHR_materials_sheen)", false);
        ShaderParamDefOptions(sheenRef).SetDefaultValue(CValue(MATH::CColor4f(1.0f, 1.0f, 1.0f, 1.0f)));
        inputs.AddParamDef(L"sheen_color", siShaderDataTypeColor4, sheenRef);
    }
    Plain(inputs, L"sheen", L"Sheen", 0.0, 0.0, 1.0);
    Plain(inputs, L"sheen_roughness", L"Sheen roughness", 0.5, 0.0, 1.0);
    Plain(inputs, L"anisotropy", L"Anisotropy (KHR_materials_anisotropy)", 0.0, 0.0, 1.0);
    Plain(inputs, L"anisotropy_rotation", L"Anisotropy rotation (turns)", 0.0, 0.0, 1.0);
    // true displacement in the viewport: the mesh is split and its points moved, instead of the parallax effect
    Plain(inputs, L"displacement_mode", L"Displacement (0 parallax, 1 true: depth in object units)", 0.0, 0.0, 1.0);
    Plain(inputs, L"height_midlevel", L"Height that does not move (true displacement)", 0.5, 0.0, 1.0);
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
    flag(L"MatchCycles", L"Match Cycles render", true);
    flag(L"Refine", L"Refine when still", true);
    whole(L"RefineSamples", L"Frames averaged", 64, 4, 256);
    flag(L"TemporalAA", L"Temporal anti-aliasing", true);
    flag(L"LightCulling", L"Light culling", true);
    real(L"LightCutoff", L"Left out below (share of white)", 0.001, 0.0001, 0.05);
    flag(L"Shadows", L"Shadows", true);
    whole(L"ShadowLights", L"Lights casting shadows (maps: 8 at most)", 3, 0, 64);
    real(L"ShadowSoftness", L"Softness", 2.0, 0.0, 16.0);
    real(L"ShadowStrength", L"Strength", 1.0, 0.0, 1.0);
    flag(L"RayShadows", L"Shadows by rays instead of shadow maps", false);
    whole(L"RayShadowRays", L"Rays to each light per pixel", 1, 1, 16);
    real(L"RayShadowSize", L"Size of lights without one (degrees)", 2.0, 0.0, 20.0);
    flag(L"GroundShadow", L"Ground shadow", false);
    real(L"GroundHeight", L"Ground height", 0.0, -100.0, 100.0);
    flag(L"AO", L"Ambient occlusion", true);
    real(L"AORadius", L"Radius (share of scene)", 0.05, 0.001, 0.5);
    real(L"AOStrength", L"Strength", 1.0, 0.0, 3.0);
    real(L"AODirect", L"Effect on direct light", 0.4, 0.0, 1.0);
    flag(L"BounceLight", L"Ray traced bounce light", true);
    whole(L"BounceRays", L"Rays per pixel", 8, 1, 64);
    real(L"BounceStrength", L"Strength", 1.0, 0.0, 4.0);
    flag(L"BounceDenoise", L"Denoise (settles it and the HDR's shadows while the view moves)", true);
    flag(L"SkyShadows", L"Shadows from the HDR", true);
    whole(L"SkyShadowLights", L"Lights made of its bright parts", 32, 8, 64);
    flag(L"RayReflections", L"Ray traced reflections", true);
    whole(L"ReflectionRays", L"Rays per rough pixel", 4, 1, 32);
    flag(L"SmoothReflections", L"Smooth rough reflections", true);
    flag(L"HalfReflections", L"Rough reflections at half resolution (faster)", true);
    flag(L"ScreenReflections", L"Screen space reflections", true);
    flag(L"Refraction", L"Refraction", true);
    flag(L"RayRefraction", L"Ray traced refraction", true);
    whole(L"RefractionRays", L"Rays per rough pixel", 4, 1, 16);
    flag(L"VertexColours", L"Show vertex colours (Color At Vertices)", true);
    flag(L"Volumes", L"Show volumes (Cycles Principled Volume)", true);
    whole(L"VolumeSteps", L"Steps along each ray (more: smoother, slower)", 40, 8, 128);
    whole(L"VolumeResolution", L"Density grid cells along the longest side", 64, 16, 128);
    whole(L"ProceduralResolution", L"Side of the pictures painted from procedural nodes (pixels)", 1024, 128, 4096);
    flag(L"Instancing", L"Draw ICE instances together (GPU instancing)", true);
    flag(L"Displacement", L"True displacement", true);
    whole(L"DisplacementTriangles", L"Most triangles a mesh (thousands)", 1000, 10, 8000);
    flag(L"ContactShadows", L"Contact shadows (small ones, from the screen)", true);
    whole(L"DebugView", L"Debug view", 0, 0, 6);   // interop.h: DebugView
    whole(L"ColourPrecision", L"Colour precision", 1, 0, 4);   // interop.h: ViewFrame::colourPrecision (1 automatic)
    // (the "lower quality while the view moves" settings were removed: the view could fail with them; a scene saved
    // with them keeps the three parameters, which nothing reads and the layout does not show)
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
    layout.AddGroup(L"Debug view: what the surfaces are made of, unlit (lighting, rays, volumes and post effects are left out)");
    CValueArray views(14);
    const wchar_t* names[7] = {L"Off (the lit picture)", L"Albedo", L"Normals (world space)", L"Roughness", L"Ambient occlusion (map x screen)", L"UV checker", L"Texel density (green 1:1, blue stretched, red finer)"};
    for (LONG i = 0; i < 7; ++i) { views[2 * i] = names[i]; views[2 * i + 1] = i; }
    layout.AddEnumControl(L"DebugView", views, L"Show", siControlCombo);
    layout.EndGroup();
    group(L"Cycles renderer: its lights, world, exposure and view transform", {L"MatchCycles"});
    group(L"Still views: frames are averaged while nothing changes, which clears grain and smooths edges", {L"Refine", L"RefineSamples"});
    group(L"Moving views: each frame is shifted by a part of a pixel and blended with the ones before, which smooths edges (FXAA is left out)", {L"TemporalAA"});
    group(L"Many lights (more than 16): each pixel takes only those that may reach its part of the screen", {L"LightCulling", L"LightCutoff"});
    group(L"Shadows", {L"Shadows", L"ShadowLights", L"ShadowSoftness", L"ShadowStrength", L"ContactShadows", L"GroundShadow", L"GroundHeight"});
    group(L"Shadows by rays (where the graphics card has ray tracing): soft by the size of each light; area lights by their shape", {L"RayShadows", L"RayShadowRays", L"RayShadowSize"});
    group(L"Ambient occlusion", {L"AO", L"AORadius", L"AOStrength", L"AODirect"});
    group(L"Bounce light (ray traced)", {L"BounceLight", L"BounceRays", L"BounceStrength", L"BounceDenoise"});
    group(L"Shadows from the HDR (ray traced)", {L"SkyShadows", L"SkyShadowLights"});
    group(L"Reflections", {L"RayReflections", L"ReflectionRays", L"SmoothReflections", L"HalfReflections", L"ScreenReflections"});
    group(L"Refraction (glass, transmission)", {L"Refraction", L"RayRefraction", L"RefractionRays"});
    group(L"Vertex colours (multiply the surface colour; not on displaced meshes)", {L"VertexColours"});
    group(L"Volumes (a mesh whose material has a Principled Volume; display only)", {L"Volumes", L"VolumeSteps", L"VolumeResolution"});
    group(L"Procedural materials (noise, wear, masks): painted onto each object's UVs; more pixels: sharper, slower to change (2048: about 2 s a change)", {L"ProceduralResolution"});
    group(L"ICE instances (off: each instance is drawn on its own, without motion blur)", {L"Instancing"});
    group(L"True displacement (Cycles Displacement node, or the PBR node set to it)", {L"Displacement", L"DisplacementTriangles"});
    layout.AddGroup(L"Picture handed to Softimage's view: finer than 8 bits, or dithered, dark gradients and HDR skies show no bands");
    CValueArray precisions(10);
    const wchar_t* precisionNames[5] = {L"Automatic (16-bit float, or 8-bit dithered on AMD's host copy)", L"8-bit, dithered", L"10-bit (only 4 levels of edge coverage over Softimage's background)", L"16-bit float", L"8-bit (as before: no dither)"};
    const LONG precisionValues[5] = {1, 2, 3, 4, 0};   // (listed in this order; the values are ViewFrame::colourPrecision's)
    for (LONG i = 0; i < 5; ++i) { precisions[2 * i] = precisionNames[i]; precisions[2 * i + 1] = precisionValues[i]; }
    layout.AddEnumControl(L"ColourPrecision", precisions, L"Colour precision", siControlCombo);
    layout.EndGroup();
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkEffectsSettings_Init(CRef&) { return CStatus::OK; }
PLUGIN_EXPORT CStatus XsiVkEffectsSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkEffects", L"DebugView"); }

// ---- post effect settings (after ISX's Display Options > Effects and Color), on the scene root ----
PLUGIN_EXPORT CStatus XsiVkPostEffects_Define(CRef& in_context) {
    Context context(in_context);
    CustomProperty property(context.GetSource());
    Parameter p;
    const int saved = siPersistable | siAnimatable;
    auto flag = [&](const wchar_t* name, const wchar_t* label, bool value) { property.AddParameter(name, CValue::siBool, saved, label, L"", value, p); };
    auto real = [&](const wchar_t* name, const wchar_t* label, double value, double low, double high) { property.AddParameter(name, CValue::siDouble, saved, label, L"", value, low, high, low, high, p); };
    flag(L"Bloom", L"Bloom (glow)", false);
    real(L"BloomStrength", L"Strength", 0.3, 0.0, 2.0);
    real(L"BloomThreshold", L"Threshold", 1.0, 0.0, 4.0);
    real(L"BloomRadius", L"Radius", 0.3, 0.0, 1.0);
    flag(L"LensFlare", L"Lens flare", false);
    real(L"FlareStrength", L"Strength", 0.5, 0.0, 2.0);
    real(L"FlareStreak", L"Anamorphic streak", 0.5, 0.0, 2.0);
    real(L"FlareThreshold", L"Threshold (without bloom)", 1.5, 0.0, 8.0);
    flag(L"DepthOfField", L"Depth of field", false);
    real(L"DofStrength", L"Strength", 1.0, 0.0, 4.0);
    real(L"FocusDistance", L"Focus distance (0: view centre)", 0.0, 0.0, 10000.0);
    flag(L"Bokeh", L"Bokeh", false);
    property.AddParameter(L"BokehBlades", CValue::siInt4, saved, L"Blades (below 3: round)", L"", 6l, 0l, 9l, 0l, 9l, p);
    real(L"BokehHighlights", L"Highlights", 0.6, 0.0, 2.0);
    flag(L"MotionBlur", L"Motion blur", false);
    flag(L"MotionMatchCycles", L"Shutter of the Cycles film (when the scene has one)", true);
    property.AddParameter(L"MotionPosition", CValue::siInt4, saved, L"Shutter: 0 opens at the frame, 1 centred, 2 closes at the frame (trail behind)", L"", 2l, 0l, 2l, 0l, 2l, p);
    real(L"MotionShutter", L"Shutter (frames)", 0.5, 0.0, 4.0);
    real(L"MotionStrength", L"Strength", 1.0, 0.0, 4.0);
    property.AddParameter(L"MotionSamples", CValue::siInt4, saved, L"Samples along the streak", L"", 16l, 4l, 48l, 4l, 48l, p);
    real(L"MotionLongest", L"Longest streak (pixels)", 96.0, 8.0, 512.0);
    flag(L"MotionStrands", L"Hair, ICE strands and particles (by their velocity or how they moved since the frame before)", true);
    flag(L"Vignette", L"Vignette", false);
    real(L"VignetteStrength", L"Strength", 0.5, 0.0, 1.0);
    real(L"VignetteSize", L"Size", 0.45, 0.0, 0.95);
    flag(L"ChromaticAberration", L"Chromatic aberration", false);
    real(L"ChromaStrength", L"Strength", 0.5, 0.0, 3.0);
    flag(L"AntiAliasing", L"Anti-aliasing (FXAA)", true);
    property.AddParameter(L"ToneMap", CValue::siInt4, saved, L"Tone map", L"", 0l, 0l, 2l, 0l, 2l, p);
    flag(L"ColorCorrection", L"Color correction", false);
    real(L"Brightness", L"Brightness", 0.0, -1.0, 1.0);
    real(L"Contrast", L"Contrast", 1.0, 0.0, 2.0);
    real(L"Gamma", L"Gamma", 1.0, 0.2, 3.0);
    real(L"Saturation", L"Saturation", 1.0, 0.0, 2.0);
    real(L"Vibrance", L"Vibrance", 0.0, -1.0, 1.0);
    real(L"Hue", L"Hue", 0.0, -180.0, 180.0);
    real(L"Temperature", L"Temperature", 0.0, -1.0, 1.0);
    real(L"Tint", L"Tint", 0.0, -1.0, 1.0);
    real(L"RedGain", L"Red", 1.0, 0.0, 2.0);
    real(L"GreenGain", L"Green", 1.0, 0.0, 2.0);
    real(L"BlueGain", L"Blue", 1.0, 0.0, 2.0);
    flag(L"FxTreeOn", L"Show an FX Tree in the viewport", false);
    property.AddParameter(L"FxTreeName", CValue::siString, saved, L"FX Tree", L"", CString(L"FxTree"), p);
    property.AddParameter(L"FxOutput", CValue::siString, saved, L"Output operator (empty: the one last clicked in the tree, else the end of the chain)", L"", CString(L""), p);
    flag(L"FxDisplay", L"The tree works on the picture as shown (tone mapped), like Softimage's FX Tree", true);
    flag(L"FxToneMap", L"Linear light only: tone map and color correction after the tree", true);
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkPostEffects_DefineLayout(CRef& in_context) {
    Context context(in_context);
    PPGLayout layout = context.GetSource();
    layout.Clear();
    auto group = [&](const wchar_t* title, std::initializer_list<const wchar_t*> names) {
        layout.AddGroup(title);
        for (const wchar_t* name : names) layout.AddItem(name);
        layout.EndGroup();
    };
    layout.AddTab(L"Glow");
    group(L"Bloom", {L"Bloom", L"BloomStrength", L"BloomThreshold", L"BloomRadius"});
    group(L"Lens flare", {L"LensFlare", L"FlareStrength", L"FlareStreak", L"FlareThreshold"});
    layout.AddTab(L"Camera");
    group(L"Depth of field (perspective views)", {L"DepthOfField", L"DofStrength", L"FocusDistance"});
    group(L"Bokeh (uses the depth of field strength)", {L"Bokeh", L"BokehBlades", L"BokehHighlights"});
    group(L"Motion blur (animated objects and cameras)", {L"MotionBlur", L"MotionMatchCycles", L"MotionPosition", L"MotionShutter", L"MotionStrength", L"MotionSamples", L"MotionLongest", L"MotionStrands"});
    group(L"Vignette", {L"Vignette", L"VignetteStrength", L"VignetteSize"});
    group(L"Chromatic aberration", {L"ChromaticAberration", L"ChromaStrength"});
    layout.AddTab(L"Color");
    layout.AddGroup(L"Picture");
    layout.AddItem(L"AntiAliasing");
    CValueArray maps(6);
    maps[0] = L"ACES"; maps[1] = 0l; maps[2] = L"AgX (filmic)"; maps[3] = 1l; maps[4] = L"Standard"; maps[5] = 2l;
    layout.AddEnumControl(L"ToneMap", maps, L"Tone map", siControlCombo);
    layout.EndGroup();
    group(L"Color correction", {L"ColorCorrection", L"Brightness", L"Contrast", L"Gamma", L"Saturation", L"Vibrance", L"Hue", L"Temperature", L"Tint", L"RedGain", L"GreenGain", L"BlueGain"});
    layout.AddTab(L"FX Tree");
    layout.AddGroup(L"FX Tree over the viewport");
    layout.AddStaticText(L"The picture goes through the operators of an FX Tree before the effects of the other tabs.");
    layout.AddStaticText(L"An input operator (an image clip) whose name contains viewport stands for the viewport's picture.");
    layout.AddItem(L"FxTreeOn");
    layout.AddItem(L"FxTreeName");
    layout.AddItem(L"FxOutput");
    layout.AddItem(L"FxDisplay");
    layout.AddItem(L"FxToneMap");
    layout.EndGroup();
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkPostSettings_Init(CRef&) { return CStatus::OK; }
PLUGIN_EXPORT CStatus XsiVkPostSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkPostEffects", L"MotionPosition"); }

// ---- rendering the Vulkan view to files (XsiVkRenderFrames), kept on the scene root and saved with the scene ----
PLUGIN_EXPORT CStatus XsiVkRenderFrames_Define(CRef& in_context) {
    Context context(in_context);
    CustomProperty property(context.GetSource());
    Parameter p;
    CRef from;
    LONG start = 1, end = 100;
    if (from.Set(L"Passes.RenderOptions.FrameStart") == CStatus::OK) start = LONG(Parameter(from).GetValue());
    if (from.Set(L"Passes.RenderOptions.FrameEnd") == CStatus::OK) end = LONG(Parameter(from).GetValue());
    property.AddParameter(L"Start", CValue::siInt4, siPersistable, L"First frame", L"", start, -100000, 100000, 0, 200, p);
    property.AddParameter(L"End", CValue::siInt4, siPersistable, L"Last frame", L"", end, -100000, 100000, 0, 200, p);
    property.AddParameter(L"Step", CValue::siInt4, siPersistable, L"Step", L"", LONG(1), LONG(1), LONG(1000), LONG(1), LONG(10), p);
    property.AddParameter(L"Samples", CValue::siInt4, siPersistable, L"Passes averaged a frame", L"More: smoother ray traced effects, slower", LONG(64), LONG(1), LONG(1024), LONG(1), LONG(256), p);
    property.AddParameter(L"Folder", CValue::siString, siPersistable, L"Folder", L"Empty: the project's Render_Pictures", L"", p);
    property.AddParameter(L"FileName", CValue::siString, siPersistable, L"File name", L"Empty: the scene's name and _vulkan", L"", p);
    property.AddParameter(L"Video", CValue::siBool, siPersistable, L"Make an MP4 (ffmpeg)", L"", true, p);
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkRenderFrames_DefineLayout(CRef& in_context) {
    Context context(in_context);
    PPGLayout layout = context.GetSource();
    layout.Clear();
    layout.AddGroup(L"Frames (the pass camera, at the pass's picture size)");
    layout.AddItem(L"Start", L"First frame");
    layout.AddItem(L"End", L"Last frame");
    layout.AddItem(L"Step");
    layout.AddItem(L"Samples", L"Passes averaged a frame");
    layout.EndGroup();
    layout.AddGroup(L"Files");
    layout.AddItem(L"Folder", L"Folder", siControlFolder);
    layout.AddItem(L"FileName", L"File name");
    layout.AddItem(L"Video", L"Make an MP4 (ffmpeg)");
    layout.EndGroup();
    layout.AddButton(L"Render", L"Render frames");
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkRenderFrames_PPGEvent(CRef& in_context) {
    PPGEventContext context(in_context);
    if (context.GetEventID() == PPGEventContext::siButtonClicked && CString(context.GetAttribute(L"Button")) == L"Render") {
        CValue unused;
        Application().ExecuteCommand(L"XsiVkRenderFrames", CValueArray(), unused);
    }
    return CStatus::OK;
}

PLUGIN_EXPORT CStatus XsiVkRenderFramesSettings_Init(CRef&) { return CStatus::OK; }
PLUGIN_EXPORT CStatus XsiVkRenderFramesSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkRenderFrames"); }

PLUGIN_EXPORT CStatus XsiVkEnvironmentSettings_Init(CRef&) { return CStatus::OK; }

PLUGIN_EXPORT CStatus XsiVkEnvironmentSettings_Execute(CRef&) { return OpenRootProperty(L"XsiVkEnvironment"); }
