/* What the client's drawing code needs from the console, for tests/draw.c */
#include "valhalla.h"
#define vh_scratch(p, n) ((void)(p))
#define vh_fb_present(p, w, h) ((void)(p))
#define vh_log(s) puts(s)
