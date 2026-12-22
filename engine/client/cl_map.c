/* Development client: draws the server's view as a live map with fb_present.
 * It proves the session loop (commands, views, split-screen) without a renderer. */
#include <string.h>
#include "valhalla.h"
#include "../shared.h"
enum { W = 320, H = 200 };
static uint32_t fb[W * H];
static uint8_t view[CQ_VIEW_MAX];
static int viewlen, level, game;
static int16_t verts[65536 * 2], lines[65536 * 7];
static int nverts, nlines, loaded_gen = -1;
static struct { int32_t pos, size; char name[8]; } dir[8192];

VH_EXPORT(valhalla_init) void valhalla_init(void) { vh_declare_stack_scratch(); vh_scratch(fb, sizeof fb); }
static void Load(const cq_view *v) {
  char path[] = "assets/cq1.wad"; int32_t h[3];
  path[9] = (char)('1' + v->game);
  if (vh_asset_read_at(path, 0, h, 12) != 12 || h[1] > 8192) return;
  vh_asset_read_at(path, h[2], dir, (size_t)h[1] * 16);
  for (int i = 0; i + 10 < h[1]; i++)
    if (dir[i].name[0] == 'E' && dir[i].name[2] == 'M' && dir[i].name[3] == '0' + v->level && !dir[i].name[4] && !memcmp(dir[i + 1].name, "THINGS", 6)) {
      if ((size_t)dir[i + 2].size > sizeof lines || (size_t)dir[i + 4].size > sizeof verts) return;
      nlines = (int)(vh_asset_read_at(path, dir[i + 2].pos, lines, (size_t)dir[i + 2].size) / 14);
      nverts = (int)(vh_asset_read_at(path, dir[i + 4].pos, verts, (size_t)dir[i + 4].size) / 4);
    }
  loaded_gen = (int)v->generation; level = v->level; game = v->game;
}
VH_EXPORT(valhalla_update) void valhalla_update(void) {
  vh_pad p; cq_cmd c = {0};
  if (vh_input(0, &p)) {
    c.forward = (int8_t)(-p.ly / 259); c.side = (int8_t)(p.lx / 259); c.turn = (int16_t)(-p.rx / 26); c.look = (int16_t)(-p.ry / 40);
    if (p.buttons & VH_R2) c.buttons |= CQB_FIRE;
    if (p.buttons & VH_X) c.buttons |= CQB_USE;
    if (p.buttons & VH_L3) c.buttons |= CQB_RUN;
    if (p.buttons & VH_Y) c.buttons |= CQB_NEXTWEAPON;
    if (p.buttons & VH_A) c.buttons |= CQB_ACCEPT;
    if (p.buttons & VH_START) { c.buttons |= CQB_START; c.level = 1; c.skill = 1; c.game = (p.buttons & VH_B) ? 1 : 0; }
  }
  vh_command_send(&c, sizeof c);
  viewlen = vh_view_read(view, sizeof view);
  const cq_view *v = (const cq_view *)view;
  if (viewlen >= (int)sizeof *v && v->state != CQS_TITLE && (int)v->generation != loaded_gen) Load(v);
}
static void Line(int x0, int y0, int x1, int y1, uint32_t c) {
  int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1, n = dx > dy ? dx : dy;
  if (n > 4000) return;
  for (int i = 0; i <= n; i++) {
    int x = n ? x0 + (x1 - x0) * i / n : x0, y = n ? y0 + (y1 - y0) * i / n : y0;
    if (x >= 0 && x < W && y >= 0 && y < H) fb[y * W + x] = c;
  }
}
VH_EXPORT(valhalla_render) void valhalla_render(void) {
  static const uint32_t bg[] = {0xff402010, 0xff000000, 0xff104010, 0xff104040};
  const cq_view *v = (const cq_view *)view;
  int ok = viewlen >= (int)sizeof *v;
  for (int i = 0; i < W * H; i++) fb[i] = bg[ok ? v->state & 3 : 0];
  if (ok && v->state != CQS_TITLE) {
    int cx = v->x >> 16, cy = v->y >> 16;
    for (int i = 0; i < nlines; i++) {
      const uint16_t *l = (const uint16_t *)&lines[i * 7];
      if (l[0] >= nverts || l[1] >= nverts) continue;
      Line(W / 2 + (verts[l[0] * 2] - cx) / 8, H / 2 - (verts[l[0] * 2 + 1] - cy) / 8, W / 2 + (verts[l[1] * 2] - cx) / 8,
           H / 2 - (verts[l[1] * 2 + 1] - cy) / 8, l[6] == 0xffff ? 0xffffffff : 0xff707070);
    }
    const uint8_t *q = view + sizeof *v;
    for (int i = 0; i < v->nmobjs; i++, q += sizeof(cq_mobj)) {
      cq_mobj m; memcpy(&m, q, sizeof m);
      int x = W / 2 + ((m.x >> 16) - cx) / 8, y = H / 2 - ((m.y >> 16) - cy) / 8;
      uint32_t c = m.id == v->self_mobj ? 0xff00ffff : m.flags & CQM_PLAYER ? 0xffff8000 : 0xff00c000;
      Line(x - 1, y, x + 1, y, c); Line(x, y - 1, x, y + 1, c);
    }
    for (int i = 0; i < v->health && i < 200; i++) fb[(H - 3) * W + i] = 0xff00ff00;
  }
  vh_fb_present(fb, W, H);
}
