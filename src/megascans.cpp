// Megascans live link (after ISX's megascans.cpp): Quixel Bridge sends the assets you export to a program listening on
// localhost port 28888, the port its other plug-ins use: a JSON list of assets with their meshes and texture maps. A
// worker thread collects what arrives; on Softimage's main thread a timer builds each asset: the meshes are imported and a
// Cycles Principled BSDF (Sycles add-on) is made from the maps and put on them. Written from the behaviour of that protocol
// and of Bridge's asset description, not from any other plug-in's code.
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>
#include <xsi_application.h>
#include <xsi_status.h>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "megascans.h"
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "comdlg32.lib")

using namespace XSI;

namespace {

// ---- a small JSON reader ----
struct Json {
    enum Kind { kNull, kBool, kNumber, kText, kList, kObject } kind = kNull;
    bool flag = false;
    double number = 0;
    std::string text;
    std::vector<Json> list;
    std::vector<std::pair<std::string, Json>> members;
    const Json* Get(const char* key) const { for (const auto& m : members) if (m.first == key) return &m.second; return nullptr; }
    std::string Text(const char* key) const { const Json* v = Get(key); return v && v->kind == kText ? v->text : std::string(); }
};

struct Reader {
    const char* p;
    const char* end;
    void Space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool Text(std::string& out) {
        if (p >= end || *p != '"') return false;
        ++p;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) {
                ++p;
                switch (*p) {
                    case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break; case 'b': out += '\b'; break; case 'f': out += '\f'; break;
                    case 'u': {
                        unsigned c = 0;
                        for (int i = 0; i < 4 && p + 1 < end; ++i) { ++p; c = c * 16 + unsigned(isdigit((unsigned char)*p) ? *p - '0' : tolower((unsigned char)*p) - 'a' + 10); }
                        if (c < 0x80) out += char(c);
                        else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 63)); }
                        else { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 63)); out += char(0x80 | (c & 63)); }
                        break;
                    }
                    default: out += *p;
                }
                ++p;
            } else out += *p++;
        }
        if (p >= end) return false;
        ++p;
        return true;
    }
    bool Value(Json& v, int depth = 0) {
        Space();
        if (p >= end || depth > 64) return false;
        if (*p == '{' || *p == '[') {
            const bool object = *p == '{';
            const char close = object ? '}' : ']';
            v.kind = object ? Json::kObject : Json::kList;
            ++p; Space();
            if (p < end && *p == close) { ++p; return true; }
            while (p < end) {
                std::string key;
                if (object) { Space(); if (!Text(key)) return false; Space(); if (p >= end || *p != ':') return false; ++p; }
                Json child;
                if (!Value(child, depth + 1)) return false;
                if (object) v.members.emplace_back(key, std::move(child)); else v.list.push_back(std::move(child));
                Space();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == close) { ++p; return true; }
                return false;
            }
            return false;
        }
        if (*p == '"') { v.kind = Json::kText; return Text(v.text); }
        if (end - p >= 4 && !strncmp(p, "true", 4)) { v.kind = Json::kBool; v.flag = true; p += 4; return true; }
        if (end - p >= 5 && !strncmp(p, "false", 5)) { v.kind = Json::kBool; p += 5; return true; }
        if (end - p >= 4 && !strncmp(p, "null", 4)) { p += 4; return true; }
        char* after = nullptr;
        v.number = strtod(p, &after);
        if (after == p) return false;
        v.kind = Json::kNumber; p = after;
        return true;
    }
};

bool Names(const Json* list, const char* what) {   // a text in a list, or a plain text equal to it
    if (!list) return false;
    if (list->kind == Json::kText) return list->text == what;
    for (const Json& x : list->list) if (x.kind == Json::kText && x.text == what) return true;
    return false;
}

// ---- the listener ----
std::mutex g_mutex;
std::deque<std::string> g_inbox;   // what Bridge sent, waiting for the main thread
std::string g_note;                // what the listener has to tell
std::atomic<bool> g_run{false};
std::thread g_thread;

void Note(const std::string& text) { std::lock_guard<std::mutex> lock(g_mutex); g_note = text; }

