/* Builds the frame as convex polygons: a front-to-back walk of the BSP tree that
 * skips whatever nearer walls already hide. The GPU and CPU backends draw the same list. */
#include <stdlib.h>
#include "cl.h"

vertex_t verts[MAXVERTS];
poly_t polys[MAXPOLYS];
int nverts, npolys, screenw = 640, screenh = 480;
struct camera cam;
static uint8_t *seen;       /* sectors walked this frame */
static int seensize, anysky;
static float leveltics;
uint8_t *mapped;

static vertex_t *Poly(int pass, int n, int pic, int light, int flags, int alpha) {
  static vertex_t spare[1024];
  if (npolys >= MAXPOLYS || nverts + n > MAXVERTS || n > 1000) return spare;
  polys[npolys++] = (poly_t){(uint32_t)nverts, (uint16_t)n, (uint8_t)pass, 0};
  vertex_t *v = &verts[nverts];
  const pic_t *p = &pics[pic];
  nverts += n;
  for (int i = 0; i < n; i++) {
    v[i].rx = p->x; v[i].ry = p->y; v[i].rw = p->w; v[i].rh = p->h; v[i].page = (uint8_t)p->page;
    v[i].light = (uint8_t)(light < 0 ? 0 : light > 255 ? 255 : light); v[i].flags = (uint8_t)flags; v[i].alpha = (uint8_t)alpha;
  }
  return v;
}
static inline void Put(vertex_t *v, float x, float y, float z, float tu, float tv) { v->x = x; v->y = y; v->z = z; v->u = tu; v->v = tv; }

/* ---- what nearer walls hide, as ranges of angle relative to the view */
static struct { float lo, hi; } hidden[256];
static int nhidden;
static float limit;
static void HideRange(float lo, float hi) {
  if (lo < -limit) lo = -limit;
  if (hi > limit) hi = limit;
  if (lo >= hi) return;
  int i = 0, j;
  while (i < nhidden && hidden[i].hi < lo) i++;
  for (j = i; j < nhidden && hidden[j].lo <= hi; j++) {
    if (hidden[j].lo < lo) lo = hidden[j].lo;
    if (hidden[j].hi > hi) hi = hidden[j].hi;
  }
  if (i == j) {
    if (nhidden == 256) return;
    memmove(&hidden[i + 1], &hidden[i], (size_t)(nhidden - i) * sizeof *hidden);
    nhidden++;
  } else if (j > i + 1) {
    memmove(&hidden[i + 1], &hidden[j], (size_t)(nhidden - j) * sizeof *hidden);
    nhidden -= j - i - 1;
  }
  hidden[i].lo = lo; hidden[i].hi = hi;
}
static int RangeVisible(float lo, float hi) {
  if (lo < -limit) lo = -limit;
  if (hi > limit) hi = limit;
  if (lo >= hi) return 0;
  for (int i = 0; i < nhidden; i++) if (hidden[i].lo <= lo && hidden[i].hi >= hi) return 0;
  return 1;
}
static float Rel(float x, float y) { /* angle from the view direction, left = positive */
  float a = atan2f(y - cam.y, x - cam.x) - cam.yaw;
  while (a > PI) a -= 2 * PI;
  while (a < -PI) a += 2 * PI;
  return a;
}
/* How wide something looks from its left edge at `hi` to its right edge at `lo`. It is never more than half a turn, so
 * just below zero is an edge-on wall and a rounding error. Taking that for a full turn blacked out all behind it. */
