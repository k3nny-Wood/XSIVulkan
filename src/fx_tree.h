// Softimage's FX Tree as an fx::Graph (docs/PLAN_FXTREE.md, step 2). The FX Tree is not in the C++ API: it is read through a
// VBScript procedure (the object model: tree.FxOperators, op.GetConnectedOperator, op.Parameters), only when it changed.
#pragma once
#include "fx_graph.h"
#include <string>

// Softimage side. tree: the FX Tree's name; output: the operator to show ("" : the last one nothing else uses).
void FxTreeUpdate(const std::wstring& tree, const std::wstring& output);
const fx::Graph* FxTreeGraph(unsigned long long& version);    // null: no tree (or none found)
void FxTreeDirty();                                           // something may have changed (events call this)
void FxTreeNoteChange(const std::string& objectName);         // a parameter changed: dirty when it is the tree's
void FxTreeTimeChanged();                                      // the frame changed
void FxTreeSelect(const std::string& operatorFullName);        // the user clicked or moved an operator ("FxTree.Name"): the viewport shows the chain up to it
bool FxTreeTick();                                             // timer: re-reads the shown tree; true when the graph changed
void FxTreeReset();
std::string FxTreeDescribe(const std::wstring& tree, const std::wstring& output);   // reads now and describes graph and plan (the XsiVkFxTree command)
