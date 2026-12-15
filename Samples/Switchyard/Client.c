#include "Switchyard.h"
#include <stddef.h>
#include <string.h>

// A C17 client exercises the same packed frame that managed code reads.
_Static_assert(sizeof(SyFrame)==256 && offsetof(SyFrame,carts)==64, "Frame ABI");
_Static_assert(sizeof(SyCart)==16 && sizeof(SyCheckpoint)==40, "Checkpoint ABI");

int main(void) {
    SySession *first = NULL, *copy = NULL;
    SyFrame a, b;
    int status = 1;
    if (sy_version()!=SY_VERSION || sy_open(144,0,&first,&a)!=SY_OK ||
        a.phase!=SY_WAITING || a.next!=SY_UP || a.countdown!=288 || !a.carts[0].actor) goto done;
    for (uint64_t t=1;t<=289;++t)
        if (sy_step(first,t,SY_UP,t==1 ? SY_START : 0,&a)!=SY_OK) goto done;
    if (a.phase!=SY_RUNNING || a.carts[0].route!=SY_UP || a.next!=SY_DOWN || a.countdown!=143 ||
        sy_restore(&a.state,&copy,&b)!=SY_OK || memcmp(&a,&b,sizeof(a))) goto done;
    for (uint64_t t=290;t<=2160;++t) {
        const uint32_t gate = a.next ? a.next : SY_CENTER;
        if (sy_step(first,t,gate,0,&a)!=SY_OK || sy_step(copy,t,gate,0,&b)!=SY_OK ||
            memcmp(&a,&b,sizeof(a))) goto done;
    }
    if (a.phase==SY_COMPLETE && a.score==12 && a.delivered==12 && a.matched==4095) status=0;
done:
    sy_close(copy);
    sy_close(first);
    return status;
}