static float Width(float hi, float lo) { float d = hi - lo; return d >= 0 ? d : d < -PI ? d + 2 * PI : 0; }
static int Visible(float lo, float hi) { return RangeVisible(lo, hi) || RangeVisible(lo + 2 * PI, hi + 2 * PI); }
static int BoxVisible(const int16_t *b) { /* top, bottom, left, right */
  float t = b[0], bo = b[1], l = b[2], r = b[3];
  if (cam.x > l - 1 && cam.x < r + 1 && cam.y > bo - 1 && cam.y < t + 1) return 1;
  float x1, y1, x2, y2; /* silhouette corners, left then right as seen from outside */
  int ex = cam.x <= l ? 0 : cam.x >= r ? 2 : 1, ey = cam.y <= bo ? 0 : cam.y >= t ? 2 : 1;
  static const uint8_t c[3][3][4] = { /* [ex][ey]: x1,y1,x2,y2; 0 = l/bottom, 1 = r/top */
    {{0, 1, 1, 0}, {0, 1, 0, 0}, {1, 1, 0, 0}}, {{0, 0, 1, 0}, {0, 0, 0, 0}, {1, 1, 0, 1}}, {{0, 0, 1, 1}, {1, 0, 1, 1}, {1, 0, 0, 1}}};
  const uint8_t *k = c[ex][ey];
  x1 = k[0] ? r : l; y1 = k[1] ? t : bo; x2 = k[2] ? r : l; y2 = k[3] ? t : bo;
  float hi = Rel(x1, y1), d = Width(hi, Rel(x2, y2));
  return Visible(hi - d, hi);
}

/* ---- walls */
static float Mix(int32_t a, int32_t b) { return ((float)a + (float)(b - a) * tickfrac) * (1 / 65536.f); }
typedef struct { float f, c, fa, fb, ca, cb, fk, ck; const gsector_t *s; } heights_t; /* f and c alone line up pictures */
static heights_t Heights(int i) {
  const gsector_t *a = &before.sector[i], *b = &now.sector[i];
  return (heights_t){Mix(a->floor, b->floor), Mix(a->ceiling, b->ceiling), b->fa, b->fb, b->ca, b->cb, b->fk, b->ck, b};
}
#define FLOORAT(h, x, y) ((h).f + (h).fk + (h).fa * (x) + (h).fb * (y))
#define CEILAT(h, x, y) ((h).c + (h).ck + (h).ca * (x) + (h).cb * (y))

/* ---- slabs: bridges, ledges and tabletops. A slab also shades what is below it. */
#define SLABS(i, sector) for (int i = geo.firststack[sector]; i < geo.firststack[(sector) + 1]; i++)
static int LightAt(int sector, float x, float y, float z) {
  int light = now.sector[sector].light;
  float best = 1e9f;
  SLABS(i, sector) {
    const gstack_t *k = &geo.stacks[i];
    if (k->flags & 1 || !k->alpha) continue; /* casts no shade */
    heights_t h = Heights(k->control);
    float top = CEILAT(h, x, y);
    if (top > z + .5f && top < best) { best = top; light = h.s->light; }
  }
  return light;
}

