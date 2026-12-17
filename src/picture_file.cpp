#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "picture_file.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <system_error>
#include <vector>

namespace prism {
bool write_picture(const std::filesystem::path& path,std::span<const std::uint8_t> rgba,unsigned width,unsigned height,
                   bool jpeg,float quality,bool alpha)
{
    using Microsoft::WRL::ComPtr;
    if (!width || !height || rgba.size()!=std::size_t(width)*height*4) return false;
    alpha=alpha && !jpeg;
    const std::size_t channels=alpha ? 4 : 3;
    std::vector<std::uint8_t> bgr(std::size_t(width)*height*channels);
    for (std::size_t i=0,o=0;i<rgba.size();i+=4,o+=channels) {
        bgr[o]=rgba[i+2]; bgr[o+1]=rgba[i+1]; bgr[o+2]=rgba[i];
        // What is wholly transparent has no colour.
        if (alpha) { bgr[o+3]=rgba[i+3]; if (!bgr[o+3]) bgr[o]=bgr[o+1]=bgr[o+2]=0; }
    }
    const WICPixelFormatGUID wanted=alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    auto temporary=path; temporary+=L".tmp";
    bool written=false;
    {
        ComPtr<IWICImagingFactory> factory; ComPtr<IWICStream> stream; ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame; ComPtr<IPropertyBag2> options;
        WICPixelFormatGUID format=wanted;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(temporary.c_str(),GENERIC_WRITE)) &&
            SUCCEEDED(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng,nullptr,&encoder)) &&
            SUCCEEDED(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame,&options))) {
            if (jpeg && options) {
                PROPBAG2 option{}; wchar_t name[]=L"ImageQuality"; option.pstrName=name;
                VARIANT value; VariantInit(&value); value.vt=VT_R4; value.fltVal=quality;
                options->Write(1,&option,&value);
            }
            written=SUCCEEDED(frame->Initialize(options.Get())) && SUCCEEDED(frame->SetSize(width,height)) &&
                    SUCCEEDED(frame->SetPixelFormat(&format)) && IsEqualGUID(format,wanted) &&
                    SUCCEEDED(frame->WritePixels(height,UINT(width*channels),UINT(bgr.size()),bgr.data())) &&
                    SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        }
    }
    std::error_code ignored;
    if (written && MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)) return true;
    std::filesystem::remove(temporary,ignored);
    return false;
}
}
