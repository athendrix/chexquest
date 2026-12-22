/* Loads the picture atlas and level geometry. The files are built from the player's
 * own WADs, and sizes are checked before anything is indexed. */
#include <stdio.h>
#include <stdlib.h>
#include "cl.h"

struct geo geo;
int numpics, numpages, texfirstflat, skies[3], skyflat, hole, lastrows;
pic_t *pics;
uint8_t *pagedata, *lut;
static uint8_t *tables;
static int nsprites, nframes, nnames, nanims, gamenow = -1, levelsof = -1;
cq_levels levels;
static const int32_t *spriteindex, *anims;
static const int16_t *frames;
static const int32_t *animorder;
static int16_t *animof; /* picture -> 1 + its animation */
static const struct named { char name[8]; int32_t pic; } *names;

/* The pictures come in a piece per tick, beside the ones in use, so nothing stutters while they load. */
enum { PIECE = 1 << 20 };
static struct { int game; int32_t h[16]; uint8_t *tables, *pages; int64_t head, bytes, got; char path[32]; } next = {.game = -1};
static void DropNext(void) { free(next.tables); free(next.pages); next.tables = next.pages = NULL; next.game = -1; }
static int UseNext(void);
int LoadGame(int game) {
  char path[32];
  int32_t h[16];
  if (game != levelsof) {
    snprintf(path, sizeof path, "assets/cq%d.lev", game + 1);
    int64_t n = vh_asset_size(path);
    levelsof = -1;
    if (n < 8 || n > (int64_t)sizeof levels || vh_asset_read_at(path, 0, &levels, (size_t)n) != n || memcmp(levels.magic, "CQL1", 4) || n != 8 + levels.count * (int64_t)sizeof(cq_level)) { levels.count = 0; return 0; }
    for (int i = 0; i < levels.count; i++) levels.level[i].name[27] = 0;
    levelsof = game;
  }
  if (levels.art) game = levels.art - 1;
  if (game == gamenow) { DropNext(); return LOAD_DONE; }
  if (game == next.game) return LOAD_WAIT;
  DropNext();
  snprintf(path, sizeof path, "assets/cq%d.pics", game + 1);
  int64_t size = vh_asset_size(path);
  if (size < (int64_t)sizeof h || vh_asset_read_at(path, 0, h, sizeof h) != (int)sizeof h || memcmp(h, "CQA2", 4) || h[1] != PAGE) return 0;
  if (h[2] < 1 || h[2] > 32 || h[3] < 1 || h[3] > PAGE || h[4] < 1 || h[4] > 32767 || h[7] < 0 || h[7] > 1024 || h[8] < 0 || h[8] > 1 << 20 || h[9] < 0 || h[9] > 65535 || h[10] < 0 || h[10] > 1024 || h[15] < 0 || h[15] > 1 << 16) return 0;
  int64_t bytes = (int64_t)PAGE * (PAGE * (h[2] - 1) + h[3]), head = size - bytes;
  int64_t need = 64 + 16LL * h[4] + 8LL * h[7] + 2LL * (h[8] + (h[8] & 1)) + 12LL * h[9] + 16LL * h[10] + 4LL * h[15] + LEVELS * 768;
  if (head < need) return 0;
  next.tables = malloc((size_t)head);
  next.pages = calloc((size_t)h[2], PAGE * PAGE);
  if (!next.tables || !next.pages || vh_asset_read_at(path, 0, next.tables, (size_t)head) != head) { DropNext(); return 0; }
  memcpy(next.h, h, sizeof h); memcpy(next.path, path, sizeof path);
  next.head = head; next.bytes = bytes; next.got = 0; next.game = game;
  return LOAD_WAIT;
}
int LoadMore(void) { /* the next piece of what LoadGame asked for */
  if (next.game < 0) return LOAD_DONE;
  int64_t n = next.bytes - next.got < PIECE ? next.bytes - next.got : PIECE;
  if (vh_asset_read_at(next.path, next.head + next.got, next.pages + next.got, (size_t)n) != n) { DropNext(); return 0; }
  next.got += n;
  if (next.got < next.bytes) return LOAD_WAIT;
  return UseNext();
}
static int UseNext(void) {
  const int32_t *h = next.h;
  int game = next.game;
  free(tables); free(pagedata);
  tables = next.tables; pagedata = next.pages;
  next.tables = next.pages = NULL; next.game = -1;
  gamenow = -1;
  numpages = h[2]; lastrows = h[3]; numpics = h[4]; texfirstflat = h[5]; nsprites = h[7]; nframes = h[8]; nnames = h[9]; nanims = h[10];
  skies[0] = h[11]; skies[1] = h[14] & 65535; skies[2] = h[14] >> 16; skyflat = h[12]; hole = h[13] & 255;
  uint8_t *p = tables + 64;
  pics = (pic_t *)p; p += 16 * numpics;
  spriteindex = (const int32_t *)p; p += 8 * nsprites;
  frames = (const int16_t *)p; p += 2 * (nframes + (nframes & 1));
  names = (const struct named *)p; p += 12 * nnames;
  anims = (const int32_t *)p; p += 16 * nanims;
  animorder = (const int32_t *)p; p += 4 * h[15];
  lut = p;
  for (int i = 0; i < numpics; i++) {
    const pic_t *q = &pics[i];
    if (q->page < 0 || q->page >= numpages || q->x < 0 || q->y < 0 || q->w < 1 || q->h < 1 || q->x + q->w > PAGE || q->y + q->h > PAGE) return 0;
  }
  free(animof);
  if (!(animof = calloc((size_t)numpics, 2))) return 0;
  for (int i = 0; i < nanims; i++) {
    const int32_t *a = &anims[4 * i];
    if (a[0] < 0 || a[0] >= numpics || a[1] < 1 || a[2] < 1 || a[2] > h[15] || a[3] < 0 || a[3] > h[15] - a[2]) return 0;
    animof[a[0]] = (int16_t)(i + 1);
  }
  gamenow = game;
  geo.nsectors = 0;
  return LOAD_DONE;
}

