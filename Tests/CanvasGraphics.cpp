#include <Renderer/StandardModel.hpp>
#include <UI/Canvas.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace cosmic;
namespace cu=cosmic::ui;

void check(bool pass,const char* why) { if (!pass) throw std::runtime_error(why); }
using Pixels=std::vector<uint32_t>;

standard::Model backdrop() {
    using namespace cosmic::standard;
    const std::array<Vertex,4> vertices{{
        {{-1,-1,0},{0,0,1},{0,0}},{{1,-1,0},{0,0,1},{1,0}},
        {{1,1,0},{0,0,1},{1,1}},{{-1,1,0},{0,0,1},{0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array sources{MeshSource{vertices,indices}};
    const std::array<uint8_t,4> paint{66,87,113,255}, surface{128,128,200,0};
    const std::array layers{TextureLayer{{1,paint},{1,surface}}};
    const std::array table{opaque(0)};
    return Model(sources,layers,table,0);
}

cu::Command panel(cu::Rect rect,uint32_t color,float radius=0) {
    cu::Command command{rect};
    command.top=command.bottom=color;
    command.radius=radius;
    return command;
}
uint32_t opaque(uint32_t rgb) { return 0xff000000|(rgb>>8); }

void expect(const Pixels& pixels,size_t i,uint32_t target,int tolerance=1) {
    auto value=pixels.at(i);
    for (unsigned shift=0;shift<32;shift+=8) {
        if (std::abs(int((value>>shift)&255)-int((target>>shift)&255))>tolerance) {
            std::cerr<<"Output pixel "<<i<<" expected "<<std::hex<<target<<" got "<<value<<std::dec<<'\n';
            throw std::runtime_error("Canvas color mismatch");
        }
    }
}

std::pair<uint64_t,uint64_t> usage(Renderer& renderer) {
    auto memory=renderer.memoryStats();
    uint64_t count=0;
    for (auto& h:memory.heaps) count+=h.allocations;
    return {count,memory.allocatedBytes()};
}

void checks(bool temporal,const char* save) {
    constexpr uint32_t w=512,h=288;
    auto model=backdrop();
    auto geometry=model.geometry();
    RendererOptions options;
    options.validate=true;
    options.multisample=false;
    options.path=RenderPath::GBuffer;
    options.rays=RayMode::Off;
    options.ambient=AmbientMode::Off;
    options.optics=false;
    options.antialiasing=temporal ? AntiAliasing::Temporal : AntiAliasing::Off;
    options.denoise=false;
    options.viewportCapacity=1;
    options.shareFrameScratch=temporal;
    Renderer renderer(OffscreenTarget{w,h},geometry,standard::shaders(geometry),options);
    auto scene=model.createScene();
    scene->add(0,glm::mat4(1),std::array{0u});
    View view{{0,0,4},{0,0,0},1.04f,0,true};
    Pixels out(size_t(w)*h);
    auto draw=[&]{ renderer.renderDisplay(view,*scene,out); };
    draw();
    draw();
    auto baseline=out;
    auto cold=usage(renderer);
    cu::Canvas canvas;
    cu::Transfer transfer;
    cu::Presentation page{canvas,{float(w),float(h),0},{},{},&transfer};
    view.canvas=&page;
    draw();
    check(usage(renderer)==cold && !transfer.draws && (temporal || out==baseline),"Empty canvas changed the scene");

    constexpr uint32_t dark=0x102034ff, coral=0xf18268ff, mint=0x86f5baff,blue=0x317ac9ff;
    auto circle=panel({20,20,76,76},mint);
    circle.kind=cu::Kind::Arc;
    circle.stroke=8;
    circle.value=.5f;
    auto rect=panel({120,25,120,58},blue,12);
    rect.stroke=3;
    rect.edge=coral;
    cu::Command label{{42,110,428,105},cu::Kind::Label};
    constexpr std::u16string_view caption=u"Aster  \u00b7  \u039a\u03cc\u03c3\u03bc\u03bf\u03c2";
    label.count=uint32_t(caption.size());
    label.value=38;
    label.flags=uint32_t(cu::Face::Medium);
    label.align=cu::Align::Center;
    auto spectrum=panel({0,0,200,30},blue);
    spectrum.bottom=mint;
    spectrum.anchor=cu::Anchor::BottomRight;
    cu::Command start{{300,25,72,48},cu::Kind::Clip},end{{},cu::Kind::EndClip};
    auto blend=panel({190,109,66,74},0xffffff80);
    cu::Command digits{{16,221,216,54},cu::Kind::Counter};
    digits.first=label.count;
    digits.count=10;
    digits.flags=uint32_t(cu::Face::Mono);
    digits.value=32;
    std::u16string message(caption);
    message+=u"0123456789";
    std::array widgets{panel({0,0,float(w),float(h)},dark),circle,rect,start,
        panel({290,18,140,110},coral),end,spectrum,blend,panel({150,102,150,90},dark),label,digits};
    widgets[7].area={397,25,66,48};
    page.commands=widgets;
    page.text=message;
    draw();
    check(transfer.draws==18 && transfer.uploadedMaskBytes>0,"Initial canvas upload");
    auto reference=out;
    draw();
    check(transfer.uploadedMaskBytes>0 && out==reference,"Independent upload for the second frame slot");
    // Both fenced slots must expose the same packed rows as an owning
    // readback. Consume the span before rendering the next frame.
    for (int i=0;i<2;++i) {
        const auto mapped=renderer.renderMappedDisplay(view,*scene);
        check(std::ranges::equal(mapped,reference),"Mapped display changed BGRA pixels");
    }
    const auto single=usage(renderer);
    renderer.setAllocationLimit(single.second);
    const auto limited=renderer.renderMappedDisplay(view,*scene);
    check(!renderer.retainMappedDisplay() && usage(renderer)==single && std::ranges::equal(limited,reference),
          "An optional display reservation consumed the scene budget");
    renderer.setAllocationLimit(0);
    const auto previous=renderer.renderMappedDisplay(view,*scene);
    if (renderer.retainMappedDisplay()) {
        check(!renderer.retainMappedDisplay(),"Reserved the same frame twice");
        widgets[1].value=.125f;
        const auto next=renderer.renderMappedDisplay(view,*scene);
        check(previous.data()!=next.data() && std::ranges::equal(previous,reference) &&
              !std::ranges::equal(previous,next),"Next draw overwrote a retained display");
        widgets[1].value=circle.value;
        draw();
        check(out==reference,"Restoring the original canvas changed its pixels");
    }
    auto active=usage(renderer);
    auto at=[](uint32_t x,uint32_t y){return size_t(y)*w+x;};
    expect(out,at(2,2),opaque(dark));
    expect(out,at(92,58),opaque(mint));
    expect(out,at(24,58),opaque(dark));
    expect(out,at(58,58),opaque(dark));
    expect(out,at(120,25),opaque(dark));
    expect(out,at(122,50),opaque(coral));
    expect(out,at(165,50),opaque(blue));
    expect(out,at(299,35),opaque(dark));
    expect(out,at(300,35),opaque(coral));
    expect(out,at(371,72),opaque(coral));
    expect(out,at(372,72),opaque(dark));
    expect(out,at(371,73),opaque(dark));
    check(out[at(419,50)]!=opaque(dark) && out[at(419,50)]!=0xffffffffu,"Missing transparency");
    check(out[at(403,261)]!=out[at(403,285)],"Gradient lost");
    size_t lit=0;
    for (uint32_t y=110;y<214;++y) for (uint32_t x=42;x<470;++x)
        lit+=(out[at(x,y)]&255)>128;
    check(lit>500,"Glyphs were not visible");
    for (unsigned shift=1;shift<=10;++shift) {
        for (unsigned i=0;i<10;++i) message[caption.size()+i]=char16_t('0'+(shift+i)%10);
        draw();
        check(!transfer.uploadedMaskBytes && usage(renderer)==active,"A counter reuploaded a texture");
        for (unsigned cell=0;cell<10;++cell) {
            unsigned bright=0;
            for (unsigned y=222;y<274;++y) for (unsigned x=0;x<20;++x) {
                auto pixel=out[at(16+20*cell+x,y)];
                check(pixel==reference[at(16+20*((shift+cell)%10)+x,y)],"Counter displayed the wrong digit");
                bright+=(pixel&255)>128;
            }
            check(bright>15,"Counter digit was blank");
        }
    }
    for (unsigned i=0;i<24;++i) {
        widgets[1].value=(i+1)/24.f;
        draw();
        check(!transfer.uploadedMaskBytes && usage(renderer)==active,"A moving arc reuploaded text or leaked storage");
    }
    widgets[1]=circle;
    draw();
    check(out==reference,"Drawing order changed after an animation");
    if (save && !temporal) check(renderer.render(view,*scene,save),"Cannot capture the canvas");
    if (temporal) {
        renderer.setRenderScale(.5f);
        draw();
        check(renderer.memoryStats().rasterWidth==w/2 && out==reference,"Scene scaling changed the interface");
        renderer.setRenderScale(1);
    }
    auto small=renderer.createViewport(112,64);
    View camera=view;
    camera.canvas=nullptr;
    check(renderer.renderViewport(small,camera,*scene),"Cannot draw the camera layer");
    std::array layers{ViewportLayer{small,{.08f,.1f},{.4f,.55f},2,{1,0,0}}};
    view.layers=layers;
    draw();
    check(out==reference,"Camera layer scissor or viewport leaked into UI");
    view.layers={};
    renderer.destroyViewport(small);
    page.text=u"Night  \u00b7  \u039a\u03cc\u03c3\u03bc\u03bf\u03c20123456789";
    draw();
    check(out!=reference && transfer.uploadedMaskBytes,"A changed label was stale");
    page.text=message;
    draw();
    draw();
    check(out==reference,"Stale data survived a text replacement");
    std::array many{label,label,label,label,label,label,label,label,label,label,label,label,label,
        label,label,label,label,label,label,label,label,label,label,label,label,label,label,label};
    page.commands=many;
    draw();
    check(transfer.draws==many.size() && canvas.current().masks().size()==1,"Repeated labels were duplicated");
    auto needed=transfer.quadCapacity;
    draw();
    check(transfer.quadCapacity==needed,"Asymmetric growth");
    page.commands=widgets;
    draw();
    check(out==reference,"Buffer growth changed the displayed interface");
    renderer.resize(OffscreenTarget{800,360});
    out.resize(800*360);
    draw();
    check(canvas.current().width()==800 && canvas.current().height()==360 &&
          canvas.current().quads()[4].bounds.x==550,"Anchored canvas ignored new output size");
    (void)renderer.renderMappedDisplay(view,*scene);
    const bool reserved=renderer.retainMappedDisplay();
    const auto large=usage(renderer);
    renderer.resize(OffscreenTarget{800,360});
    check(usage(renderer)==large,"An unchanged size dropped a readback");
    renderer.resize(OffscreenTarget{w,h});
    if (reserved)
        check(usage(renderer).second+800*360*sizeof(uint32_t)<=large.second,
              "Resizing retained a spare display allocation");
    check(!renderer.retainMappedDisplay(),"Reserved a display at a stale extent");
    out.resize(w*h);
    draw();
    check(out==reference,"Resizing back changed the display");
    view.canvas=nullptr;
    draw();
    draw();
    check(temporal || out==baseline,"Removing the interface changed the scene");
    renderer.waitIdle();
    std::cout<<(temporal ? "Temporal" : "Native")<<" canvas passed, text pixels="<<lit
             <<" fixed allocations="<<active.first<<" bytes="<<active.second
             <<" with no mask writes in 24 moving frames and 100 changing digits\n";
}
} // namespace

int main(int argc,char** argv) {
    try {
        if (argc>2) throw std::invalid_argument("Supply one optional capture path");
        checks(false,argc==2 ? argv[1] : nullptr);
        checks(true,nullptr);
        check(!cosmic::Renderer::validationErrors(),"Canvas validation errors");
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