void Listen() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { Note("the network could not be started"); g_run = false; return; }
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family = AF_INET; address.sin_port = htons(28888);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    const BOOL alone = TRUE;   // without this Windows lets two programs listen on the port, and one of them gets nothing
    if (server != INVALID_SOCKET) setsockopt(server, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&alone), sizeof alone);
    if (server == INVALID_SOCKET || bind(server, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 || listen(server, 5) != 0) {
        Note("port 28888 is in use: another program with a Megascans link is listening (ISX, Blender ...)");
        if (server != INVALID_SOCKET) closesocket(server);
        WSACleanup(); g_run = false;
        return;
    }
    Note("listening on port 28888: send assets from Quixel Bridge");
    while (g_run) {
        fd_set waiting;
        FD_ZERO(&waiting); FD_SET(server, &waiting);
        timeval wait{0, 200000};
        if (select(0, &waiting, nullptr, nullptr, &wait) <= 0) continue;
        SOCKET client = accept(server, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        const DWORD timeout = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
        std::string data;
        char buffer[8192];
        for (;;) {
            const int n = recv(client, buffer, sizeof buffer, 0);
            if (n <= 0) break;   // the message ends when Bridge closes the connection
            data.append(buffer, size_t(n));
            if (data.size() > (size_t(256) << 20)) break;
        }
        closesocket(client);
        if (!data.empty() && data.compare(0, 13, "Bye Megascans") != 0) { std::lock_guard<std::mutex> lock(g_mutex); g_inbox.push_back(std::move(data)); }
    }
    closesocket(server);
    WSACleanup();
}

// ---- building an asset: the scene work is a script, given the asset's values ----
const wchar_t* const kBuildScript = LR"vbs(
Dim vkPath, vkMapping   ' used by the helpers too: without this, setting them inside VkBuild would make local ones
Sub VkLog(vkText)
    Application.LogMessage "[Megascans] " & vkText
End Sub

Function VkMeshes()
    Set VkMeshes = Application.ActiveProject.ActiveScene.Root.FindChildren("*", "polymsh", "", True)
End Function

' Bridge's meshes are in centimetres and the importers copy the numbers across; a Softimage unit is 10 cm.
' Only what the import added at the top is scaled (position and size): everything under it follows.
Sub VkToSoftimageUnits(vkBefore)
    For Each vkObject In Application.ActiveProject.ActiveScene.Root.FindChildren("*", "", "", True)
        If Not vkBefore.Exists(CStr(vkObject.ObjectID)) Then
            If vkBefore.Exists(CStr(vkObject.Parent.ObjectID)) Or vkObject.Parent.FullName = Application.ActiveProject.ActiveScene.Root.FullName Then
                For Each vkAxis In Array("x", "y", "z")
                    Set vkScaleBy = vkObject.Kinematics.Local.Parameters("scl" & vkAxis)
                    vkScaleBy.Value = vkScaleBy.Value * 0.1
                    Set vkPlace = vkObject.Kinematics.Local.Parameters("pos" & vkAxis)
                    vkPlace.Value = vkPlace.Value * 0.1
                Next
            End If
        End If
    Next
End Sub

Function VkSelectedMeshes()
    Set vkFound = CreateObject("Scripting.Dictionary")
    For Each vkItem In Application.Selection
        If TypeName(vkItem) = "X3DObject" Then
            If vkItem.Type = "polymsh" Then vkFound.Add CStr(vkItem.ObjectID), vkItem
        End If
    Next
    Set VkSelectedMeshes = vkFound
End Function

Function VkNode(vkKind, vkLabel)
    Set VkNode = Application.CreateShaderFromProgID("CyclesShadersPlugin.Cycles" & vkKind & ".1.0", vkPath, vkLabel)
End Function

Sub VkWire(vkFrom, vkTo)
    Application.SIConnectShaderToCnxPoint vkFrom, vkTo, False
End Sub

' Cycles displaces the points a mesh has: its CyclesMesh property has it split the mesh finely while rendering
Sub VkSplitForDisplacement(vkObject)
    Set vkOwn = Nothing
    On Error Resume Next
    Set vkOwn = vkObject.Properties("CyclesMesh")
    Err.Clear
    If vkOwn Is Nothing Then
        Set vkOwn = vkObject.AddProperty("CyclesMesh")
        If Err.Number = 0 Then
            Application.SetValue vkOwn.FullName & ".subdiv_type", 1   ' linear: the shape stays
            Application.SetValue vkOwn.FullName & ".subdiv_max_level", 8
        End If
        If Err.Number <> 0 Then VkLog "no render subdivision for " & vkObject.Name & ": " & Err.Description : Err.Clear
    End If
    On Error GoTo 0
End Sub

' an image texture node reading one of the maps; surfaces tile through the mapping node
Function VkPicture(vkType, vkColour)
    Set vkImage = VkNode("ImageTexture", "img_" & vkType)
    Set vkClip = Application.SICreateImageClip2(vkMaps(vkType))
    VkWire vkClip(0).FullName, vkImage.FullName & ".image"
    If vkColour And LCase(Right(vkMaps(vkType), 4)) <> ".exr" Then
        Application.SetValue vkImage.FullName & ".ColorSpace", "color"
    Else
        Application.SetValue vkImage.FullName & ".ColorSpace", "none"
    End If
    If Not vkMapping Is Nothing Then VkWire vkMapping.FullName & ".outVector", vkImage.FullName & ".Vector"
    Set VkPicture = vkImage
End Function

' The FBX importer gives an imported mesh polygon clusters (MATID1 ...) carrying grey materials of their own, which
' override the object's: those clusters are removed.
Sub VkDropMaterialClusters(vkMesh)
    Set vkDoomed = CreateObject("Scripting.Dictionary")
    For Each vkCluster In vkMesh.ActivePrimitive.Geometry.Clusters
        If vkCluster.Type = "poly" Then
            vkOwn = False
            For Each vkProperty In vkCluster.LocalProperties
                If vkProperty.Type = "material" Then vkOwn = True
            Next
            If vkOwn Then vkDoomed.Add vkCluster.FullName, True
        End If
    Next
    For Each vkPathName In vkDoomed.Keys
        Application.DeleteObj vkPathName
    Next
    If vkDoomed.Count > 0 Then VkLog vkMesh.Name & ": removed " & vkDoomed.Count & " material cluster(s) the import added"
End Sub

)vbs"
// (in two pieces: the compiler limits the length of one)
LR"vbs(
Sub VkBuild()
    Set vkGrid = Nothing
    Set vkTargets = CreateObject("Scripting.Dictionary")
    If vkToSelection And Not vkModel Then
        Set vkTargets = VkSelectedMeshes()
    Else
        For Each vkEntry In vkMeshFiles
            Set vkBefore = CreateObject("Scripting.Dictionary")
            vkBefore(CStr(Application.ActiveProject.ActiveScene.Root.ObjectID)) = True   ' (assigned: the search can name one twice)
            For Each vkObject In Application.ActiveProject.ActiveScene.Root.FindChildren("*", "", "", True)
                vkBefore(CStr(vkObject.ObjectID)) = True
            Next
            vkKind = LCase(Right(vkEntry, 4))
            On Error Resume Next
            If vkKind = ".fbx" Then
                Application.FBXImport vkEntry
            ElseIf vkKind = ".obj" Then
                Application.ObjImport vkEntry, False, False, False, True, True, False
            Else
                VkLog "not imported (only FBX and OBJ): " & vkEntry
            End If
            If Err.Number <> 0 Then VkLog "could not import " & vkEntry & ": " & Err.Description : Err.Clear
            On Error GoTo 0
            VkToSoftimageUnits vkBefore
            For Each vkObject In VkMeshes()
                If Not vkBefore.Exists(CStr(vkObject.ObjectID)) Then
                    VkDropMaterialClusters vkObject
                    vkTargets.Add CStr(vkObject.ObjectID), vkObject
                End If
            Next
        Next
    End If
    ' a surface, decal or atlas comes without a mesh: it goes on the selected meshes, or on a grid made to show it
    If vkTargets.Count = 0 And Not vkModel Then
        Set vkTargets = VkSelectedMeshes()
        If vkTargets.Count = 0 Then
            Set vkGrid = Application.CreatePrim("Grid", "MeshSurface", vkName)
            Application.SetValue vkGrid.FullName & ".grid.ulength", 20
            Application.SetValue vkGrid.FullName & ".grid.vlength", 20
            vkTargets.Add CStr(vkGrid.ObjectID), vkGrid
        End If
    End If
    If vkTargets.Count = 0 Then VkLog vkName & ": no mesh to put the material on" : Exit Sub
    vkObjects = vkTargets.Items

    Set vkMaterial = vkObjects(0).AddMaterial("Phong", False, vkName)
    vkPath = vkMaterial.FullName
    Set vkSurface = VkNode("PrincipledBSDF", "cycPrincipledBSDF")
    VkWire vkSurface.FullName & ".outBSDF", vkPath & ".surface"
    Application.DisconnectAndDeleteOrUnnestShaders vkPath & ".Phong", vkPath
    vkPort = vkSurface.FullName & "."
    Application.SetValue vkPort & "Metallic", vkMetal
    Application.SetValue vkPort & "IOR", 1.45

    Set vkMapping = Nothing
    If Not vkModel Then   ' surfaces tile: the mapping node's scale sets how often
        Set vkCoordinates = VkNode("TextureCoordinate", "cycTextureCoordinate")
        Set vkMapping = VkNode("Mapping", "cycMapping")
        Application.SetValue vkMapping.FullName & ".Type", "Point"
        VkWire vkCoordinates.FullName & ".outUV", vkMapping.FullName & ".Vector"
    End If

    If vkMaps.Exists("albedo") Then
        Set vkColour = VkPicture("albedo", True)
        If vkMaps.Exists("ao") Then
            Set vkMix = VkNode("MixColor", "cycMixColor")
            Application.SetValue vkMix.FullName & ".Type", "Multiply"
            Application.SetValue vkMix.FullName & ".Factor", 1
            VkWire vkColour.FullName & ".outColor", vkMix.FullName & ".A"
            VkWire VkPicture("ao", False).FullName & ".outColor", vkMix.FullName & ".B"
            VkWire vkMix.FullName & ".outResult", vkPort & "BaseColor"
        Else
            VkWire vkColour.FullName & ".outColor", vkPort & "BaseColor"
        End If
    End If
    If vkSpecular And vkMaps.Exists("specular") Then VkWire VkPicture("specular", True).FullName & ".outColor", vkPort & "SpecularIORLevel"
    If vkMaps.Exists("metalness") Then VkWire VkPicture("metalness", False).FullName & ".outColor", vkPort & "Metallic"
    If vkMaps.Exists("roughness") Then
        VkWire VkPicture("roughness", False).FullName & ".outColor", vkPort & "Roughness"
    ElseIf vkMaps.Exists("gloss") Then
        Set vkInvert = VkNode("Invert", "cycInvert")
        VkWire VkPicture("gloss", False).FullName & ".outColor", vkInvert.FullName & ".Color"
        VkWire vkInvert.FullName & ".outColor", vkPort & "Roughness"
    End If
    If vkMaps.Exists("emissive") Then
        Application.SetValue vkPort & "EmissionStrength", 1
        VkWire VkPicture("emissive", True).FullName & ".outColor", vkPort & "EmissionColor"
    End If
    If vkMaps.Exists("opacity") Then VkWire VkPicture("opacity", False).FullName & ".outColor", vkPort & "Alpha"
    If vkSnow Then
        Application.SetValue vkPort & "RadiusX", 0.4
        Application.SetValue vkPort & "RadiusY", 0.5
        Application.SetValue vkPort & "RadiusZ", 0.6
        If vkMaps.Exists("translucency") Then VkWire VkPicture("translucency", False).FullName & ".outColor", vkPort & "SubsurfaceWeight"
    ElseIf vkMaps.Exists("translucency") Then
        VkWire VkPicture("translucency", True).FullName & ".outColor", vkPort & "TransmissionWeight"
    ElseIf vkMaps.Exists("transmission") Then
        VkWire VkPicture("transmission", False).FullName & ".outColor", vkPort & "TransmissionWeight"
    End If

    ' a high resolution mesh carries its detail itself: no bump or displacement
    Set vkNormal = Nothing
    If vkMaps.Exists("normal") Then
        Set vkNormal = VkNode("NormalMap", "cycNormalMap")
        VkWire VkPicture("normal", False).FullName & ".outColor", vkNormal.FullName & ".Color"
    End If
    If vkMaps.Exists("bump") And Not vkHigh Then
        Set vkBump = VkNode("Bump", "cycBump")
        Application.SetValue vkBump.FullName & ".Strength", 0.1
        VkWire VkPicture("bump", False).FullName & ".outColor", vkBump.FullName & ".Height"
        If Not vkNormal Is Nothing Then VkWire vkNormal.FullName & ".outNormal", vkBump.FullName & ".Normal"
        VkWire vkBump.FullName & ".outNormal", vkPort & "Normal"
    ElseIf Not vkNormal Is Nothing Then
        VkWire vkNormal.FullName & ".outNormal", vkPort & "Normal"
    End If
    If vkMaps.Exists("displacement") And Not vkHigh Then
        Set vkHeight = VkNode("Displacement", "cycDisplacement")
        Application.SetValue vkHeight.FullName & ".Midlevel", 0.5
        ' 1 cm of relief: on an imported model the object's own 0.1 scale already applies to it
        vkSize = 0.1
        If vkModel Then vkSize = 1
        Application.SetValue vkHeight.FullName & ".Scale", vkSize
        VkWire VkPicture("displacement", False).FullName & ".outColor", vkHeight.FullName & ".Height"
        ' Sycles takes displacement from the material's Normal (bump map) port, not from its Displacement port
        VkWire vkHeight.FullName & ".outDisplacement", vkPath & ".normal"
        For Each vkObject In vkObjects
            VkSplitForDisplacement vkObject
        Next
    End If

    For vkIndex = 1 To vkTargets.Count - 1
        Application.AssignMaterial vkMaterial.FullName & "," & vkObjects(vkIndex).FullName
    Next
    ' a new grid has no UVs: without them every map is read at one point
    If Not vkGrid Is Nothing Then Application.CreateProjection vkGrid.FullName, siTxtPlanarXZ, , "Texture_Support", "Texture_Projection"
    VkLog vkName & ": material with " & vkMaps.Count & " maps on " & vkTargets.Count & " object(s)"
