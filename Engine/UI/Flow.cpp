// Both hosts use the same validated, allocation-free layout rules.
#include "Flow.hpp"
#include "../Interop/Runtime.h"

namespace portable = cosmic::ui::portable;

extern "C" COSMIC_API int cosmic_ui_layout_v1(const portable::Element* nodes,int length,
                                              portable::Box area,portable::Region* result) {
    return portable::layout(nodes,length,area,result);
}

extern "C" COSMIC_API int cosmic_ui_target_v1(const portable::Element* nodes,const portable::Region* out,
                                              int length,int direction,int current,float x,float y) {
    return portable::target(nodes,out,length,direction,current,x,y);
}
