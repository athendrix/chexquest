/* The client's three entry points: init, update (input in, view out) and render. */
#include <stdlib.h>
#include "cl.h"
#include "valhalla_webgpu.h"

struct state now, before;
float tickfrac;
extern float aimzoom; /* 0..1 while the left trigger is held (cl_input.c) */
static uint8_t raw[CQ_VIEW_MAX];
static int gpu, atlasgame = -1, loadedgen = -1;
static double clock_ticks;       /* where the picture is, in ticks; follows `ticks` smoothly */
static uint32_t ticks;
static uint64_t lastns;
void InputCommand(cq_cmd *c);

VH_EXPORT(valhalla_init) void valhalla_init(void) {
  vh_declare_stack_scratch();
  vh_scratch(verts, sizeof verts);
  vh_scratch(polys, sizeof polys);
  gpu = vh_gpu_available();
  if (gpu) GpuInit(); else SoftInit();
  SoundInit();
  PrefsLoad();
}

static void Alloc(struct state *s) {
  free(s->sector); free(s->side);
  s->sector = malloc((size_t)geo.nsectors * sizeof *s->sector);
  s->side = malloc((size_t)(geo.nsides ? geo.nsides : 1) * sizeof *s->side);
  if (!s->sector || !s->side) { geo.nsectors = 0; return; }
  memcpy(s->sector, geo.sectors, (size_t)geo.nsectors * sizeof *s->sector);
  memcpy(s->side, geo.sides, (size_t)geo.nsides * sizeof *s->side);
}

static const uint8_t *viewsounds;
const uint8_t *ViewSounds(void) { return viewsounds; }
static void ReadView(void) {
  int n = vh_view_read(raw, sizeof raw);
  if (n < (int)sizeof(cq_view)) return;
  cq_view v;
  memcpy(&v, raw, sizeof v);
  if ((size_t)n < sizeof v + v.nmobjs * sizeof(cq_mobj) + v.nsectors * sizeof(cq_sector) + v.nsides * sizeof(cq_side) + v.nsounds * sizeof(cq_sound)) return;
  int fresh = 0;
  if (v.state != CQS_TITLE && (int)v.generation != loadedgen) {
    int got = LoadGame(v.game);
    fresh = 1;
    if (got == LOAD_WAIT) geo.nsectors = 0; /* ask again next tick */
    else loadedgen = (int)v.generation;
    if (got == LOAD_WAIT) {}
    else if (!got || !LoadLevelGeo(v.game, v.level)) { geo.nsectors = 0; vh_log("this level's picture data is missing or damaged"); }
    else { Alloc(&now); Alloc(&before); free(mapped); mapped = calloc((size_t)geo.nlines + 1, 1); }
  }
  before.v = now.v; before.valid = now.valid; before.nmobjs = now.nmobjs;
  memcpy(before.mobj, now.mobj, (size_t)now.nmobjs * sizeof *now.mobj);
  if (geo.nsectors) {
    memcpy(before.sector, now.sector, (size_t)geo.nsectors * sizeof *now.sector);
    memcpy(now.sector, geo.sectors, (size_t)geo.nsectors * sizeof *now.sector);
    memcpy(now.side, geo.sides, (size_t)geo.nsides * sizeof *now.side);
  }
  now.v = v; now.valid = 1;
  now.nmobjs = v.nmobjs < 1200 ? v.nmobjs : 1200;
  const uint8_t *p = raw + sizeof v;
  memcpy(now.mobj, p, (size_t)now.nmobjs * sizeof *now.mobj);
  p += v.nmobjs * sizeof(cq_mobj);
  for (int i = 0; i < v.nsectors; i++, p += sizeof(cq_sector)) {
    cq_sector s; memcpy(&s, p, sizeof s);
    if (s.index >= geo.nsectors) continue;
    gsector_t *d = &now.sector[s.index];
    d->floor = s.floor; d->ceiling = s.ceiling; d->light = s.light;
    d->floorpic = (uint16_t)(s.floorpic + texfirstflat); d->ceilingpic = (uint16_t)(s.ceilingpic + texfirstflat);
  }
  for (int i = 0; i < v.nsides; i++, p += sizeof(cq_side)) {
    cq_side s; memcpy(&s, p, sizeof s);
    if (s.index >= geo.nsides) continue;
    now.side[s.index].top = s.top; now.side[s.index].bottom = s.bottom; now.side[s.index].mid = s.mid;
  }
  viewsounds = p;
  if (fresh || !before.valid) {
    before.v = now.v; before.nmobjs = 0; before.valid = 1;
    if (geo.nsectors) memcpy(before.sector, now.sector, (size_t)geo.nsectors * sizeof *now.sector);
  }
  ticks++;
  SoundUpdate();
}