End Sub

VkBuild
)vbs";

std::wstring Wide(const std::string& text) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(size_t(n), L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), &out[0], n);
    return out;
}

std::wstring Quoted(const std::string& text) {   // a VBScript string
    std::wstring out = L"\"";
    for (wchar_t c : Wide(text)) {
        if (c == L'\r' || c == L'\n') continue;
        out += c;
        if (c == L'"') out += c;
    }
    return out + L"\"";
}

std::string Backslashes(std::string s) { for (char& c : s) if (c == '/') c = '\\'; return s; }

void Log(const std::string& text) { Application().LogMessage(CString(L"[Megascans] ") + CString(Wide(text).c_str())); }

// ---- FBX 7500 -> 7400 ----
// Softimage 2015's FBX importer cannot read binary files from version 7500 on (it leaves an empty null behind), which is
// what Bridge writes. The two differ in the size of the three numbers heading every record (64 bit, before 32 bit), so a
// temporary copy is rewritten in the older layout; the records' contents are kept as they are.
class Older {
public:
    Older(const std::string& in) : in_(in) {}
    bool Convert(std::string& out) {
        out_.assign(in_, 0, 23);
        Put32(7400);
        size_t at = 27;
        for (;;) {
            bool last = false;
            size_t after = 0;
            if (!Record(at, 0, after, last)) return false;
            if (last) break;
            at = after;
        }
        out_.append(13, '\0');
        const size_t footer = at + 25;
        if (footer + 16 > in_.size()) return false;
        out_.append(in_, footer, 16);
        out_.append(4, '\0');
        out_.append(16 - out_.size() % 16, '\0');
        Put32(7400);
        out_.append(120, '\0');
        out_.append(in_, in_.size() - 16, 16);
        out = std::move(out_);
        return true;
    }

private:
    uint64_t Get64(size_t at) const { uint64_t v; std::memcpy(&v, &in_[at], 8); return v; }
    void Put32(uint32_t v) { out_.append(reinterpret_cast<const char*>(&v), 4); }
    bool Record(size_t at, int depth, size_t& after, bool& empty) {
        if (depth > 64 || at + 25 > in_.size()) return false;
        const uint64_t end = Get64(at), count = Get64(at + 8), length = Get64(at + 16);
        const size_t name = static_cast<unsigned char>(in_[at + 24]);
        empty = end == 0;
        if (empty) return true;
        const size_t body = at + 25 + name;
        if (end > in_.size() || body > end || length > end - body || count > 0xFFFFFFFFull) return false;
        const size_t start = out_.size();
        Put32(0); Put32(uint32_t(count)); Put32(uint32_t(length));
        out_.append(in_, at + 24, 1 + name);
        const size_t properties = out_.size();
        out_.append(in_, body, size_t(length));
        if (in_.compare(at + 25, name, "FBXVersion") == 0 && length >= 5 && in_[body] == 'I') { const int32_t v = 7400; std::memcpy(&out_[properties + 1], &v, 4); }
        size_t child = body + size_t(length);
        if (child < end) {
            while (child < end) {
                bool last = false;
                size_t next = 0;
                if (!Record(child, depth + 1, next, last)) return false;
                if (last) break;
                if (next <= child) return false;
                child = next;
            }
            out_.append(13, '\0');
        }
        if (out_.size() > 0xFFFFFFFFull) return false;
        const uint32_t position = uint32_t(out_.size());
        std::memcpy(&out_[start], &position, 4);
        after = size_t(end);
        return true;
    }
    const std::string& in_;
    std::string out_;
};

