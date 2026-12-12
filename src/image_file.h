#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Reads ordinary picture files (JPEG, PNG, BMP with 8 bits per channel) with Windows' own decoders, which, unlike
// Softimage's, may run on several threads at once. Both functions may be called from any thread.

// The picture's size. False when the file is not one that is read here (or is wider or higher than 16384).
bool ImageFileSize(const std::wstring& path, int& width, int& height);

// RGBA bytes, bottom row first.
bool ImageFileRead(const std::wstring& path, std::vector<uint8_t>& rgba, int& width, int& height);

// Writes a PNG (8 bits per channel, no alpha) from RGBA bytes, bottom row first (as OpenGL reads them). `err` says why not.
bool ImageFileWritePng(const std::wstring& path, const std::vector<uint8_t>& rgba, int width, int height, std::string& err);