static void Wall(int pass, const gseg_t *s, int pic, float b1, float t1, float b2, float t2, float textop, float u, float len, int light, int alpha) {
  if (t1 <= b1 && t2 <= b2) return;
  vertex_t *v = Poly(pass, 4, pic, light, 0, alpha);
  Put(&v[0], s->x1, s->y1, t1, u, textop - t1);
  Put(&v[1], s->x2, s->y2, t2, u + len, textop - t2);
  Put(&v[2], s->x2, s->y2, b2, u + len, textop - b2);
  Put(&v[3], s->x1, s->y1, b1, u, textop - b1);
}
static int fixedlight; /* the wall being drawn has a light of its own; -1 = it hasn't */
/* an opaque wall of `sector`, cut where a slab changes the light */
static void LitWall(const gseg_t *s, int sector, int pic, float b1, float t1, float b2, float t2, float textop, float u, float len, int contrast) {
  float mx = (s->x1 + s->x2) / 2, my = (s->y1 + s->y2) / 2;
  if (fixedlight >= 0) { Wall(PASS_OPAQUE, s, pic, b1, t1, b2, t2, textop, u, len, fixedlight, 255); return; }
  for (int guard = 0; guard < 8; guard++) {
    float cut1 = b1, cut2 = b2, mid = (t1 + t2) / 2, next = -1e9f;
    SLABS(i, sector) {
      const gstack_t *k = &geo.stacks[i];
      if (k->flags & 1 || !k->alpha) continue;
      heights_t h = Heights(k->control);
      float top = CEILAT(h, mx, my);
      if (top < mid - .6f && top > next) { next = top; cut1 = CEILAT(h, s->x1, s->y1); cut2 = CEILAT(h, s->x2, s->y2); }
    }
    if (cut1 < b1) cut1 = b1;
    if (cut2 < b2) cut2 = b2;
    if (cut1 > t1) cut1 = t1;
    if (cut2 > t2) cut2 = t2;
    Wall(PASS_OPAQUE, s, pic, cut1, t1, cut2, t2, textop, u, len, LightAt(sector, mx, my, (mid + (cut1 + cut2) / 2) / 2) + contrast, 255);
    t1 = cut1; t2 = cut2;
    if (t1 <= b1 && t2 <= b2) return;
  }
}
/* the edges of the neighbour's slabs, as seen from sector `here` */
static void SlabEdges(const gseg_t *s, int here, int there, float f1, float c1, float f2, float c2, float u, float len, int contrast) {
  SLABS(i, there) {
    const gstack_t *k = &geo.stacks[i];
    int shared = 0;
    SLABS(j, here) shared |= geo.stacks[j].control == k->control;
    if (shared || !k->pic || !k->alpha) continue;
    heights_t h = Heights(k->control);
    float b1 = FLOORAT(h, s->x1, s->y1), b2 = FLOORAT(h, s->x2, s->y2), t1 = CEILAT(h, s->x1, s->y1), t2 = CEILAT(h, s->x2, s->y2);
    if (b1 < f1) b1 = f1;
    if (b2 < f2) b2 = f2;
    if (t1 > c1) t1 = c1;
    if (t2 > c2) t2 = c2;
    Wall(k->alpha < 255 ? PASS_BLEND : PASS_OPAQUE, s, AnimatedPic(k->pic, (int)now.v.leveltime), b1, t1, b2, t2, h.c, u, len,
         LightAt(here, (s->x1 + s->x2) / 2, (s->y1 + s->y2) / 2, (b1 + b2 + t1 + t2) / 4) + contrast, k->alpha);
  }
}
enum { DONTPEGTOP = 8, DONTPEGBOTTOM = 16 };

