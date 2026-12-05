#include "fx_tree.h"
#include <xsi_application.h>
#include <xsi_value.h>
#include <xsi_status.h>
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <set>
#include <sstream>
#include <cstdio>

using namespace XSI;

namespace {

// One read of a tree. Lines end with \n, fields are separated by tabs:
//   N  index  type  name  in0,in1,...  param=value;param=value
// in<k>: the operator index connected to input port k (-1 when nothing is). Ports are the operator's input connections in order, the
// matte ("Obey Matte") ones included. Parameters are the numeric and boolean ones, by script name; a name used twice gets #1, #2...
const wchar_t* const kScript = LR"vbs(
Function VkFxId(treeName)
    Dim t
    Set t = Nothing
    On Error Resume Next
    Set t = Application.Dictionary.GetObject(treeName, False)
    On Error GoTo 0
    If t Is Nothing Then
        VkFxId = "none"
    Else
        VkFxId = CStr(t.HierarchicalEvaluationID) & ":" & CStr(t.FxOperators.Count)
    End If
End Function

Function VkFxViews(views)
    Dim vw, s, r, inner
    On Error Resume Next
    For Each vw In views
        s = s & " " & vw.Name & "(" & vw.Type & ")"
        If InStr(1, vw.Name & vw.Type, "Fx", 1) > 0 Or InStr(1, vw.Name & vw.Type, "Viewer", 1) > 0 Then
            r = ""
            r = CStr(vw.GetAttributeValue("targetcontent"))
            s = s & "{target=" & r
            r = ""
            r = CStr(vw.GetAttributeValue("selectednodes"))
            s = s & ";sel=" & r & "}"
        End If
        Set inner = Nothing
        Set inner = vw.Views
        If Not (inner Is Nothing) Then s = s & "[" & VkFxViews(inner) & " ]"
    Next
    VkFxViews = s
End Function

Function VkFxSel(treeName)
    Dim v, r, s, i, lay
    On Error Resume Next
    Set lay = Application.Desktop.ActiveLayout
    Set v = Nothing
    Set v = lay.Views.Find("Fx Tree")
    If v Is Nothing Then Set v = lay.Views.Find("View Manager").Views.Find("Fx Tree")
    If v Is Nothing Then
        VkFxSel = "no Fx Tree view found"
        Exit Function
    End If
    r = v.GetAttributeValue("selectednodes")
    If Err.Number <> 0 Then
        VkFxSel = "selectednodes: error " & Err.Description
        Exit Function
    End If
    s = "selectednodes: " & TypeName(r) & " "
    If IsArray(r) Then
        For i = LBound(r) To UBound(r)
            s = s & "[" & CStr(r(i)) & "] "
        Next
    ElseIf IsObject(r) Then
        s = s & "(object)"
        For i = 0 To r.Count - 1
            s = s & "[" & CStr(r(i)) & "] "
        Next
    Else
        s = s & CStr(r)
    End If
    s = s & " | targetcontent: " & CStr(v.GetAttributeValue("targetcontent"))
    VkFxSel = s
End Function

Function VkFxRead(treeName)
    Dim t, d, op, i, c, line, ins, up, seen, p, v, k, name, s, fc, j, ks, t0, t1, v0, v1, cn, cl, fnm, dbg
    Set t = Nothing
    On Error Resume Next
    Set t = Application.Dictionary.GetObject(treeName, False)
    On Error GoTo 0
    If t Is Nothing Then
        VkFxRead = ""
        Exit Function
    End If
    Set d = CreateObject("Scripting.Dictionary")
    i = 0
    For Each op In t.FxOperators
        d.Add op.Name, i
        i = i + 1
    Next
    s = ""
    For Each op In t.FxOperators
        ins = ""
        For c = 0 To op.ConnectionCount - 1
            If op.IsInputConnection(c) Then
                k = "-1"
                If op.IsConnected(c) Then
                    Set up = Nothing
                    On Error Resume Next
                    Set up = op.GetConnectedOperator(c)
                    On Error GoTo 0
                    If Not (up Is Nothing) Then
                        If d.Exists(up.Name) Then k = CStr(d.Item(up.Name))
                    End If
                End If
                If ins <> "" Then ins = ins & ","
                ins = ins & k
            End If
        Next
        Set seen = CreateObject("Scripting.Dictionary")
        line = ""
        For Each p In op.Parameters
            v = Empty
            On Error Resume Next
            v = p.Value
            On Error GoTo 0
            k = VarType(v)
            If Not (k = 2 Or k = 3 Or k = 4 Or k = 5 Or k = 11) Then
                Set fc = Nothing
                On Error Resume Next
                Set fc = p.Value
                On Error GoTo 0
                If Not (fc Is Nothing) Then
                    If TypeName(fc) = "FCurve" Then
                        name = p.ScriptName
                        ks = ""
                        On Error Resume Next
                        t0 = fc.Keys(0).Time
                        t1 = fc.Keys(fc.Keys.Count - 1).Time
                        v0 = fc.Keys(0).Value
                        v1 = fc.Keys(fc.Keys.Count - 1).Value
                        If t1 <= t0 Then t1 = t0 + 1
                        If fc.Keys.Count = 2 And v0 = 0 And v1 = 1 Then
                            If Abs(fc.Eval((t0 + t1) / 2) - 0.5) < 0.002 Then ks = "id"
                        End If
                        If ks = "" Then
                            For j = 0 To 63
                                ks = ks & Replace(CStr(CDbl(fc.Eval(t0 + (t1 - t0) * j / 63))), ",", ".")
                                If j < 63 Then ks = ks & ","
                            Next
                        End If
                        On Error GoTo 0
                        line = line & name & "=@" & ks & ";"
                        line = line & name & "@t0=" & Replace(CStr(CDbl(t0)), ",", ".") & ";" & name & "@t1=" & Replace(CStr(CDbl(t1)), ",", ".") & ";" & name & "@v0=" & Replace(CStr(CDbl(v0)), ",", ".") & ";" & name & "@v1=" & Replace(CStr(CDbl(v1)), ",", ".") & ";"
                    End If
                End If
            End If
            If k = 2 Or k = 3 Or k = 4 Or k = 5 Or k = 11 Then
                name = p.ScriptName
                If seen.Exists(name) Then
                    seen.Item(name) = seen.Item(name) + 1
                    name = name & "#" & CStr(seen.Item(name))
                Else
                    seen.Add name, 0
                End If
                If k = 11 Then
                    If v Then v = 1 Else v = 0
                End If
                line = line & name & "=" & Replace(CStr(CDbl(v)), ",", ".") & ";"
            End If
        Next
        If op.Type = "ClipInOp" Then
            cn = "": fnm = ""
            On Error Resume Next
            cn = CStr(op.Parameters("ClipName").Value)
            Set cl = Nothing
            Set cl = Application.Dictionary.GetObject("Clips." & cn, False)
            fnm = CStr(cl.Source.Parameters("FileName").Value)
            If fnm <> "" Then
                If Not CreateObject("Scripting.FileSystemObject").FileExists(fnm) Then fnm = ""
            End If
            dbg = "clip '" & cn & "' " & TypeName(cl) & " " & Err.Description
            On Error GoTo 0
            If fnm <> "" Then line = line & "@file=" & Replace(Replace(fnm, "%", "%25"), ";", "%3B") & ";"
            line = line & "@note=" & Replace(Replace(dbg, "%", "%25"), ";", "%3B") & ";"
        End If
        If op.Type = "FileInputOp" Then
            fnm = ""
            On Error Resume Next
            fnm = CStr(op.Parameters("FileName").Value)
            If fnm <> "" Then
                If Not CreateObject("Scripting.FileSystemObject").FileExists(fnm) Then fnm = ""
            End If
            dbg = "file '" & CStr(op.Parameters("FileName").Value) & "' " & Err.Description
            On Error GoTo 0
            If fnm <> "" Then line = line & "@file=" & Replace(Replace(fnm, "%", "%25"), ";", "%3B") & ";"
            line = line & "@note=" & Replace(Replace(dbg, "%", "%25"), ";", "%3B") & ";"
        End If
        s = s & "N" & vbTab & CStr(d.Item(op.Name)) & vbTab & op.Type & vbTab & op.Name & vbTab & ins & vbTab & line & vbLf
    Next
    VkFxRead = s
End Function
)vbs";