int LoadedGame(void) { return gamenow; }
int PicNamed(const char *name) {
  for (int i = 0; i < nnames; i++) if (!strncmp(names[i].name, name, 8) && names[i].pic >= 0 && names[i].pic < numpics) return names[i].pic;
  return -1;
}
int AnimatedPic(int pic, int tics) {
  if (pic < 0 || pic >= numpics) return 0;
  if (animof[pic]) { const int32_t *a = &anims[4 * (animof[pic] - 1)]; pic = animorder[a[3] + tics / a[1] % a[2]]; }
  return pic >= 0 && pic < numpics ? pic : 0;
}
const int16_t *SpriteFrame(int sprite, int frame) {
  if (sprite < 0 || sprite >= nsprites || frame < 0 || frame >= spriteindex[2 * sprite + 1]) return NULL;
  int at = (spriteindex[2 * sprite] + frame) * 8;
  return at >= 0 && at + 8 <= nframes ? &frames[at] : NULL;
}

static uint8_t *geobuf;
int LoadLevelGeo(int game, int level) {
  char path[32];
  snprintf(path, sizeof path, "assets/cq%d_%d.geo", game + 1, level);
  int64_t size = vh_asset_size(path);
  if (size < 52 || size > 64 << 20) return 0;
  free(geobuf);
  geobuf = malloc((size_t)size);
  geo.nsectors = 0;
  if (!geobuf || vh_asset_read_at(path, 0, geobuf, (size_t)size) != size || memcmp(geobuf, "CQG3", 4)) return 0;
  struct geo g;
  memcpy(&g, geobuf + 4, 48);
  int64_t need = 52;
  const int counts[] = {g.nsectors, g.nsides, g.nlines, g.nsegs, g.nsubs, g.nnodes, g.npoints, g.nstacks, g.nsecx, g.nsidex, g.nleaves}, sizes[] = {40, 12, 12, 28, 20, 40, 8, 16, 44, 24, 28};
  void **out[] = {(void **)&g.sectors, (void **)&g.sides, (void **)&g.lines, (void **)&g.segs, (void **)&g.subs, (void **)&g.nodes, (void **)&g.points, (void **)&g.stacks, (void **)&g.secx, (void **)&g.sidex, (void **)&g.leaves};
  for (int i = 0; i < 11; i++) {
    if (counts[i] < 0 || counts[i] > 1 << 20) return 0;
    *out[i] = geobuf + need;
    need += (int64_t)counts[i] * sizes[i];
  }
  if (need > size || g.nsectors < 1 || g.nsubs < 1) return 0;
  for (int i = 0; i < g.nsides; i++) if (g.sides[i].sector >= g.nsectors) return 0;
  for (int i = 0; i < g.nsegs; i++) if (g.segs[i].side >= g.nsides || (g.segs[i].back != 0xffff && g.segs[i].back >= g.nsides) || g.segs[i].line >= g.nlines) return 0;
  for (int i = 0; i < g.nsubs; i++) {
    const gsub_t *s = &g.subs[i];
    if (s->sector < 0 || s->sector >= g.nsectors || s->firstseg < 0 || s->nsegs < 0 || s->firstseg > g.nsegs - s->nsegs || s->firstpoint < 0 || s->npoints < 0 || s->npoints > 1000 || s->firstpoint > g.npoints - s->npoints) return 0;
  }
  for (int i = 0; i < g.nnodes; i++) for (int k = 0; k < 2; k++) { /* children come first, so walks always end */
    uint32_t c = g.nodes[i].child[k];
    if (c & 0x80000000u ? (c & 0x7fffffff) >= (uint32_t)g.nsubs : c >= (uint32_t)i) return 0;
  }
  for (int i = 0; i < g.nstacks; i++) {
    const gstack_t *k = &g.stacks[i];
    if (k->target < (i ? k[-1].target : 0) || k->target >= g.nsectors || k->control < 0 || k->control >= g.nsectors) return 0;
  }
  if ((g.nsecx && g.nsecx != g.nsectors) || (g.nsidex && g.nsidex != g.nsides)) return 0;
  for (int i = 0; i < g.nleaves; i++) if (g.leaves[i].leaf > 1) return 0;
  static int *first;
  free(first);
  if (!(first = malloc(((size_t)g.nsectors + 1) * sizeof *first))) return 0;
  for (int i = 0, k = 0; i <= g.nsectors; i++) { while (k < g.nstacks && g.stacks[k].target < i) k++; first[i] = k; }
  g.firststack = first;
  geo = g;
  return 1;
}
_Static_assert(sizeof(gsector_t) == 40 && sizeof(gside_t) == 12 && sizeof(gline_t) == 12 && sizeof(gseg_t) == 28 && sizeof(gsub_t) == 20 && sizeof(gnode_t) == 40 && sizeof(gstack_t) == 16 && sizeof(gsecx_t) == 44 && sizeof(gsidex_t) == 24 && sizeof(gleaf_t) == 28 && sizeof(pic_t) == 16 && sizeof(vertex_t) == 32, "file layouts");