static void DrawSeg(const gseg_t *s, const heights_t *f) {
  /* front side only: the viewer is to its right */
  float dx = s->x2 - s->x1, dy = s->y2 - s->y1;
  if ((cam.x - s->x1) * dy - (cam.y - s->y1) * dx <= 0) return;
  float hi = Rel(s->x1, s->y1), d = Width(hi, Rel(s->x2, s->y2));
  if (!Visible(hi - d, hi)) return;

  if (mapped) mapped[s->line] = 1;
  const gside_t *side = &now.side[s->side];
  const gline_t *line = &geo.lines[s->line];
  float len = sqrtf(dx * dx + dy * dy), u = s->offset + side->xoff, yoff = side->yoff;
  int light = f->s->light, here = (int)(f->s - now.sector), contrast = dy == 0 ? -16 : dx == 0 ? 16 : 0;
  light += contrast;
  static const gsidex_t plain;
  const gsidex_t *x = geo.nsidex ? &geo.sidex[s->side] : &plain;
  if (x->su || x->sv) { u += fmodf(x->su * leveltics, 4096); yoff += fmodf(x->sv * leveltics, 4096); }
  if (!x->fixed) { light += x->light; contrast += x->light; }
  fixedlight = x->fixed ? x->light : -1;
  if (x->fixed) light = x->light; /* Doom's fake contrast */
  if (line->special == 48) u += leveltics;
  float f1 = FLOORAT(*f, s->x1, s->y1), f2 = FLOORAT(*f, s->x2, s->y2), c1 = CEILAT(*f, s->x1, s->y1), c2 = CEILAT(*f, s->x2, s->y2);
  int tics = (int)now.v.leveltime, solid = 0;

  if (s->back == 0xffff) {
    if (side->mid) {
      int pic = AnimatedPic(side->mid, tics);
      LitWall(s, here, pic, f1, c1, f2, c2, (line->flags & DONTPEGBOTTOM ? f->f + pics[pic].h : f->c) + yoff + x->dy[1], u + x->dx[1], len, contrast);
    }
    solid = 1;
  } else {
    heights_t b = Heights(now.side[s->back].sector);
    float bf1 = FLOORAT(b, s->x1, s->y1), bf2 = FLOORAT(b, s->x2, s->y2), bc1 = CEILAT(b, s->x1, s->y1), bc2 = CEILAT(b, s->x2, s->y2);
    int skies = f->s->ceilingpic == skyflat && b.s->ceilingpic == skyflat;
    if (bc1 < c1 || bc2 < c2) {
      if (skies) { Wall(PASS_SKYDEPTH, s, 0, bc1, c1, bc2, c2, 0, 0, 0, 255, 255); anysky = 1; }
      else if (side->top || b.s->ceilingpic != skyflat) { /* no picture named: the ceiling's own fills the gap, as it did in Doom */
        int pic = AnimatedPic(side->top ? side->top : b.s->ceilingpic, tics);
        float lo1 = bc1 > f1 ? bc1 : f1, lo2 = bc2 > f2 ? bc2 : f2;
        LitWall(s, here, pic, lo1, c1, lo2, c2, (line->flags & DONTPEGTOP ? f->c : b.c + pics[pic].h) + yoff + x->dy[0], u + x->dx[0], len, contrast);
      }
    }
    if ((bf1 > f1 || bf2 > f2) && (side->bottom || b.s->floorpic != skyflat)) {
      int pic = AnimatedPic(side->bottom ? side->bottom : b.s->floorpic, tics);
      float hi1 = bf1 < c1 ? bf1 : c1, hi2 = bf2 < c2 ? bf2 : c2;
      LitWall(s, here, pic, f1, hi1, f2, hi2, (line->flags & DONTPEGBOTTOM ? f->c : b.f) + yoff + x->dy[2], u + x->dx[2], len, contrast);
    }
    SlabEdges(s, here, now.side[s->back].sector, f1, c1, f2, c2, u, len, contrast);
    if (side->mid) { /* a see-through middle hangs once, it never repeats up the wall */
      int pic = AnimatedPic(side->mid, tics);
      float h = pics[pic].h, top = (line->flags & DONTPEGBOTTOM ? (f->f > b.f ? f->f : b.f) + h : (f->c < b.c ? f->c : b.c)) + yoff + x->dy[1];
      float lo1 = f1 > bf1 ? f1 : bf1, lo2 = f2 > bf2 ? f2 : bf2, hi1 = c1 < bc1 ? c1 : bc1, hi2 = c2 < bc2 ? c2 : bc2;
      if (lo1 < top - h) lo1 = top - h;
      if (lo2 < top - h) lo2 = top - h;
      if (hi1 > top) hi1 = top;
      if (hi2 > top) hi2 = top;
      Wall(PASS_MASKED, s, pic, lo1, hi1, lo2, hi2, top, u + x->dx[1], len, light, 255);
    }
    solid = (bc1 <= f1 && bc2 <= f2) || (bf1 >= c1 && bf2 >= c2) || (bc1 <= bf1 && bc2 <= bf2 && !skies);
  }
  if (solid) { HideRange(hi - d, hi); HideRange(hi - d + 2 * PI, hi + 2 * PI); }
}