std::wstring g_tree, g_output;
std::string g_text, g_id;
fx::Graph g_graph;
bool g_have = false;
bool g_dirty = true;
unsigned long long g_version = 0;
DWORD g_lastPoll = 0;
std::string g_reported;
std::string g_selected;     // the operator last clicked in the tree (by name)

std::string Narrow(const CString& s) { return s.GetAsciiString(); }

bool Run(const wchar_t* procedure, const std::wstring& tree, CValue& out) {
    CValueArray args(1);
    args[0] = CString(tree.c_str());
    const CScriptErrorDescriptor status = Application().ExecuteScriptProcedure(CString(kScript), L"VBScript", procedure, args, out);
    return status.Succeeded();
}

}  // namespace

void FxTreeReset() { g_have = false; g_graph = fx::Graph(); g_text.clear(); g_id.clear(); g_dirty = true; ++g_version; g_lastPoll = 0; g_reported.clear(); }
void FxTreeDirty() { g_dirty = true; }
void FxTreeTimeChanged() {          // the frame changed: animated parameters may have moved (at most ten times a second)
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last >= 100) { last = now; g_dirty = true; }
}
void FxTreeSelect(const std::string& fullName) {
    const size_t dot = fullName.rfind('.');
    const std::string name = dot == std::string::npos ? fullName : fullName.substr(dot + 1);
    if (name != g_selected) { g_selected = name; g_dirty = true; }
}