// The file to import: the mesh itself, or for a newer FBX a rewritten copy of the same name in the temporary folder.
std::string Readable(const std::string& path) {
    std::ifstream file(Wide(path).c_str(), std::ios::binary);
    char head[27] = {};
    uint32_t version = 0;
    if (!file.read(head, 27) || std::memcmp(head, "Kaydara FBX Binary  ", 20) != 0) return path;
    std::memcpy(&version, head + 23, 4);
    if (version < 7500) return path;
    file.seekg(0);
    const std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string older;
    if (!Older(data).Convert(older)) { Log("could not convert the FBX " + std::to_string(version) + " file " + path); return path; }
    wchar_t temporary[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temporary);
    std::wstring folder = std::wstring(temporary) + L"xsivk_fbx";
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring wide = Wide(path);
    const std::wstring copy = folder + L"\\" + wide.substr(wide.find_last_of(L"\\/") + 1);
    std::ofstream written(copy.c_str(), std::ios::binary | std::ios::trunc);
    if (!written.write(older.data(), std::streamsize(older.size()))) { Log("could not write a temporary copy of " + path); return path; }
    Log("FBX " + std::to_string(version) + " rewritten as 7400 for Softimage: " + path);
    const int n = WideCharToMultiByte(CP_UTF8, 0, copy.data(), int(copy.size()), nullptr, 0, nullptr, nullptr);
    std::string out(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, copy.data(), int(copy.size()), &out[0], n, nullptr, nullptr);
    return out;
}

