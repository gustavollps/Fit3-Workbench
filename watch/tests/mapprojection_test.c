#include <assert.h>
#include <stdio.h>
#include "../mapfile.h"

int main(void) {
    int angle, pos, x, y, ax, ay, dx, dy, prev, prev_y; MdView v;
    /* A following centre moves east; stationary features cannot move east.
       This includes metre boundaries where separately rounded offsets reversed a pixel. */
    for (angle = 0; angle < 360; angle++) {
        md_view_init(&v, 0, 0, (md_u32)angle, 1024); prev = prev_y = 0;
        for (pos = 0; pos < 640; pos++) {
            v.cx = pos; md_view_update(&v);
            assert(md_project(&v, 40, 0, 1024, 1024, &x, &y));
            mf_area_project(&v, 40, 0, 1024, 1024, &ax, &ay);
            assert(mf_screen16(&v, 640, 0, 1024, 1024, &dx, &dy));
            assert(x == ax && y == ay && x == dx && y == dy);
            if (pos) {
                if (v.c >= 0) assert(x <= prev); else assert(x >= prev);
                if (v.s >= 0) assert(y >= prev_y); else assert(y <= prev_y);
            }
            prev = x; prev_y = y;
        }
    }
    puts("mapprojection_test passed");
    return 0;
}
