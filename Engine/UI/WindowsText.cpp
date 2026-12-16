#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dwrite_2.h>
#include <wrl/client.h>
#include "Canvas.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace cosmic::ui {
namespace {
using Microsoft::WRL::ComPtr;

void check(HRESULT hr,const char* operation) {
    if (hr==E_OUTOFMEMORY) throw std::bad_alloc();
    if (FAILED(hr)) throw std::runtime_error(std::string("DirectWrite ")+operation+
                                             " failed ("+std::to_string(hr)+")");
}

// DirectWrite shapes each label as a whole, including fallback fonts and
// bidirectional runs. Grayscale coverage has no subpixel channel ordering.
class Collector final : public IDWriteTextRenderer {
    std::atomic<ULONG> references{1};
    ComPtr<IDWriteFactory2> factory;
    std::vector<uint8_t> pixels,scratch;
    uint32_t width,height;
    RECT bounds;
    HRESULT error=S_OK;

    HRESULT draw(float x,float y,DWRITE_MEASURING_MODE measure,const DWRITE_GLYPH_RUN* run) {
        if (!run || !run->glyphCount) return S_OK;
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        HRESULT hr=factory->CreateGlyphRunAnalysis(run,nullptr,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
            measure,DWRITE_GRID_FIT_MODE_ENABLED,DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,x,y,&analysis);
        if (FAILED(hr)) return hr;
        constexpr auto type=DWRITE_TEXTURE_ALIASED_1x1;
        RECT rect{};
        hr=analysis->GetAlphaTextureBounds(type,&rect);
        if (FAILED(hr)) return hr;
        rect.left=std::max(0L,rect.left);
        rect.top=std::max(0L,rect.top);
        rect.right=std::min(LONG(width),rect.right);
        rect.bottom=std::min(LONG(height),rect.bottom);
        if (rect.left>=rect.right || rect.top>=rect.bottom) return S_OK;
        auto w=uint32_t(rect.right-rect.left),h=uint32_t(rect.bottom-rect.top);
        scratch.resize(size_t(w)*h);
        hr=analysis->CreateAlphaTexture(type,&rect,scratch.data(),UINT32(scratch.size()));
        if (FAILED(hr)) return hr;
        for (uint32_t i=0;i<h;++i) {
            auto* dst=pixels.data()+size_t(i+uint32_t(rect.top))*width+rect.left;
            const auto* src=scratch.data()+size_t(i)*w;
            for (uint32_t j=0;j<w;++j) {
                unsigned a=src[j];
                if (!a) continue;
                dst[j]=uint8_t(a+((255u-a)*dst[j]+127)/255);
                LONG px=LONG(j)+rect.left,py=LONG(i)+rect.top;
                bounds.left=std::min(bounds.left,px);
                bounds.right=std::max(bounds.right,px+1);
                bounds.top=std::min(bounds.top,py);
                bounds.bottom=std::max(bounds.bottom,py+1);
            }
        }
        return S_OK;
    }
public:
    Collector(IDWriteFactory2* f,uint32_t w,uint32_t h)
        :factory(f),pixels(size_t(w)*h),width(w),height(h),bounds{LONG(w),LONG(h),0,0} {}