// The rewritten FBX copies are only needed while the build script reads them; also clears what a crashed session left.
void RemoveTemporaryCopies() {
    wchar_t temporary[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temporary);
    const std::wstring folder = std::wstring(temporary) + L"xsivk_fbx";
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((folder + L"\\" + found.cFileName).c_str());
    } while (FindNextFileW(search, &found));
    FindClose(search);
    RemoveDirectoryW(folder.c_str());
}

bool BuildAsset(const Json& asset) {
    const std::string type = asset.Text("type"), id = asset.Text("id");
    const bool model = type == "3d" || type == "3dplant";
    const bool metal = Names(asset.Get("category"), "Metal");
    const bool high = asset.Text("activeLOD") == "high";
    const bool snow = Names(asset.Get("tags"), "snow") || Names(asset.Get("categories"), "snow");
    const bool specular = !asset.Get("workflow") || asset.Text("workflow") == "specular";
    bool toSelection = false;
    if (const Json* v = asset.Get("applyToSelection")) toSelection = v->kind == Json::kBool ? v->flag : v->number != 0;

    std::string name = asset.Text("name");
    if (name.empty()) {
        std::string p = asset.Text("path");
        while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
        const size_t cut = p.find_last_of("/\\");
        name = cut == std::string::npos ? p : p.substr(cut + 1);
    }
    std::string clean;   // Softimage names: letters, numbers and underscores
    for (char c : name + (id.empty() ? std::string() : "_" + id)) clean += isalnum((unsigned char)c) ? c : '_';
    if (clean.empty() || isdigit((unsigned char)clean[0])) clean = "Megascan_" + clean;

    std::map<std::string, std::pair<std::string, std::string>> maps;   // type -> path, format
    if (const Json* parts = asset.Get("components"))
        for (const Json& c : parts->list) {
            const std::string t = c.Text("type"), path = Backslashes(c.Text("path"));
            if (!t.empty() && !path.empty() && !maps.count(t)) maps[t] = {path, c.Text("format")};
        }
    if (maps.count("diffuse") && !maps.count("albedo")) maps["albedo"] = maps["diffuse"];
    if (maps.count("displacement") && maps["displacement"].second != "exr") {   // an EXR beside it holds more range
        std::string exr = maps["displacement"].first;
        const size_t dot = exr.find_last_of('.');
        if (dot != std::string::npos) { exr = exr.substr(0, dot) + ".exr"; if (GetFileAttributesW(Wide(exr).c_str()) != INVALID_FILE_ATTRIBUTES) maps["displacement"] = {exr, "exr"}; }
    }
    if (maps.empty()) { Log(clean + ": no texture maps"); return false; }
    std::vector<std::string> meshes;
    if (const Json* list = asset.Get("meshList")) for (const Json& m : list->list) { const std::string path = Backslashes(m.Text("path")); if (!path.empty()) meshes.push_back(Readable(path)); }

    std::wostringstream o;
    auto flag = [&](const wchar_t* what, bool value) { o << what << (value ? L" = True\n" : L" = False\n"); };
    o << L"vkName = " << Quoted(clean) << L"\n";
    flag(L"vkModel", model); flag(L"vkHigh", high); flag(L"vkSnow", snow); flag(L"vkSpecular", specular); flag(L"vkToSelection", toSelection);
    o << L"vkMetal = " << (metal ? 1 : 0) << L"\nSet vkMaps = CreateObject(\"Scripting.Dictionary\")\n";
    for (const auto& m : maps) o << L"vkMaps.Add " << Quoted(m.first) << L", " << Quoted(m.second.first) << L"\n";
    o << L"vkMeshFiles = Array(";
    for (size_t i = 0; i < meshes.size(); ++i) o << (i ? L", " : L"") << Quoted(meshes[i]);
    o << L")\n";
    const std::wstring script = o.str() + kBuildScript;
    const bool ran = Application().ExecuteScriptCode(CString(script.c_str()), L"VBScript") == CStatus::OK;
    RemoveTemporaryCopies();
    if (!ran) { Log(clean + ": could not be built (see the error above)"); return false; }
    return true;
}