void FxTreeNoteChange(const std::string& objectName) {
    if (g_tree.empty()) return;
    const std::string own = Narrow(CString(g_tree.c_str())) + ".";
    if (objectName.compare(0, own.size(), own) == 0) g_dirty = true;
}

const fx::Graph* FxTreeGraph(unsigned long long& version) {
    version = g_version;
    return g_have ? &g_graph : nullptr;
}

static DWORD g_lastUpdate = 0;
bool FxTreeTick() {       // timer: curve edits raise no event, so while the tree is shown it is re-read a few times a second
    if (g_tree.empty() || GetTickCount() - g_lastUpdate > 3000) return false;
    const unsigned long long before = g_version;
    g_dirty = true;
    FxTreeUpdate(g_tree, g_output);
    return g_version != before;
}

void FxTreeUpdate(const std::wstring& tree, const std::wstring& output) {
    g_lastUpdate = GetTickCount();
    if (tree != g_tree || output != g_output) { g_tree = tree; g_output = output; g_dirty = true; }
    const DWORD now = GetTickCount();
    const bool poll = now - g_lastPoll > 400;      // the events catch most changes; this catches the rest (and an undo)
    if (!g_dirty && !poll) return;
    g_lastPoll = now;
    {   // the operator selected in the Fx Tree view ("selectednodes: String FxTree.Name | ..."): the viewport shows the chain up to it
        static std::string lastSel;
        CValue sel;
        if (Run(L"VkFxSel", tree, sel)) {
            const std::string text = Narrow(sel.GetAsText());
            if (text != lastSel) {
                lastSel = text;
                const std::string key = "selectednodes: String ";
                const size_t at = text.find(key);
                if (at != std::string::npos) {
                    std::string names = text.substr(at + key.size(), text.find(" | ", at) == std::string::npos ? std::string::npos : text.find(" | ", at) - at - key.size());
                    for (char& c : names) if (c == ',' || c == ';' || c == '	') c = ' ';
                    const size_t from = names.find_first_not_of(' ');
                    if (from != std::string::npos) FxTreeSelect(names.substr(from, names.find(' ', from) - from));    // the first one; none selected keeps the last
                }
            }
        }
    }
    CValue id;
    if (!Run(L"VkFxId", tree, id)) { if (g_have) { g_have = false; ++g_version; } g_dirty = false; return; }
    const std::string idText = Narrow(id.GetAsText());
    if (!g_dirty && idText == g_id) return;
    g_dirty = false;
    g_id = idText;
    if (idText == "none") { if (g_have) { g_have = false; g_graph = fx::Graph(); ++g_version; } return; }
    CValue text;
    if (!Run(L"VkFxRead", tree, text)) return;
    const std::string t = Narrow(text.GetAsText());
    {   // what the input operators gave (once per change of the tree): the picture files the viewport can show
        static std::string lastInputs;
        std::string inputs;
        size_t from = 0;
        while (from < t.size()) {
            size_t to = t.find('\n', from);
            if (to == std::string::npos) to = t.size();
            const std::string line = t.substr(from, to - from);
            from = to + 1;
            if (line.find("ClipInOp") == std::string::npos && line.find("FileInputOp") == std::string::npos) continue;
            const size_t note = line.find("@note="), file = line.find("@file=");
            std::string name = line;
            for (int i = 0; i < 3; ++i) { const size_t tab = name.find('\t'); if (tab != std::string::npos) name = name.substr(tab + 1); }
            name = name.substr(0, name.find('\t'));
            inputs += "  " + name + ": " + (file != std::string::npos ? "picture file found" : "no picture file") + (note != std::string::npos ? " (" + line.substr(note + 6, line.find(';', note) - note - 6) + ")" : "") + "\n";
        }
        if (inputs != lastInputs) { lastInputs = inputs; if (!inputs.empty()) Application().LogMessage(CString("Vulkan viewport, FX Tree inputs:\n") + CString(inputs.c_str()), siInfoMsg); }
    }
    const std::string key = t + "\n#" + g_selected;      // the picture changes with the tree and with the clicked operator
    if (g_have && key == g_text) return;
    fx::Graph graph;
    std::string error;
    if (!fx::ParseTreeText(t, Narrow(CString(output.c_str())), graph, error, g_selected)) {
        Application().LogMessage(CString("Vulkan viewport, FX Tree: ") + CString(error.c_str()), siWarningMsg);
        g_have = false; ++g_version;
        return;
    }
    g_text = key;
    g_graph = std::move(graph);
    g_have = true;
    ++g_version;
    const fx::Plan plan = fx::Compile(g_graph);
    std::string report;
    for (const std::string& s : plan.skipped) report += (report.empty() ? "" : ", ") + s;
    if (!plan.error.empty()) report = "error: " + plan.error;
    bool hasViewport = false;
    for (const fx::Node& n : g_graph.nodes) if (n.type == "Viewport") hasViewport = true;
    if (!hasViewport) report = "no input operator with \"viewport\" in its name: the tree is not shown (add an input operator, an image clip or pass input, and connect it)";
    if (report != g_reported) {
        g_reported = report;
        if (!report.empty()) Application().LogMessage(CString("Vulkan viewport, FX Tree: not shown yet: ") + CString(report.c_str()), siInfoMsg);
    }
}

