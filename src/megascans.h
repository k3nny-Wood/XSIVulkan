// Megascans: assets sent by Quixel Bridge (or described in a .json file) are imported and given a Cycles material.
#pragma once
#include <string>

void MegascansStartLink();   // listens for Bridge on localhost port 28888
void MegascansStopLink();    // must run before the add-on is unloaded
bool MegascansLinked();
void MegascansTick();        // main thread: builds what has arrived
bool MegascansImportFile(const std::wstring& path);
std::wstring MegascansAskForFile();   // "" when cancelled