bool Import(const std::string& text) {
    Json document;
    Reader reader{text.data(), text.data() + text.size()};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) reader.p += 3;
    if (!reader.Value(document)) { Log("not valid JSON"); return false; }
    if (document.kind == Json::kObject) { Json one = document; document = Json(); document.kind = Json::kList; document.list.push_back(std::move(one)); }
    int built = 0;
    for (const Json& asset : document.list) if (asset.kind == Json::kObject && BuildAsset(asset)) ++built;
    Log(std::to_string(built) + " of " + std::to_string(document.list.size()) + " asset(s) imported");
    return built > 0;
}

}  // namespace

void MegascansStartLink() {
    if (g_run) return;
    RemoveTemporaryCopies();
    if (g_thread.joinable()) g_thread.join();
    g_run = true;
    g_thread = std::thread(Listen);
}

void MegascansStopLink() {
    g_run = false;
    if (g_thread.joinable()) g_thread.join();
}

bool MegascansLinked() { return g_run; }

void MegascansTick() {
    std::deque<std::string> work;
    std::string note;
    { std::lock_guard<std::mutex> lock(g_mutex); work.swap(g_inbox); note.swap(g_note); }
    if (!note.empty()) Log(note);
    for (const std::string& text : work) Import(text);
}

bool MegascansImportFile(const std::wstring& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) { Application().LogMessage(L"[Megascans] the file could not be opened"); return false; }
    std::stringstream text;
    text << file.rdbuf();
    return Import(text.str());
}

std::wstring MegascansAskForFile() {
    wchar_t path[MAX_PATH] = {};
    OPENFILENAMEW open{sizeof open};
    open.hwndOwner = GetActiveWindow(); open.lpstrFile = path; open.nMaxFile = MAX_PATH;
    open.lpstrFilter = L"Megascans asset description (*.json)\0*.json\0All files\0*.*\0";
    open.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameW(&open) ? std::wstring(path) : std::wstring();
}
