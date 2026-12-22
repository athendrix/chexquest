/* CPU backend for screens without a usable GPU: draws the same polygons with a depth
 * buffer, correcting perspective every 16 pixels. The console scales the result up. */
#include <stdlib.h>
#include "cl.h"

enum { MAXW = 640, MAXH = 480 };
static uint32_t fb[MAXW * MAXH];
static float zb[MAXW * MAXH];
static uint32_t shade[LEVELS][256];
static float tintnow[4] = {-1};
static const uint8_t *lutnow;

void SoftInit(void) {
  vh_scratch(fb, sizeof fb);
  vh_scratch(zb, sizeof zb);
}
void SoftSize(int *w, int *h) { /* about 320 lines: a quarter of the work of 640 */
  int ow = *w, oh = *h;
  float s = 1;
  if (oh * s > 300) s = 300.f / (float)oh;
  if (ow * s > 480) s = 480.f / (float)ow;
  *w = (int)((float)ow * s + .5f) & ~1; *h = (int)((float)oh * s + .5f);
  if (*w < 16) *w = 16;
  if (*h < 16) *h = 16;
}

typedef struct { float x, y, w, u, v; } pt; /* screen x and y; w = 1/depth; u, v already times w */

static void Fill(const pt *p, int n, const vertex_t *a, int pass, float fixeddist) {
  float ymin = 1e9f, ymax = -1e9f;
  for (int i = 0; i < n; i++) { if (p[i].y < ymin) ymin = p[i].y; if (p[i].y > ymax) ymax = p[i].y; }
  int y0 = (int)ceilf(ymin - .5f), y1 = (int)ceilf(ymax - .5f);
  if (y0 < 0) y0 = 0;
  if (y1 > screenh) y1 = screenh;
  if (y0 >= y1) return;
  /* 1/depth, u and v are linear over the screen: find their slopes from the widest corner */
  float best = 0, gx[3] = {0}, gy[3] = {0};
  for (int i = 2; i < n; i++) {
    const pt *b = &p[i - 1], *c = &p[i];
    float ax = b->x - p->x, ay = b->y - p->y, bx = c->x - p->x, by = c->y - p->y, d = ax * by - bx * ay;
    if (fabsf(d) <= fabsf(best)) continue;
    best = d;
    const float q0[3] = {p->w, p->u, p->v}, q1[3] = {b->w, b->u, b->v}, q2[3] = {c->w, c->u, c->v};
    for (int k = 0; k < 3; k++) { float e = q1[k] - q0[k], f = q2[k] - q0[k]; gx[k] = (e * by - f * ay) / d; gy[k] = (f * ax - e * bx) / d; }
  }
  if (fabsf(best) < 1e-6f) return;
  const uint8_t *tex = pagedata + (size_t)a->page * PAGE * PAGE + (size_t)a->ry * PAGE + a->rx;
  int rw = a->rw, rh = a->rh, pw = !(rw & (rw - 1)), ph = !(rh & (rh - 1)), masked = pass >= PASS_MASKED, blend = a->alpha < 255;
  int depthtest = pass >= PASS_SKYDEPTH && pass <= PASS_BLEND, writez = depthtest && pass != PASS_BLEND, tr = a->flags & VF_TRANSLATE;
  int ln = (a->light >> 4) + cam.extralight;
  float start = (float)(15 - (ln > 15 ? 15 : ln < 0 ? 0 : ln)) * 4;
  int fixedrow = cam.fixedmap > 0 && cam.fixedmap < LEVELS ? cam.fixedmap : a->flags & VF_BRIGHT ? 0 : -1;
  for (int y = y0; y < y1; y++) {
    float yc = (float)y + .5f, xl = 1e9f, xr = -1e9f;
    for (int i = 0; i < n; i++) {
      const pt *b = &p[i], *c = &p[i + 1 < n ? i + 1 : 0];
      if ((b->y <= yc) == (c->y <= yc)) continue;
      float x = b->x + (yc - b->y) * (c->x - b->x) / (c->y - b->y);
      if (x < xl) xl = x;
      if (x > xr) xr = x;
    }
    int x0 = (int)ceilf(xl - .5f), x1 = (int)ceilf(xr - .5f);
    if (x0 < 0) x0 = 0;
    if (x1 > screenw) x1 = screenw;
    if (x0 >= x1) continue;
    float dx = (float)x0 + .5f - p->x, dy = yc - p->y;
    float w = p->w + gx[0] * dx + gy[0] * dy, u = p->u + gx[1] * dx + gy[1] * dy, v = p->v + gx[2] * dx + gy[2] * dy;
    uint32_t *out = fb + y * screenw;
    float *z = zb + y * screenw;
    if (pass == PASS_SKYDEPTH) { for (int x = x0; x < x1; x++, w += gx[0]) if (w > z[x]) z[x] = w; continue; }
    float d = 1 / (w > 1e-9f ? w : 1e-9f), us = u * d, vs = v * d;
    for (int x = x0; x < x1;) {
      int run = x1 - x < 16 ? x1 - x : 16;
      float w2 = w + gx[0] * (float)run, u2 = u + gx[1] * (float)run, v2 = v + gx[2] * (float)run, d2 = 1 / (w2 > 1e-9f ? w2 : 1e-9f), ue = u2 * d2, ve = v2 * d2;
      int row = fixedrow;
      if (row < 0) { float l = start - 1280 / (fixeddist > 0 ? fixeddist : d < 1 ? 1 : d); row = l < 0 ? 0 : l > 31 ? 31 : (int)l; }
      const uint32_t *colors = shade[row];
      /* 16.16 texture steps, wrapped into the picture first so nothing overflows */
      float fu = us - floorf(us / (float)rw) * (float)rw, fv = vs - floorf(vs / (float)rh) * (float)rh, k = 65536.f / (float)run;
      float su = (ue - us) * k, sv = (ve - vs) * k;
      if (fabsf(su) > 1e9f || fabsf(sv) > 1e9f) su = sv = 0;
      uint32_t U = (uint32_t)(fu * 65536), V = (uint32_t)(fv * 65536), dU = (uint32_t)(int32_t)su, dV = (uint32_t)(int32_t)sv;
      float zz = w;
      for (int i = 0; i < run; i++, U += dU, V += dV, zz += gx[0]) {
        if (depthtest && zz < z[x + i]) continue;
        int tu = (int32_t)U >> 16, tv = (int32_t)V >> 16;
        if (pw) tu &= rw - 1; else { tu %= rw; if (tu < 0) tu += rw; }
        if (ph) tv &= rh - 1; else { tv %= rh; if (tv < 0) tv += rh; }
        int c = tex[tv * PAGE + tu];
        if (masked && c == hole) continue;
        if (tr) { /* player colours, as in cl_gpu.c */
          int s = c >= 192 && c < 208 ? c - 192 : c >= 240 && c < 247 ? c - 232 : -1;
          if (s >= 0) c = tr == 1 ? 112 + s : tr == 2 ? 176 + s : 216 + s / 2;
        }
        if (writez) z[x + i] = zz;
        uint32_t px = colors[c];
        if (blend) {
          uint32_t o = out[x + i], al = a->alpha, rb = ((px & 0xff00ff) * al + (o & 0xff00ff) * (255 - al)) >> 8, g = ((px & 0xff00) * al + (o & 0xff00) * (255 - al)) >> 8;
          px = 0xff000000 | (rb & 0xff00ff) | (g & 0xff00);
        }
        out[x + i] = px;
      }
      x += run; w = w2; u = u2; v = v2; d = d2; us = ue; vs = ve;
    }
  }
}