std::string FxTreeDescribe(const std::wstring& tree, const std::wstring& output) {
    CValue text;
    if (!Run(L"VkFxRead", tree, text)) return "the script that reads the tree failed";
    const std::string t = Narrow(text.GetAsText());
    if (t.empty()) return "no FX tree named " + Narrow(CString(tree.c_str()));
    if (output == L"?dump") {      // every numeric parameter of every operator, appended to a file: to find what the FX viewer's V button changes
        char path[MAX_PATH] = {};
        GetTempPathA(MAX_PATH, path);
        const std::string file = std::string(path) + "xsivk_fxdump.txt";
        FILE* f = fopen(file.c_str(), "ab");
        if (!f) return "cannot write " + file;
        CValue selection;
        const std::string sel = Run(L"VkFxSel", tree, selection) ? Narrow(selection.GetAsText()) : "(selection script failed)";
        fprintf(f, "=== %lu\n%s\n# %s\n", (unsigned long)GetTickCount(), t.c_str(), sel.c_str());
        fclose(f);
        return "appended the tree to " + file + "; " + sel;
    }
    fx::Graph graph;
    std::string error;
    if (!fx::ParseTreeText(t, Narrow(CString(output.c_str())), graph, error, g_selected)) return error;
    std::ostringstream o;
    for (size_t i = 0; i < graph.nodes.size(); ++i) {
        const fx::Node& n = graph.nodes[i];
        o << i << ": " << n.type << (n.active ? "" : " (inactive)") << " <-";
        for (int u : n.inputs) o << ' ' << u;
        o << "  [" << n.params.size() << " parameters, " << n.curves.size() << " curves]\n";
    }
    o << "output: " << graph.output << "\n";
    const fx::Plan plan = fx::Compile(graph);
    o << "plan: " << plan.operations.size() << " operations";
    for (const fx::Operation& op : plan.operations) o << (op.fused() ? " [fused " : " [") << op.nodes.size() << "]";
    o << "\n";
    for (const std::string& s : plan.skipped) o << "skipped: " << s << "\n";
    for (const std::string& s : plan.notes) o << "note: " << s << "\n";
    if (!plan.error.empty()) o << "error: " << plan.error << "\n";
    return o.str();
}
