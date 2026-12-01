#include <windows.h>
#include <wincodec.h>
#include "image_file.h"
#include <algorithm>
#include <cwctype>

namespace {

template <class T> struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
};

// COM for the calling thread; the host may already have set it up its own way, which serves just as well
struct Apartment {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

struct File {
    Apartment apartment;   // first member: released last
    Com<IWICImagingFactory> factory;
    Com<IWICBitmapDecoder> decoder;
    Com<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0, channels = 0;
    bool blueFirst = true;

    bool open(const std::wstring& path) {
        const size_t dot = path.find_last_of(L'.');
        if (dot == std::wstring::npos) return false;
        std::wstring type = path.substr(dot + 1);
        std::transform(type.begin(), type.end(), type.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
        if (type != L"jpg" && type != L"jpeg" && type != L"png" && type != L"bmp") return false;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory.p)))) return false;
        if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder.p))) return false;
        if (FAILED(decoder->GetFrame(0, &frame.p)) || FAILED(frame->GetSize(&width, &height))) return false;
        if (!width || !height || width > 16384 || height > 16384) return false;
        WICPixelFormatGUID format;
        if (FAILED(frame->GetPixelFormat(&format))) return false;
        // palettes, 16 bits per channel, CMYK and the like are left to Softimage
        if (format == GUID_WICPixelFormat8bppGray) channels = 1;
        else if (format == GUID_WICPixelFormat24bppBGR) channels = 3;
        else if (format == GUID_WICPixelFormat24bppRGB) { channels = 3; blueFirst = false; }
        else if (format == GUID_WICPixelFormat32bppBGRA) channels = 4;
        else if (format == GUID_WICPixelFormat32bppRGBA) { channels = 4; blueFirst = false; }
        else return false;
        return true;
    }
};

}  // namespace

bool ImageFileSize(const std::wstring& path, int& width, int& height) {
    File f;
    if (!f.open(path)) return false;
    width = int(f.width); height = int(f.height);
    return true;
}

bool ImageFileRead(const std::wstring& path, std::vector<uint8_t>& rgba, int& width, int& height) {
    try {
        File f;
        if (!f.open(path)) return false;
        const size_t stride = size_t(f.width) * f.channels, bytes = stride * f.height;
        if (bytes > 0x7fffffffu) return false;
        std::vector<uint8_t> raw(bytes);
        if (FAILED(f.frame->CopyPixels(nullptr, UINT(stride), UINT(bytes), raw.data()))) return false;
        rgba.assign(size_t(f.width) * f.height * 4, 255);
        const int red = f.channels == 1 ? 0 : f.blueFirst ? 2 : 0, green = f.channels == 1 ? 0 : 1, blue = f.channels == 1 ? 0 : f.blueFirst ? 0 : 2;
        for (UINT y = 0; y < f.height; ++y) {
            const uint8_t* in = &raw[size_t(y) * stride];
            uint8_t* out = &rgba[size_t(f.height - 1 - y) * f.width * 4];
            for (UINT x = 0; x < f.width; ++x, in += f.channels, out += 4) {
                out[0] = in[red]; out[1] = in[green]; out[2] = in[blue];
                if (f.channels == 4) out[3] = in[3];
            }
        }
        width = int(f.width); height = int(f.height);
        return true;
    } catch (...) {   // out of memory on a thread of our own would otherwise end the host
        return false;
    }
}
