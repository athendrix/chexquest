/* Does skipping what walls hide ever lose something that should be seen? Draws views twice on the CPU, once as the game
 * does and once with every piece of the level, and counts pixels where the game's picture lacks the nearer surface.
 * usage: draw ROMDIR GAME LEVEL VIEWS */
#include <stdio.h>
#include "../engine/client/cl_scene.c"
#include "../engine/client/cl_soft.c"
struct state now, before;
float tickfrac = 1;
static const char *root;
static FILE *Open(const char *p) { char b[512]; snprintf(b, sizeof b, "%s/%s", root, p); return fopen(b, "rb"); }
int64_t t_size(const char *p) { FILE *f = Open(p); if (!f) return -1; fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return n; }
int64_t t_read_at(const char *p, uint64_t at, void *d, size_t n) { FILE *f = Open(p); if (!f) return -1; fseek(f, (long)at, SEEK_SET); size_t r = fread(d, 1, n, f); fclose(f); return (int64_t)r; }
static uint32_t rng = 2463534242u;
static uint32_t Rand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static float Rnd(float a, float b) { return a + (b - a) * (float)(Rand() >> 8) / 16777216.f; }
static const gsub_t *SubAt(float x, float y) {
  uint32_t n = geo.nnodes ? (uint32_t)geo.nnodes - 1 : 0x80000000u;
  while (!(n & 0x80000000u)) n = geo.nodes[n].child[NodeSide(&geo.nodes[n], x, y)];
  return &geo.subs[n & 0x7fffffff];
}
static int Inside(const gsub_t *s, float x, float y) { /* well inside this floor piece? */
  int l = 0, r = 0;
  for (int i = 0; i < s->npoints; i++) {
    const gpoint_t *a = &geo.points[s->firstpoint + i], *b = &geo.points[s->firstpoint + (i + 1) % s->npoints];
    float dx = b->x - a->x, dy = b->y - a->y, n = sqrtf(dx * dx + dy * dy);
    if (n < .01f) continue;
    float c = ((x - a->x) * dy - (y - a->y) * dx) / n;
    if (c > .5f) l++; else if (c < -.5f) r++; else return 0;
  }
  return !l != !r;
}
static int Fits(float x, float y, float floor) { /* could a player stand here? Their middle stays 16 from any wall */
  for (int i = 0; i < geo.nsegs; i++) {
    const gseg_t *g = &geo.segs[i];
    if (g->back != 0xffff && !(geo.lines[g->line].flags & 1)) {
      heights_t a = Heights(geo.sides[g->side].sector), b = Heights(geo.sides[g->back].sector);
      float f = FLOORAT(a, x, y) > FLOORAT(b, x, y) ? FLOORAT(a, x, y) : FLOORAT(b, x, y), c = CEILAT(a, x, y) < CEILAT(b, x, y) ? CEILAT(a, x, y) : CEILAT(b, x, y);
      if (c - (f > floor ? f : floor) >= 56 && f <= floor + 24) continue;
    }
    float dx = g->x2 - g->x1, dy = g->y2 - g->y1, k = ((x - g->x1) * dx + (y - g->y1) * dy) / (dx * dx + dy * dy + 1e-6f);
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    if (hypotf(x - g->x1 - k * dx, y - g->y1 - k * dy) < 16) return 0;
  }
  return 1;
}
static int Room(float x, float y) { /* inside the level, not in the nothing between its rooms: the nearest wall faces us */
  float best = 1e9f; int faces = 0;
  for (int i = 0; i < geo.nsegs; i++) {
    const gseg_t *g = &geo.segs[i]; float bx = g->x2 - g->x1, by = g->y2 - g->y1, den = .8f * by - .6f * bx;
    if (fabsf(den) < 1e-3f) continue;
    float t = ((g->x1 - x) * by - (g->y1 - y) * bx) / den, u = ((g->x1 - x) * .6f - (g->y1 - y) * .8f) / den; /* along (.8, .6) */
    if (t <= 0 || u < 0 || u > 1 || t > best + .01f) continue;
    int f = (x - g->x1) * by - (y - g->y1) * bx > 0;
    if (t < best - .01f) { best = t; faces = f; } else faces |= f;
  }
  return faces;
}
static float zgame[MAXW * MAXH]; static uint32_t cgame[MAXW * MAXH];
int main(int argc, char **argv) {
  if (argc < 5) return 2;
  root = argv[1];
  int game = atoi(argv[2]) - 1, level = atoi(argv[3]), views = atoi(argv[4]), bad[2] = {0}, done[2] = {0}, worst = 0, mostv = 0, mostp = 0;
  LoadGame(game); while (LoadMore() == LOAD_WAIT) {}
  if (!pics || !LoadLevelGeo(game, level)) { puts("cannot load"); return 1; }
  now.sector = before.sector = geo.sectors; now.side = before.side = geo.sides;
  now.v.level = before.v.level = (uint8_t)level;
  screenw = 160; screenh = 120;
  for (int t = 0; done[0] + done[1] < views && t < views * 400; t++) {
    int line = t & 1; float x, y;
    if (line) { /* almost exactly in line with a wall */
      const gseg_t *s = &geo.segs[Rand() % (uint32_t)geo.nsegs];
      if (s->back != 0xffff) continue;
      float dx = s->x2 - s->x1, dy = s->y2 - s->y1, n = sqrtf(dx * dx + dy * dy), k = Rnd(-600, 600), o = Rnd(0, .004f);
      if (n < 1 || (k > -1 && k < n + 1)) continue;
      x = s->x1 + (dx * k + dy * o) / n; y = s->y1 + (dy * k - dx * o) / n;
    } else {
      const gsub_t *s = &geo.subs[Rand() % (uint32_t)geo.nsubs];
      if (s->npoints < 3) continue;
      const gpoint_t *a = &geo.points[s->firstpoint], *b = a + Rand() % (uint32_t)s->npoints, *c = a + Rand() % (uint32_t)s->npoints;
      float p = Rnd(0, 1), q = Rnd(0, 1 - p); x = a->x + (b->x - a->x) * p + (c->x - a->x) * q; y = a->y + (b->y - a->y) * p + (c->y - a->y) * q;
    }
    const gsub_t *at = SubAt(x, y);
    if (!Inside(at, x, y) || !Room(x, y)) continue;
    heights_t h = Heights(at->sector);
    float f = FLOORAT(h, x, y), c = CEILAT(h, x, y);
    if (c - f < 56 || !Fits(x, y, f)) continue;
    memset(&cam, 0, sizeof cam);
    cam.x = x; cam.y = y; cam.z = f + 41 < c - 4 ? f + 41 : c - 4; cam.yaw = Rnd(0, 2 * PI); cam.pitch = t % 3 ? 0 : Rnd(-.7f, .7f);
    cam.tany = .75f; cam.tanx = 1;
    SceneBegin(); DrawWorld(); SoftFrame(); memcpy(zgame, zb, sizeof zgame); memcpy(cgame, fb, sizeof cgame);
    if (nverts > mostv) mostv = nverts;
    if (npolys > mostp) mostp = npolys;
    SceneBegin(); DrawWorld(); npolys = nverts = 0;
    for (int i = 0; i < geo.nsubs; i++) { nhidden = 0; limit = PI; DrawSubsector(&geo.subs[i]); }
    if (npolys >= MAXPOLYS || nverts > MAXVERTS - 1000) { puts("too big to compare"); return 0; }
    SoftFrame();
    int n = 0;
    for (int i = 0; i < screenw * screenh; i++) n += zb[i] > 0 && zgame[i] < zb[i] * .97f && 1 / zb[i] < 4000;
    done[line]++;
    if (n > 12 && getenv("PPM") && bad[0] + bad[1] < 6) {
      char b[256]; snprintf(b, sizeof b, "%s%d.ppm", getenv("PPM"), bad[0] + bad[1]); FILE *o = fopen(b, "wb");
      if (o) { fprintf(o, "P6 %d %d 255\n", screenw * 2, screenh); for (int y = 0; y < screenh; y++) for (int k = 0; k < 2; k++) for (int x = 0; x < screenw; x++) fwrite(&(k ? fb : cgame)[y * screenw + x], 1, 3, o); fclose(o); }
    }
    if (n > 12 && getenv("WHY") && bad[line] < 4) { /* which piece was lost, was it reached, and what stands in the way */
      int px = -1; for (int i = 0; i < screenw * screenh && px < 0; i++) if (zb[i] > 0 && zgame[i] < zb[i] * .97f) px = i;
      float sx = ((float)(px % screenw) + .5f) / 80 - 1, sy = 1 - ((float)(px / screenw) + .5f) / 60, dist = 1 / zb[px], ang = cam.yaw - atanf(sx * cam.tanx);
      printf("   first at screen %.2f %.2f, depth %.1f, game had %.1f; ", sx, sy, dist, zgame[px] > 0 ? 1 / zgame[px] : -1);
      float r = dist * sqrtf(1 + sx * sx), wx = cam.x + r * cosf(ang), wy = cam.y + r * sinf(ang); const gsub_t *q = SubAt(wx, wy);
      SceneBegin(); DrawWorld(); int sec = q->sector; heights_t e = Heights(sec);
      printf("near %.1f %.1f sector %d (floor %.0f ceiling %.0f) reached %d, camera sector %d\n", wx, wy, sec, e.f, e.c, seen[sec], at->sector);
      for (int i = 0; i < geo.nsegs; i++) { const gseg_t *g = &geo.segs[i]; /* walls across the line of sight */
        float ax = wx - cam.x, ay = wy - cam.y, bx = g->x2 - g->x1, by = g->y2 - g->y1, den = ax * by - ay * bx; if (fabsf(den) < 1e-3f) continue;
        float tt = ((g->x1 - cam.x) * by - (g->y1 - cam.y) * bx) / den, uu = ((g->x1 - cam.x) * ay - (g->y1 - cam.y) * ax) / den;
        if (tt > 0 && tt < .999f && uu >= 0 && uu <= 1 && bx * ay - by * ax < 0) { int b = g->back == 0xffff ? -1 : geo.sides[g->back].sector; heights_t k = Heights(geo.sides[g->side].sector); printf("      crosses line %d at %.3f: %s mid %d, sector %d (%.0f %.0f)", g->line, tt, b < 0 ? "one-sided" : "two-sided", geo.sides[g->side].mid, geo.sides[g->side].sector, k.f, k.c); if (b >= 0) { heights_t z = Heights(b); printf(" -> %d (%.0f %.0f)", b, z.f, z.c); } puts(""); } }
    }
    if (n > 12) { /* a stray pixel along an edge is only rounding */
      if (bad[line]++ < 2) printf("  %d pixels lost at %.4f %.4f %.1f yaw %.4f pitch %.3f %s\n", n, x, y, cam.z, cam.yaw, cam.pitch, line ? "(in line with a wall)" : "");
      if (n > worst) worst = n;
    }
  }
  printf("draw game %d level %d: %s, %d of %d ordinary views and %d of %d in-line views lost something, worst %d of %d pixels; most %d corners, %d pieces\n", game + 1, level, bad[0] + bad[1] <= views / 50 ? "ok" : "BAD", bad[0], done[0], bad[1], done[1], worst, screenw * screenh, mostv, mostp);
  return bad[0] + bad[1] > views / 50;
}
