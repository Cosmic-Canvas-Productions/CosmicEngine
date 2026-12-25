#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d2d1.h>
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

// DirectWrite's grayscale bitmap renderer silently returns empty bounds for
// em sizes above 1,024. Keep its exact layout, advances and fallback face.
// Only these large glyphs need outline coverage. A software Direct2D target
// renders one clipped strip into a private top-down DIB, without a window.
class OutlinePainter {
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> white;
    struct Surface {
        HDC dc=CreateCompatibleDC(nullptr);
        HBITMAP image{};
        HGDIOBJ last{};
        ~Surface() {
            if (dc && last) SelectObject(dc,last);
            if (image) DeleteObject(image);
            if (dc) DeleteDC(dc);
        }
    };
public:
    ComPtr<ID2D1PathGeometry> outline(const DWRITE_GLYPH_RUN& run) {
        if (!factory)
            check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,factory.GetAddressOf()),"outline factory");
        ComPtr<ID2D1PathGeometry> path;
        check(factory->CreatePathGeometry(&path),"outline geometry");
        ComPtr<ID2D1GeometrySink> sink;
        check(path->Open(&sink),"outline sink");
        check(run.fontFace->GetGlyphRunOutline(run.fontEmSize,run.glyphIndices,run.glyphAdvances,
            run.glyphOffsets,run.glyphCount,run.isSideways,(run.bidiLevel&1u)!=0,sink.Get()),"glyph outlines");
        check(sink->Close(),"close outlines");
        return path;
    }
    void paint(ID2D1PathGeometry& path,float x,float y,LONG w,LONG h,std::vector<uint8_t>& alpha) {
        if (!target) {
            const auto properties=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),96.f,96.f);
            check(factory->CreateDCRenderTarget(&properties,&target),"outline target");
            check(target->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White),&white),"outline brush");
        }
        Surface surface;
        BITMAPINFO description{};
        auto& header=description.bmiHeader;
        header.biSize=sizeof(BITMAPINFOHEADER);
        header.biWidth=w;
        header.biHeight=-h;
        header.biPlanes=1;
        header.biBitCount=32;
        void* bits{};
        if (!surface.dc || !(surface.image=CreateDIBSection(surface.dc,&description,DIB_RGB_COLORS,&bits,nullptr,0)) ||
            !(surface.last=SelectObject(surface.dc,surface.image))) throw std::runtime_error("Cannot allocate outline surface");
        RECT area{0,0,w,h};
        check(target->BindDC(surface.dc,&area),"bind outline surface");
        target->BeginDraw();
        target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
        target->SetTransform(D2D1::Matrix3x2F::Translation(x,y));
        target->FillGeometry(&path,white.Get());
        check(target->EndDraw(),"paint outlines");
        GdiFlush();
        const auto* rgba=static_cast<const uint8_t*>(bits);
        for (size_t i=0;i<alpha.size();++i) alpha[i]=rgba[4*i];
    }
};

// DirectWrite shapes each label as a whole, including fallback fonts and
// bidirectional runs. Grayscale coverage has no subpixel channel ordering.
class Collector final : public IDWriteTextRenderer {
    std::atomic<ULONG> references{1};
    ComPtr<IDWriteFactory2> factory;
    struct Run {
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        RECT area{};
        ComPtr<ID2D1PathGeometry> path;
        float x{},y{};
    };
    OutlinePainter large;
    std::vector<Run> runs;
    RECT clip;
    RECT bounds;
    uint32_t budget;
    HRESULT error=S_OK;

