#include <Managed/GameOverlay.hpp>
#include "AllocationProbe.hpp"
#include <iostream>

namespace {
using namespace cosmic;

void check(bool pass,const char* message) {
    if (!pass) throw std::runtime_error(message);
}

void overlay() {
    managed::GameOverlay overlay;
    ui::Command panel{{1,2,20,40}};
    View view{};
    failAfter=0;
    overlay.assign(nullptr,0,nullptr,0);
    overlay.attach(view);
    bool failed=false;
    try { overlay.assign(&panel,1,nullptr,0); }
    catch (const std::bad_alloc&) { failed=true; }
    failAfter=SIZE_MAX;
    check(failed,"Missing storage allocation failure");
    overlay.attach(view);
    check(!view.canvas,"Failed allocation published a UI frame");

    overlay.assign(&panel,1,u"A",1);
    panel.area.width=0;
    overlay.attach(view);
    check(view.canvas && view.canvas->commands.size()==1 && view.canvas->commands[0].area.width==20 &&
          view.canvas->text==u"A","Overlay did not own a copy of the input");
    try {
        overlay.assign(&panel,2049,nullptr,0);
        throw std::runtime_error("Oversized UI input accepted");
    } catch (const std::invalid_argument&) {}
    overlay.attach(view);
    check(view.canvas && view.canvas->text==u"A","Rejected input changed the previous frame");

    bool rejected=false;
    try {
        overlay.read([](void*,managed::UiBuffer* out)->int32_t {
            out->text[0]=u'B';
            return 1;
        },nullptr);
    } catch (const std::runtime_error&) { rejected=true; }
    overlay.attach(view);
    check(rejected && !view.canvas,"Failed callback left partial contents visible");
    overlay.read([](void*,managed::UiBuffer* out)->int32_t {
        out->commands[0]=ui::Command{{0,0,40,40}};
        out->count=1;
        out->units=0;
        return 0;
    },nullptr);
    overlay.attach(view);
    check(view.canvas && view.canvas->commands.size()==1 && view.canvas->text.empty(),"Callback recovery failed");
    overlay.assign(nullptr,0,nullptr,0);
    overlay.attach(view);
    check(!view.canvas,"An empty frame kept the overlay active");
}
} // namespace

int main() {
    try {
        overlay();
        std::cout<<"UI storage, rejected copies and callback recovery passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