static void Flat(const gsub_t *s, const heights_t *q, int plane, int light, int alpha) { /* plane: 0 floor, 1 ceiling */
  int pic = plane ? q->s->ceilingpic : q->s->floorpic, sky = pic == skyflat;
  float h = plane ? q->c + q->ck : q->f + q->fk, a = plane ? q->ca : q->fa, b = plane ? q->cb : q->fb, c = 1, sn = 0, pu = 0, pv = 0;
  if (geo.nsecx) {
    const gsecx_t *x = &geo.secx[q->s - now.sector];
    if (x->turn[plane]) { c = cosf(x->turn[plane]); sn = sinf(x->turn[plane]); }
    pu = x->pan[plane][0] + fmodf(x->scroll[plane][0] * leveltics, 4096); pv = x->pan[plane][1] + fmodf(x->scroll[plane][1] * leveltics, 4096);
    light += x->light[plane];
  }
  if (sky) anysky = 1;
  vertex_t *v = Poly(sky ? PASS_SKYDEPTH : alpha < 255 ? PASS_BLEND : PASS_OPAQUE, s->npoints, sky ? 0 : AnimatedPic(pic, (int)now.v.leveltime), light, 0, alpha);
  for (int i = 0; i < s->npoints; i++) {
    const gpoint_t *p = &geo.points[s->firstpoint + i];
    Put(&v[i], p->x, p->y, h + a * p->x + b * p->y, p->x * c - p->y * sn + pu, -p->x * sn - p->y * c + pv);
  }
}
static void DrawSubsector(const gsub_t *s) {
  heights_t h = Heights(s->sector);
  seen[s->sector] = 1;
  if (s->npoints > 2) {
    if (cam.z > FLOORAT(h, cam.x, cam.y)) {
      const gpoint_t *p = &geo.points[s->firstpoint];
      int light = geo.firststack[s->sector] < geo.firststack[s->sector + 1] ? LightAt(s->sector, p->x, p->y, FLOORAT(h, p->x, p->y)) : h.s->light;
      Flat(s, &h, 0, light, 255);
    }
    if (cam.z < CEILAT(h, cam.x, cam.y)) Flat(s, &h, 1, h.s->light, 255);
    SLABS(i, s->sector) {
      const gstack_t *k = &geo.stacks[i];
      if (!k->alpha) continue;
      heights_t c = Heights(k->control);
      const gpoint_t *p = &geo.points[s->firstpoint];
      if (cam.z > CEILAT(c, cam.x, cam.y) && c.s->ceilingpic != skyflat)
        Flat(s, &c, 1, LightAt(s->sector, p->x, p->y, CEILAT(c, p->x, p->y)), k->alpha);
      if (cam.z < FLOORAT(c, cam.x, cam.y) && c.s->floorpic != skyflat)
        Flat(s, &c, 0, LightAt(s->sector, p->x, p->y, FLOORAT(c, p->x, p->y)), k->alpha);
    }
  }
  for (int i = 0; i < s->nsegs; i++) {
    const gseg_t *g = &geo.segs[s->firstseg + i];
    int own = now.side[g->side].sector; /* a few pieces have a wall of the room next door */
    if (own == s->sector) DrawSeg(g, &h);
    else { heights_t o = Heights(own); DrawSeg(g, &o); }
  }
}
static int NodeSide(const gnode_t *n, float x, float y) { return (x - n->x) * n->dy - (y - n->y) * n->dx < 0; }
static void DrawNode(uint32_t n) {
  while (!(n & 0x80000000u)) {
    if (nhidden == 1 && hidden[0].lo <= -limit && hidden[0].hi >= limit) return; /* nothing left to see */
    const gnode_t *q = &geo.nodes[n];
    int side = NodeSide(q, cam.x, cam.y);
    DrawNode(q->child[side]);
    if (!BoxVisible(q->box[side ^ 1])) return;
    n = q->child[side ^ 1];
  }
  DrawSubsector(&geo.subs[n & 0x7fffffff]);
}
static int SectorAt(float x, float y) {
  uint32_t n = geo.nnodes ? (uint32_t)geo.nnodes - 1 : 0x80000000u;
  while (!(n & 0x80000000u)) n = geo.nodes[n].child[NodeSide(&geo.nodes[n], x, y)];
  return geo.subs[n & 0x7fffffff].sector;
}

