/* Chex Quest client: shared declarations. The client only draws, plays sounds and
 * turns input into commands; the server's view is the whole truth about the game. */
#ifndef CL_H
#define CL_H
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "valhalla.h"
#include "../shared.h"

#define PI 3.14159265f

/* ---- data built by tools/build_data.py */
typedef struct { int16_t page, x, y, w, h, left, top, pad; } pic_t;
typedef struct { int32_t floor, ceiling; uint16_t floorpic, ceilingpic; int16_t light, special; float fa, fb, ca, cb, fk, ck; } gsector_t; /* height at x, y = floor + fk + fa x + fb y */
typedef struct { int16_t xoff, yoff; uint16_t top, bottom, mid, sector; } gside_t;
typedef struct { int16_t x1, y1, x2, y2; uint16_t flags, special; } gline_t;
typedef struct { float x1, y1, x2, y2, offset; uint16_t side, back, line, dir; } gseg_t;
typedef struct { int32_t sector, firstseg, nsegs, firstpoint, npoints; } gsub_t;
typedef struct { float x, y, dx, dy; int16_t box[2][4]; uint32_t child[2]; } gnode_t;
typedef struct { float x, y; } gpoint_t;
typedef struct { int32_t target, control; uint16_t alpha, flags, pic, type; } gstack_t; /* a slab in sector `target`, from the floor to the ceiling of `control` */
typedef struct { float pan[2][2], turn[2], scroll[2][2]; int16_t light[2]; } gsecx_t; /* floor, then ceiling */
typedef struct { int16_t dx[3], dy[3], light, fixed; float su, sv; } gsidex_t; /* top, middle, bottom */
typedef struct { float x1, y1, x2, y2; uint16_t pic, leaf; float dx, dy; } gleaf_t; /* a wall of sliding door `leaf` */
extern struct geo {
  int nsectors, nsides, nlines, nsegs, nsubs, nnodes, npoints, nverts, nstacks, nsecx, nsidex, nleaves; /* secx, sidex: none, or one each */
  gsector_t *sectors; gside_t *sides; gline_t *lines; gseg_t *segs; gsub_t *subs; gnode_t *nodes; gpoint_t *points; gstack_t *stacks; gsecx_t *secx; gsidex_t *sidex; gleaf_t *leaves;
  int *firststack; /* nsectors + 1 of them: slabs are sorted by sector */
} geo;
extern int numpics, numpages, texfirstflat, skies[3] /* per episode */, skyflat, hole, lastrows;
extern pic_t *pics;
extern uint8_t *pagedata;      /* numpages x PAGE x PAGE, palette indices */
extern uint8_t *lut;           /* 34 light levels x 256 colours x RGB */
enum { PAGE = 2048, LEVELS = 34 };
enum { LOAD_DONE = 1, LOAD_WAIT = 2 }; /* 0 = missing or damaged */
int LoadGame(int game);        /* asks for a game's pictures; the old ones stay until LoadMore has them all */
int LoadMore(void);
extern cq_levels levels;       /* of the game LoadGame was last asked for */
int LoadLevelGeo(int game, int level);
int LoadedGame(void);          /* the game whose pictures are loaded, -1 = none */
int PicNamed(const char *name); /* -1 if missing; remember the answer, this searches */
int AnimatedPic(int pic, int tics);
const int16_t *SpriteFrame(int sprite, int frame); /* 8 rotations: +-(pic+1), 0 = none */

/* ---- the view, now and one tick ago */
extern struct state {
  cq_view v;
  int valid, nmobjs;
  cq_mobj mobj[1200];
  gsector_t *sector;           /* geo.sectors with this tick's changes */
  gside_t *side;
} now, before;
extern float tickfrac;         /* 0 = before, 1 = now */

/* ---- drawing: convex polygons, in passes both backends share */
enum { PASS_SKY, PASS_SKYDEPTH, PASS_OPAQUE, PASS_MASKED, PASS_BLEND, PASS_WEAPON, PASS_2D, NPASSES };
enum { VF_TRANSLATE = 3, VF_BRIGHT = 4, VF_FUZZ = 8 };
typedef struct { float x, y, z, u, v; int16_t rx, ry, rw, rh; uint8_t page, light, flags, alpha; } vertex_t;
typedef struct { uint32_t first; uint16_t n; uint8_t pass, pad; } poly_t;
enum { MAXVERTS = 65536, MAXPOLYS = 20000 };
extern vertex_t verts[MAXVERTS];
extern poly_t polys[MAXPOLYS];
extern int nverts, npolys;
extern struct camera { float x, y, z, yaw, pitch, tanx, tany, m[16]; int extralight, fixedmap; float tint[4]; } cam;
extern int screenw, screenh;
void SceneBegin(void);
void DrawWorld(void);
void DrawWeapon(void);
/* 2D: positions in screen pixels; scale = pixels per picture pixel */
void Draw2D(int pic, float x, float y, float scale, int flags, int alpha);
void DrawStretch(int pic, float x, float y, float w, float h, int alpha);
void DrawFill(int color, float x, float y, float w, float h, int alpha);
void DrawLine2D(int color, float x0, float y0, float x1, float y1, float width);

void GpuInit(void);
void GpuLoadAtlas(void);
void GpuFrame(void);
void SoftInit(void);
void SoftFrame(void);
void SoftSize(int *w, int *h);

/* ---- sound, menu, controls */
const uint8_t *ViewSounds(void); /* the newest view's cq_sound records */
void SoundInit(void);
void SoundUpdate(void);        /* plays what the newest view reports */
void SoundRender(void);        /* listener and music */
void SoundUi(int up);
extern struct prefs { uint32_t magic; int16_t look, invert, assist, rumble, crosshair, spare[3]; } prefs;
extern int menuopen, mapopen;
void PrefsLoad(void);
void MenuInput(uint32_t buttons, uint32_t hit, int lx, int ly, cq_cmd *c); /* title and pause menus */
void DrawHud(void);
extern uint8_t *mapped;        /* lines this player has seen */
#endif