    HRESULT draw(float x,float y,DWRITE_MEASURING_MODE measure,const DWRITE_GLYPH_RUN* run) {
        if (!run || !run->glyphCount) return S_OK;
        Run data;
        auto& rect=data.area;
        data.x=x-float(clip.left);
        data.y=y-float(clip.top);
        if (run->fontEmSize>1024) {
            data.path=large.outline(*run);
            D2D1_RECT_F box{};
            HRESULT hr=data.path->GetBounds(nullptr,&box);
            if (FAILED(hr)) return hr;
            if (!(box.left<box.right && box.top<box.bottom)) return S_OK;
            auto pixel=[](float v) { return LONG(std::clamp(v,0.f,float(1u<<24))); };
            rect={pixel(std::floor(box.left+data.x)),pixel(std::floor(box.top+data.y)),
                  pixel(std::ceil(box.right+data.x)),pixel(std::ceil(box.bottom+data.y))};
        } else {
            HRESULT hr=factory->CreateGlyphRunAnalysis(run,nullptr,DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
                measure,DWRITE_GRID_FIT_MODE_ENABLED,DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
                data.x,data.y,&data.analysis);
            if (FAILED(hr)) return hr;
            hr=data.analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1,&rect);
            if (FAILED(hr)) return hr;
        }
        rect.left=std::max(0L,rect.left);
        rect.top=std::max(0L,rect.top);
        rect.right=std::min(clip.right-clip.left,rect.right);
        rect.bottom=std::min(clip.bottom-clip.top,rect.bottom);
        if (rect.left>=rect.right || rect.top>=rect.bottom) return S_OK;
        bounds.left=std::min(bounds.left,rect.left);
        bounds.right=std::max(bounds.right,rect.right);
        bounds.top=std::min(bounds.top,rect.top);
        bounds.bottom=std::max(bounds.bottom,rect.bottom);
        runs.push_back(std::move(data));
        return S_OK;
    }
public:
    Collector(IDWriteFactory2* f,TextClip c,uint32_t bytes)
        :factory(f),clip{LONG(c.left),LONG(c.top),LONG(c.right),LONG(c.bottom)},
         bounds{LONG(c.right),LONG(c.bottom),0,0},budget(bytes) {}

    Coverage finish() {
        check(error,"coverage");
        if (bounds.left>=bounds.right || bounds.top>=bounds.bottom) return {};
        Coverage out{uint32_t(bounds.left+clip.left),uint32_t(bounds.top+clip.top),uint32_t(bounds.right-bounds.left),
                     uint32_t(bounds.bottom-bounds.top),{}};
        const auto size=uint64_t(out.stride())*out.height;
        if (size>budget) throw std::length_error("Visible label ink exceeds the canvas text budget");
        out.alpha.resize(size_t(size));
        // The layout can be much larger than the screen. Allocate only
        // the union of visible runs, and stream analysis in bounded strips.
        std::vector<uint8_t> scratch;
        bool ink=false;
        for (const auto& run:runs) {
            const auto w=uint32_t(run.area.right-run.area.left);
            for (LONG top=run.area.top;top<run.area.bottom;) {
                RECT rect=run.area;
                rect.top=top;
                rect.bottom=std::min(run.area.bottom,top+LONG(std::max(1u,(256u<<10)/w)));
                const auto h=uint32_t(rect.bottom-rect.top);
                scratch.resize(size_t(w)*h);
                if (run.path)
                    large.paint(*run.path.Get(),run.x-float(rect.left),run.y-float(top),LONG(w),LONG(h),scratch);
                else check(run.analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1,&rect,scratch.data(),
                           UINT32(scratch.size())),"coverage");
                for (uint32_t i=0;i<h;++i) {
                    auto* dst=out.alpha.data()+size_t(i+uint32_t(top-bounds.top))*out.stride()+
                              size_t(rect.left-bounds.left);
                    const auto* src=scratch.data()+size_t(i)*w;
                    for (uint32_t j=0;j<w;++j) {
                        unsigned a=src[j];
                        if (!a) continue;
                        dst[j]=uint8_t(a+((255u-a)*dst[j]+127)/255);
                        ink=true;
                    }
                }
                top=rect.bottom;
            }
        }
        if (!ink) return {};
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
    bool clipsInk() const noexcept override { return true; }
    Coverage paint(std::u16string_view text,TextStyle style) override {
        return paintVisible(text,style,{0,0,style.width,style.height},8u<<20);
    }

    Coverage paintVisible(std::u16string_view text,TextStyle style,TextClip clip,uint32_t bytes) override {
        // A 32,768-unit canvas can scale by at most 512. These bounds keep
        // integral coordinates exactly representable in the layout.
        if (!style.width || !style.height || style.width>(1u<<24) || style.height>(1u<<24) ||
            text.size()>4096 || style.flags>15 || uint32_t(style.align)>2 || !(style.size>=1 && style.size<=262144) ||
            clip.left>clip.right || clip.right>style.width || clip.top>clip.bottom || clip.bottom>style.height ||
            !bytes || bytes>(32u<<20))
            throw std::invalid_argument("Invalid DirectWrite label");
        if (text.empty() || clip.left==clip.right || clip.top==clip.bottom) return {};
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
        output.Attach(new Collector(factory.Get(),clip,bytes));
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