/* ---- things: upright pictures that turn to face the camera */
static float Nearest(uint16_t a, uint16_t b) { return (float)a + (float)(int16_t)(uint16_t)(b - a) * tickfrac; }
static void DrawThings(void) {
  float rx = sinf(cam.yaw), ry = -cosf(cam.yaw), fx = cosf(cam.yaw), fy = sinf(cam.yaw);
  for (int i = 0, k = 0; i < now.nmobjs; i++) {
    const cq_mobj *m = &now.mobj[i], *o = m;
    /* both lists are in spawn order: match them by walking forward */
    for (int j = k; j < before.nmobjs && j < k + 64; j++)
      if (before.mobj[j].id == m->id) { o = &before.mobj[j]; k = j + 1; break; }
    if (m->id == now.v.self_mobj) continue;
    if (llabs((int64_t)m->x - o->x) > 64 << 16 || llabs((int64_t)m->y - o->y) > 64 << 16) o = m; /* teleported */
    float x = Mix(o->x, m->x), y = Mix(o->y, m->y), z = Mix(o->z, m->z), dx = x - cam.x, dy = y - cam.y;
    float depth = dx * fx + dy * fy;
    if (depth < -64) continue;
    int sector = SectorAt(x, y);
    if (!seen[sector]) continue;
    const int16_t *f = SpriteFrame(m->sprite, m->frame & 0x7f);
    if (!f) continue;
    float a = atan2f(dy, dx) * (32768 / PI) - Nearest(o->angle, m->angle) + 36864;
    int rot = f[((int)floorf(a / 8192) % 8 + 8) & 7], flip = rot < 0;
    if (!rot) continue;
    int pic = (flip ? -rot : rot) - 1;
    if (pic >= numpics) continue;
    const pic_t *p = &pics[pic];
    float left = -p->left, right = left + p->w, top = z + p->top, bottom = top - p->h;
    float floor = FLOORAT(Heights(sector), x, y);
    if (bottom < floor && z < floor + 1 && floor - bottom < 16) { top += floor - bottom; bottom = floor; } /* feet drawn below the floor */
    int flags = (m->flags >> CQM_COLOR_SHIFT) & VF_TRANSLATE, pass = PASS_MASKED, alpha = 255;
    if (m->frame & 0x80) flags |= VF_BRIGHT;
    if (m->flags & CQM_SHADOW) { pass = PASS_BLEND; alpha = 90; }
    vertex_t *v = Poly(pass, 4, pic, LightAt(sector, x, y, z), flags, alpha);
    float u0 = flip ? p->w - .001f : 0, u1 = flip ? -.001f : p->w;
    Put(&v[0], x + rx * left, y + ry * left, top, u0, 0);
    Put(&v[1], x + rx * right, y + ry * right, top, u1, 0);
    Put(&v[2], x + rx * right, y + ry * right, bottom, u1, p->h);
    Put(&v[3], x + rx * left, y + ry * left, bottom, u0, p->h);
  }
}

