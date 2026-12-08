#ifndef FIT3_MAPMODE_H
#define FIT3_MAPMODE_H
/* Map draw mode while the resident Music player streams (docs/map-app.md, "Route only while music plays"). Pure, host-tested
   (tests/mapmode_test.c). A full frame (water, roads, route) costs 10 to 15 ms at priority 41 and preempts the audio engine
   (priority 10); a route-only frame (mf_render_route) does not rasterize the roads.

   No state: the map is drawn in full when no music streams (the default, unchanged) or the screen was touched less than
   MM_HOLD_MS ago (the frame that follows a pan, zoom, rotate or centre, and the settling of an eased move it started).
   After the hold, while music plays, the map goes back to the route alone, whatever the view. */
#include <stdint.h>

#define MM_HOLD_MS 3000u        /* the map's TOUCH_FAST_MS: the same 3 s that gives full speed after a touch */

static inline int mm_full(int music, int route_only, uint32_t idle_ms) { return !route_only || !music || idle_ms < MM_HOLD_MS; }
#endif