static void Draw3D(const poly_t *q) {
  const vertex_t *a = &verts[q->first];
  static struct { float x, y, w, u, v; } c[1024];
  static pt p[1026];
  int n = 0, all = 0xf;
  for (int i = 0; i < q->n; i++) {
    const vertex_t *t = &a[i];
    const float *m = cam.m;
    c[i].x = m[0] * t->x + m[4] * t->y + m[8] * t->z + m[12]; c[i].y = m[1] * t->x + m[5] * t->y + m[9] * t->z + m[13];
    c[i].w = m[3] * t->x + m[7] * t->y + m[11] * t->z + m[15]; c[i].u = t->u; c[i].v = t->v;
    all &= (c[i].x < -c[i].w) | (c[i].x > c[i].w) << 1 | (c[i].y < -c[i].w) << 2 | (c[i].y > c[i].w) << 3;
  }
  if (all) return;
  const float near = 4, hw = (float)screenw / 2, hh = (float)screenh / 2;
  for (int i = 0; i < q->n; i++) {
    int j = i + 1 < q->n ? i + 1 : 0, in = c[i].w >= near, jn = c[j].w >= near;
    for (int k = 0; k < 2; k++) {
      float x, y, w, u, v;
      if (k == 0) { if (!in) continue; x = c[i].x; y = c[i].y; w = c[i].w; u = c[i].u; v = c[i].v; }
      else {
        if (in == jn) continue;
        float t = (near - c[i].w) / (c[j].w - c[i].w);
        x = c[i].x + (c[j].x - c[i].x) * t; y = c[i].y + (c[j].y - c[i].y) * t; w = near; u = c[i].u + (c[j].u - c[i].u) * t; v = c[i].v + (c[j].v - c[i].v) * t;
      }
      float o = 1 / w;
      p[n++] = (pt){hw + x * o * hw, hh - y * o * hh, o, u * o, v * o};
    }
  }
  if (n > 2) Fill(p, n, a, q->pass, 0);
}

void SoftFrame(void) {
  if (lutnow != lut || memcmp(tintnow, cam.tint, sizeof tintnow)) {
    lutnow = lut; memcpy(tintnow, cam.tint, sizeof tintnow);
    for (int i = 0; lut && i < LEVELS * 256; i++) {
      uint32_t px = 0xff000000;
      for (int k = 0; k < 3; k++) px |= (uint32_t)((float)lut[3 * i + k] * (1 - cam.tint[3]) + cam.tint[k] * 255 * cam.tint[3]) << (8 * k);
      shade[i / 256][i % 256] = px;
    }
  }
  for (int i = 0; i < screenw * screenh; i++) { fb[i] = 0xff000000; zb[i] = 0; }
  for (int pass = 0; pass < NPASSES && pics; pass++)
    for (int k = 0; k < npolys; k++) {
      const poly_t *q = &polys[pass == PASS_BLEND ? npolys - 1 - k : k];
      if (q->pass != pass) continue;
      if (pass < PASS_WEAPON) { Draw3D(q); continue; }
      pt p[8];
      const vertex_t *a = &verts[q->first];
      int n = q->n < 8 ? q->n : 8;
      for (int i = 0; i < n; i++) p[i] = (pt){a[i].x, a[i].y, 1, a[i].u, a[i].v};
      Fill(p, n, a, pass, 55);
    }
  vh_fb_present(fb, (uint32_t)screenw, (uint32_t)screenh);
}