    Coverage finish() const {
        check(error,"coverage");
        if (bounds.left>=bounds.right || bounds.top>=bounds.bottom) return {};
        Coverage out{uint32_t(bounds.left),uint32_t(bounds.top),uint32_t(bounds.right-bounds.left),
                     uint32_t(bounds.bottom-bounds.top),{}};
        out.alpha.resize(size_t(out.stride())*out.height);
        for (uint32_t y=0;y<out.height;++y)
            std::memcpy(out.alpha.data()+size_t(y)*out.stride(),
                        pixels.data()+size_t(out.y+y)*width+out.x,out.width);
        return out;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) noexcept override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (iid!=__uuidof(IUnknown) && iid!=__uuidof(IDWritePixelSnapping) &&
            iid!=__uuidof(IDWriteTextRenderer)) return E_NOINTERFACE;
        *out=static_cast<IDWriteTextRenderer*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() noexcept override {
        ULONG left=--references;
        if (left==0) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*,BOOL* disabled) noexcept override {
        *disabled=FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*,DWRITE_MATRIX* m) noexcept override {
        *m={1,0,0,1,0,0};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*,FLOAT* scale) noexcept override {
        *scale=1;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*,FLOAT x,FLOAT y,DWRITE_MEASURING_MODE measure,
        DWRITE_GLYPH_RUN const* run,DWRITE_GLYPH_RUN_DESCRIPTION const*,IUnknown*) noexcept override {
        if (FAILED(error)) return error;
        try { error=draw(x,y,measure,run); }
        catch (const std::bad_alloc&) { error=E_OUTOFMEMORY; }
        catch (...) { error=E_FAIL; }
        return error;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*,FLOAT,FLOAT,DWRITE_UNDERLINE const*,IUnknown*) noexcept override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*,FLOAT,FLOAT,DWRITE_STRIKETHROUGH const*,IUnknown*) noexcept override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*,FLOAT,FLOAT,IDWriteInlineObject*,BOOL,BOOL,IUnknown*) noexcept override {
        return E_NOTIMPL;
    }
};

class WindowsText final : public TextEngine {
    ComPtr<IDWriteFactory2> factory;
public:
    Coverage paint(std::u16string_view text,TextStyle style) override {
        if (!style.width || !style.height || style.width>8192 || style.height>8192 ||
            style.width*style.height>(4u<<20) || text.size()>4096 || style.flags>15 ||
            uint32_t(style.align)>2 || !(style.size>=1 && style.size<=1024))
            throw std::invalid_argument("Invalid DirectWrite label");
        if (text.empty()) return {};
        if (!factory) {
            ComPtr<IDWriteFactory> base;
            check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(base.GetAddressOf())),"startup");
            check(base.As(&factory),"version");
        }
        auto face=Face(style.flags&3u);
        auto weight=face==Face::Bold ? DWRITE_FONT_WEIGHT_BOLD :
                    face==Face::Medium ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
        ComPtr<IDWriteTextFormat> format;
        check(factory->CreateTextFormat(face==Face::Mono ? L"Consolas" : L"Segoe UI",nullptr,
            weight,DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,style.size,L"en-us",&format),"format");
        bool rtl=(style.flags&rightToLeft)!=0;
        if (rtl) check(format->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT),"direction");
        auto align=style.align==Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER :
            (style.align==Align::Left)!=rtl ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING;
        check(format->SetTextAlignment(align),"alignment");
        check(format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER),"vertical alignment");
        check(format->SetWordWrapping((style.flags&wrapText) ? DWRITE_WORD_WRAPPING_WRAP :
                                        DWRITE_WORD_WRAPPING_NO_WRAP),"wrapping");
        // This is a cache miss. Copy the text into native wchar_t storage
        // without relying on type aliasing between char16_t and wchar_t.
        static_assert(sizeof(wchar_t)==sizeof(char16_t));
        std::wstring chars(text.size(),L'\0');
        std::memcpy(chars.data(),text.data(),text.size()*sizeof(char16_t));
        ComPtr<IDWriteTextLayout> line;
        check(factory->CreateTextLayout(chars.data(),UINT32(chars.size()),format.Get(),
              float(style.width),float(style.height),&line),"layout");
        ComPtr<Collector> output;
        output.Attach(new Collector(factory.Get(),style.width,style.height));
        check(line->Draw(nullptr,output.Get(),0,0),"drawing");
        return output->finish();
    }
};
} // namespace

std::unique_ptr<TextEngine> systemText() {
    return std::make_unique<WindowsText>();
}
} // namespace cosmic::ui
#endif