static void DrawSlidingDoors(void) {
  for (int i = 0; i < geo.nleaves; i++) {
    const gleaf_t *q = &geo.leaves[i];
    float at = (float)before.v.slide[q->leaf] + (float)(now.v.slide[q->leaf] - before.v.slide[q->leaf]) * tickfrac;
    gseg_t s = {.x1 = q->x1 + q->dx * at, .y1 = q->y1 + q->dy * at, .x2 = q->x2 + q->dx * at, .y2 = q->y2 + q->dy * at};
    float dx = s.x2 - s.x1, dy = s.y2 - s.y1;
    if ((cam.x - s.x1) * dy - (cam.y - s.y1) * dx <= 0) continue;
    int sector = SectorAt((q->x1 + q->x2) / 2, (q->y1 + q->y2) / 2); /* where it stands when shut */
    if (!seen[sector]) continue;
    heights_t h = Heights(sector);
    float f = FLOORAT(h, q->x1, q->y1), c = CEILAT(h, q->x1, q->y1);
    Wall(PASS_OPAQUE, &s, AnimatedPic(q->pic, (int)now.v.leveltime), f, c, f, c, c, 0, sqrtf(dx * dx + dy * dy), h.s->light, 255);
  }
}
static void DrawSky(void) { /* a cylinder: the picture repeats four times round, horizon at row 100 */
  enum { N = 32 };
  static const float slope[] = {4, .625f, -.17f, -4}, row[] = {.5f, .5f, 127.5f, 127.5f};
  int ep = now.v.level >= 1 && now.v.level <= levels.count && !levels.art ? levels.level[now.v.level - 1].episode : 1;
  int pic = AnimatedPic(skies[ep >= 1 && ep <= 3 ? ep - 1 : 0], (int)now.v.leveltime);
  float w = 1024 / (2 * PI);
  for (int i = 0; i < N; i++) {
    float a0 = 2 * PI * (float)i / N, a1 = 2 * PI * (float)(i + 1) / N, r = 1000;
    float x0 = cam.x + r * cosf(a0), y0 = cam.y + r * sinf(a0), x1 = cam.x + r * cosf(a1), y1 = cam.y + r * sinf(a1);
    if (cosf((a0 + a1) / 2 - cam.yaw) < cosf(limit + .2f) && limit < 2.5f) continue;
    for (int k = 0; k < 3; k++) {
      vertex_t *v = Poly(PASS_SKY, 4, pic, 255, VF_BRIGHT, 255);
      Put(&v[0], x0, y0, cam.z + r * slope[k], a0 * w, row[k]);
      Put(&v[1], x1, y1, cam.z + r * slope[k], a1 * w, row[k]);
      Put(&v[2], x1, y1, cam.z + r * slope[k + 1], a1 * w, row[k + 1]);
      Put(&v[3], x0, y0, cam.z + r * slope[k + 1], a0 * w, row[k + 1]);
    }
  }
}

void SceneBegin(void) { nverts = npolys = 0; }

void DrawWorld(void) {
  if (!geo.nsectors) return;
  if (seensize < geo.nsectors) { free(seen); seen = malloc((size_t)geo.nsectors); seensize = seen ? geo.nsectors : 0; }
  if (!seen) return;
  memset(seen, 0, (size_t)geo.nsectors);
  leveltics = (float)now.v.leveltime - 1 + tickfrac;
  /* Doom's pixels were 1.2 times as tall as wide: stretch height, pitch and all */
  float p = atanf(1.2f * tanf(cam.pitch)), cp = cosf(p), sp = sinf(p), cy = cosf(cam.yaw), sy = sinf(cam.yaw);
  float R[3] = {sy, -cy, 0}, U[3] = {-cy * sp, -sy * sp, cp * 1.2f}, F[3] = {cy * cp, sy * cp, sp * 1.2f};
  float n = 4, fa = 32768, za = fa / (fa - n), zb = -n * fa / (fa - n), e[3] = {cam.x, cam.y, cam.z};
  float r = 0, u = 0, f = 0;
  for (int i = 0; i < 3; i++) { r -= R[i] * e[i]; u -= U[i] * e[i]; f -= F[i] * e[i]; }
  for (int i = 0; i < 3; i++) { cam.m[i * 4] = R[i] / cam.tanx; cam.m[i * 4 + 1] = U[i] / cam.tany; cam.m[i * 4 + 2] = F[i] * za; cam.m[i * 4 + 3] = F[i]; }
  cam.m[12] = r / cam.tanx; cam.m[13] = u / cam.tany; cam.m[14] = f * za + zb; cam.m[15] = f;
  float ahead = cp - cam.tany * fabsf(sp); /* how far round the corners of the view reach */
  limit = ahead > .05f ? atan2f(cam.tanx, ahead) + .02f : PI;
  nhidden = 0; anysky = 0;
  DrawNode(geo.nnodes ? (uint32_t)geo.nnodes - 1 : 0x80000000u);
  DrawSlidingDoors();
  DrawThings();
  if (anysky) DrawSky();
}