VH_EXPORT(valhalla_update) void valhalla_update(void) {
  cq_cmd c = {0};
  InputCommand(&c);
  vh_command_send(&c, sizeof c);
  LoadMore();
  ReadView();
}

static void PlaceCamera(void) {
  const cq_view *a = &before.v, *b = &now.v;
  if (llabs((int64_t)b->x - a->x) > 64 << 16 || llabs((int64_t)b->y - a->y) > 64 << 16) a = b; /* teleported */
  cam.x = ((float)a->x + (float)(b->x - a->x) * tickfrac) / 65536; cam.y = ((float)a->y + (float)(b->y - a->y) * tickfrac) / 65536;
  cam.z = ((float)a->viewz + (float)(b->viewz - a->viewz) * tickfrac) / 65536;
  cam.yaw = (float)((double)(a->angle + (uint32_t)(int32_t)((double)(int32_t)(b->angle - a->angle) * tickfrac)) * (2 * 3.14159265358979 / 4294967296.0));
  cam.pitch = ((float)a->pitch + (float)(b->pitch - a->pitch) * tickfrac) * (2 * PI / 65536);
  float zoom = 1 - .25f * aimzoom;
  cam.tany = .75f * zoom; cam.tanx = cam.tany * (float)screenw / (float)screenh;
  if (cam.tanx > 1.6f) { cam.tany *= 1.6f / cam.tanx; cam.tanx = 1.6f; } /* very wide split-screen strips */
  cam.extralight = b->extralight; cam.fixedmap = b->fixedcolormap;
  /* Doom's palette flashes, as a blend */
  float hurt = b->damagecount ? (float)((b->damagecount + 7) >> 3) / 9 : 0, got = b->bonuscount ? (float)((b->bonuscount + 7) >> 3) / 8 : 0;
  memset(cam.tint, 0, sizeof cam.tint);
  int suit = b->powers[3];
  if (hurt > 0 || suit > 4 * 32 || (suit & 8)) { cam.tint[0] = .07f; cam.tint[1] = .93f; cam.tint[2] = .05f; cam.tint[3] = .14f; } /* always green: it's slime */
  else if (got > 0) { cam.tint[0] = .91f; cam.tint[1] = .8f; cam.tint[2] = .25f; cam.tint[3] = (got > .5f ? .5f : got) * .8f; }
}

VH_EXPORT(valhalla_render) void valhalla_render(void) {
  uint64_t ns = 0;
  uint32_t w = 640, h = 480;
  vh_render_time(&ns, NULL);
  if (gpu) vh_gpu_frame_size(&w, &h); else vh_display_size(&w, &h);
  screenw = (int)w; screenh = (int)h;
  if (!gpu) SoftSize(&screenw, &screenh);
  /* run a clock of our own at the tick rate and lean it towards the ticks that really arrived */
  double dt = lastns && ns > lastns ? (double)(ns - lastns) * 35e-9 : 0;
  lastns = ns;
  clock_ticks += dt;
  double behind = (double)ticks - clock_ticks; /* wants to be about half a tick */
  if (behind < 0 || behind > 2) clock_ticks = (double)ticks - (behind < 0 ? 0 : 1);
  else clock_ticks += (behind - .5) * .05;
  behind = (double)ticks - clock_ticks;
  tickfrac = behind > 1 ? 0 : behind < 0 ? 1 : (float)(1 - behind);

  if (!pics) { LoadGame(0); while (LoadMore() == LOAD_WAIT) {} } /* starting up: there is nothing to show without them */
  SceneBegin();
  memset(cam.tint, 0, sizeof cam.tint);
  cam.fixedmap = 0;
  if (now.valid && now.v.state == CQS_LEVEL && geo.nsectors && now.v.self_mobj) { PlaceCamera(); DrawWorld(); if (now.v.playerstate != 1 || now.v.psp[0].sprite != 0xffff) DrawWeapon(); }
  SoundRender();
  if (pics) DrawHud();
  if (gpu) {
    if (pics && atlasgame != LoadedGame()) { GpuLoadAtlas(); atlasgame = LoadedGame(); }
    GpuFrame();
  } else SoftFrame();
}