void DrawWeapon(void) { /* the hand-held zorcher, in Doom's 320x200 picture space */
  int sector = SectorAt(cam.x, cam.y);
  float sc = (float)screenh / 200, cx = (float)screenw / 2, wide = sc / 1.2f;
  if (wide * 320 > (float)screenw * 1.25f) { wide = (float)screenw * 1.25f / 320; }
  for (int i = 0; i < 2; i++) {
    int spr = now.v.psp[i].sprite;
    if (spr == 0xffff) continue;
    const int16_t *f = SpriteFrame(spr, now.v.psp[i].frame & 0x7f);
    if (!f || !f[0]) continue;
    int pic = abs(f[0]) - 1;
    if (pic >= numpics) continue;
    float sx = now.v.psp[i].sx, sy = now.v.psp[i].sy;
    if (before.v.psp[i].sprite != 0xffff && before.v.generation == now.v.generation) {
      sx = before.v.psp[i].sx + (sx - before.v.psp[i].sx) * tickfrac; sy = before.v.psp[i].sy + (sy - before.v.psp[i].sy) * tickfrac;
    }
    const pic_t *p = &pics[pic];
    float x = cx + (sx - 160 - p->left) * wide, y = (sy - p->top) * sc, w = p->w * wide, h = p->h * sc;
    int flags = now.v.psp[i].frame & 0x80 ? VF_BRIGHT : 0, inv = now.v.powers[2] > 128 || (now.v.powers[2] & 8);
    vertex_t *v = Poly(PASS_WEAPON, 4, pic, now.sector[sector].light, flags, inv ? 90 : 255);
    Put(&v[0], x, y, 0, 0, 0); Put(&v[1], x + w, y, 0, p->w, 0); Put(&v[2], x + w, y + h, 0, p->w, p->h); Put(&v[3], x, y + h, 0, 0, p->h);
  }
}

void DrawStretch(int pic, float x, float y, float w, float h, int alpha) {
  if (pic < 0 || pic >= numpics) return;
  const pic_t *p = &pics[pic];
  vertex_t *v = Poly(PASS_2D, 4, pic, 255, VF_BRIGHT, alpha);
  Put(&v[0], x, y, 0, 0, 0); Put(&v[1], x + w, y, 0, p->w, 0); Put(&v[2], x + w, y + h, 0, p->w, p->h); Put(&v[3], x, y + h, 0, 0, p->h);
}
void Draw2D(int pic, float x, float y, float scale, int flags, int alpha) {
  if (pic < 0 || pic >= numpics) return;
  const pic_t *p = &pics[pic];
  int first = nverts;
  DrawStretch(pic, x - p->left * scale, y - p->top * scale, p->w * scale, p->h * scale, alpha);
  for (int i = first; i < nverts; i++) verts[i].flags |= (uint8_t)flags;
}
static int palettepic = -1, paletteof = -1;
static vertex_t *Solid(int color, int n, int alpha) {
  if (paletteof != numpics) { palettepic = PicNamed("PALETTE"); paletteof = numpics; }
  vertex_t *v = Poly(PASS_2D, n, palettepic < 0 ? 0 : palettepic, 255, VF_BRIGHT, alpha);
  for (int i = 0; i < n; i++) { v[i].rx = (int16_t)(v[i].rx + (color & 255)); v[i].rw = v[i].rh = 1; }
  return v;
}
void DrawFill(int color, float x, float y, float w, float h, int alpha) {
  vertex_t *v = Solid(color, 4, alpha);
  Put(&v[0], x, y, 0, 0, 0); Put(&v[1], x + w, y, 0, 0, 0); Put(&v[2], x + w, y + h, 0, 0, 0); Put(&v[3], x, y + h, 0, 0, 0);
}
void DrawLine2D(int color, float x0, float y0, float x1, float y1, float width) {
  float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
  if (l < .01f) return;
  float nx = -dy / l * width / 2, ny = dx / l * width / 2;
  vertex_t *v = Solid(color, 4, 255);
  Put(&v[0], x0 + nx, y0 + ny, 0, 0, 0); Put(&v[1], x1 + nx, y1 + ny, 0, 0, 0); Put(&v[2], x1 - nx, y1 - ny, 0, 0, 0); Put(&v[3], x0 - nx, y0 - ny, 0, 0, 0);
}
