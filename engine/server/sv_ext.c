/* See sv_ext.h. tools/cq3.py writes the lumps; the file is still checked, because it decides array indices. */
#include <stdlib.h>
#include <string.h>
#include "d_englsh.h"
#include "deh_main.h"
#include "doomstat.h"
#include "g_game.h"
#include "i_system.h"
#include "m_bbox.h"
#include "m_random.h"
#include "p_setup.h"
#include "s_sound.h"
#include "sounds.h"
#include "w_wad.h"
#include "z_zone.h"
#include "sv.h"
#include "sv_ext.h"

int cq_ext;
extern int numvertexes, numsegs, numsubsectors, numnodes, numsides;
extern int bmapwidth, bmapheight;
extern fixed_t bmaporgx, bmaporgy;
extern mobj_t **blocklinks;
extern byte *rejectmatrix;
void P_GroupLines(void);
void P_SpawnMapThing(mapthing_t *mthing);

typedef struct { double a, b, c; } plane_t;
typedef struct { plane_t p[2]; fixed_t base[2]; int first, count; unsigned char sloped; } xsector_t;
typedef struct { int target, control, type, flags, alpha, side; } stack_t_;
typedef struct { int id; unsigned short when, lock, first, count; } xline_t;
#pragma pack(push, 1)
typedef struct { unsigned short act; short tag; int a, b, c; } action_t_;
typedef struct { int x, y, z; short angle; unsigned short type, options, id, arg; } mapthing3_t;
typedef struct { int v1, v2; unsigned flags; int id, side[2]; unsigned short when, lock, first, count; } mapline3_t;
typedef struct { int x, y; char top[8], bottom[8], mid[8]; int sector; } mapside3_t;
typedef struct { int floor, ceiling; char floorpic[8], ceilingpic[8]; short light, special; int tag, pad; double plane[2][3]; } mapsector3_t;
typedef struct { int x, y, dx, dy; short box[2][4]; unsigned child[2]; } mapnode3_t;
#pragma pack(pop)
_Static_assert(sizeof(action_t_) == 16 && sizeof(mapthing3_t) == 22 && sizeof(mapline3_t) == 32 && sizeof(mapside3_t) == 36 && sizeof(mapsector3_t) == 84 && sizeof(mapnode3_t) == 40, "map layouts");
/* same order as ACT in tools/cq3.py */
enum { A_NONE_, A_DOOR_OPEN, A_DOOR_CLOSE, A_DOOR_RAISE, A_FLOOR_LOWER_VALUE, A_CEILING_LOWER_VALUE, A_FLOOR_LOWER_NEAREST, A_ELEVATOR_NEAREST, A_PLAT_DOWN, A_PLAT_UP,
  A_TELEPORT, A_EXIT, A_LIGHT, A_SET_TEXTURE, A_TEXTURE_WHILE_MOVING, A_SOUND, A_POLY_SWING, A_POLY_SLIDE, A_DELAY, A_IF_NONE_LEFT, A_MUSIC, A_MESSAGE, A_TOGGLE_TEXTURE,
  A_FLOOR_RAISE_NEAREST, A_WAIT_MOVING, A_FLOOR_LOWER_LOWEST, A_PLAT_PERPETUAL, NACTIONS };

static xsector_t *xs; static stack_t_ *stacks; static xline_t *xl; static action_t_ *acts;
static int nstacks, nacts, nnames, ntags, *block32, nblock32;
static short *names;
static struct { int tag, sector; } *tags;
static struct { unsigned short first, count; } *deaths; static int ndeaths;
static struct { int sector, dx, dy; } *carry; static int ncarry;
static struct { int x1, y1, x2, y2, sx, sy, dist, speed, wait, id; } *leaf; static int nleaf;
static struct { int at, dir, wait; degenmobj_t origin; } slide[2];
uint8_t sv_slide[2];
static short *thingid; /* teleport spots by id */
static fixed_t (*spot)[3]; static angle_t *spotangle; static int nspots;

/* scripts that wait, and textures to put back when a door stops */
enum { NRUN = 32 };
static struct { short active, next, left, wait, movetag; line_t *line; } run[NRUN];
static struct { int active, id, tex, tag; } restore[NRUN];

/* ---- geometry */
static fixed_t At(const sector_t *s, int part, fixed_t x, fixed_t y) {
  fixed_t h = part ? s->ceilingheight : s->floorheight;
  if (!cq_ext) return h;
  const xsector_t *q = &xs[s - sectors];
  if (!(q->sloped & (1 << part))) return h;
  double z = q->p[part].a * x + q->p[part].b * y + q->p[part].c * 65536.0 + (double)(h - q->base[part]);
  return z > 2e9 ? 2000000000 : z < -2e9 ? -2000000000 : (fixed_t)z;
}
fixed_t SV_FloorAt(const sector_t *s, fixed_t x, fixed_t y) { return At(s, 0, x, y); }
fixed_t SV_CeilingAt(const sector_t *s, fixed_t x, fixed_t y) { return At(s, 1, x, y); }
int SV_Sloped(const sector_t *s) { return cq_ext && xs[s - sectors].sloped; }
void SV_Span(const sector_t *s, fixed_t x, fixed_t y, fixed_t z, fixed_t height, fixed_t *floor, fixed_t *ceiling) {
  *floor = At(s, 0, x, y); *ceiling = At(s, 1, x, y);
  if (!cq_ext) return;
  const xsector_t *q = &xs[s - sectors];
  for (int i = q->first; i < q->first + q->count; i++) {
    if ((stacks[i].type & 3) != 1) continue; /* only solid ones carry or stop anybody */
    const sector_t *c = &sectors[stacks[i].control];
    int64_t top = At(c, 1, x, y), bottom = At(c, 0, x, y), mid = (top + bottom) / 2;
    if (llabs(z - mid) < llabs((int64_t)z + height - mid)) { if (top > *floor) *floor = (fixed_t)top; } /* standing above its middle */
    else if (bottom < *ceiling) *ceiling = (fixed_t)bottom;
  }
}
void SV_OpeningAt(line_t *l, fixed_t x, fixed_t y, fixed_t z, fixed_t height) {
  if (!l->backsector) { openrange = 0; return; }
  fixed_t f1, c1, f2, c2;
  SV_Span(l->frontsector, x, y, z, height, &f1, &c1); SV_Span(l->backsector, x, y, z, height, &f2, &c2);
  opentop = c1 < c2 ? c1 : c2;
  openbottom = f1 > f2 ? f1 : f2; lowfloor = f1 > f2 ? f2 : f1;
  openrange = opentop - openbottom;
}
void SV_OpeningNear(line_t *l, const mobj_t *m, fixed_t x, fixed_t y) {
  double dx = l->dx, dy = l->dy, n = dx * dx + dy * dy, t = n > 0 ? ((x - (double)l->v1->x) * dx + (y - (double)l->v1->y) * dy) / n : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  SV_OpeningAt(l, (fixed_t)(l->v1->x + dx * t), (fixed_t)(l->v1->y + dy * t), m->z, m->height);
}
int SV_BlockLines(int x, int y, boolean (*func)(line_t *)) {
  for (const int *p = &block32[block32[4 + y * bmapwidth + x]]; *p != -1; p++) {
    line_t *l = &lines[*p];
    if (l->validcount == validcount) continue;
    l->validcount = validcount;
    if (!func(l)) return false;
  }
  return true;
}

/* ---- loading */
static void *Table(int lump, int size, int *count) {
  int n = W_LumpLength(lump);
  if (n % size) I_Error("map lump %d: bad length", lump);
  *count = n / size;
  void *p = Z_Malloc(n + 4, PU_LEVEL, 0);
  W_ReadLump(lump, p);
  return p;
}
/* records are read from the arena's free end, not kept */
#define EACH(lump, T, r) \
  for (const T *first_ = W_Borrow(lump), *r = first_, *end_ = first_ + COUNT(lump, T); r < end_; r++)
#define AT(r) ((int)(r - first_))
#define COUNT(lump, T) (W_LumpLength(lump) / (int)sizeof(T))
#define NEW(n, T) Z_Malloc((n) * (int)sizeof(T), PU_LEVEL, 0)
static void Need(int ok, const char *what) { if (!ok) I_Error("map: bad %s", what); }

int SV_ExtLoad(int lump) {
  char magic[4] = {0};
  cq_ext = 0;
  nleaf = ncarry = 0; memset(slide, 0, sizeof slide); memset(sv_slide, 0, sizeof sv_slide);
  if (W_LumpLength(lump) == 4) W_ReadLump(lump, magic);
  if (memcmp(magic, "CQX1", 4)) return 0;
  cq_ext = 1;
  memset(run, 0, sizeof run); memset(restore, 0, sizeof restore);

  block32 = Table(lump + ML_BLOCKMAP, 4, &nblock32);
  Need(nblock32 >= 4, "block map");
  bmaporgx = block32[0] << FRACBITS; bmaporgy = block32[1] << FRACBITS; bmapwidth = block32[2]; bmapheight = block32[3];
  Need(bmapwidth > 0 && bmapheight > 0 && bmapwidth <= 512 && bmapheight <= 512 && nblock32 > 4 + bmapwidth * bmapheight && block32[nblock32 - 1] == -1, "block map");
  numlines = COUNT(lump + ML_LINEDEFS, mapline3_t);
  for (int i = 0; i < bmapwidth * bmapheight; i++) Need(block32[4 + i] >= 4 + bmapwidth * bmapheight && block32[4 + i] < nblock32, "block map");
  for (int i = 4 + bmapwidth * bmapheight; i < nblock32; i++) Need(block32[i] >= -1 && block32[i] < numlines, "block map");
  blocklinks = NEW(bmapwidth * bmapheight, mobj_t *);

  numvertexes = COUNT(lump + ML_VERTEXES, vertex_t);
  vertexes = Table(lump + ML_VERTEXES, sizeof(vertex_t), &numvertexes);

  numsectors = COUNT(lump + ML_SECTORS, mapsector3_t);
  Need(numsectors > 0, "sectors");
  sectors = NEW(numsectors, sector_t); xs = NEW(numsectors, xsector_t);
  EACH(lump + ML_SECTORS, mapsector3_t, m) {
    const int i = AT(m); (void)i;
    sector_t *s = &sectors[i]; xsector_t *q = &xs[i];
    s->floorheight = q->base[0] = m->floor; s->ceilingheight = q->base[1] = m->ceiling;
    s->floorpic = R_FlatNumForName(m->floorpic); s->ceilingpic = R_FlatNumForName(m->ceilingpic);
    s->lightlevel = m->light; s->special = m->special; s->tag = (short)m->tag;
    for (int k = 0; k < 2; k++) {
      q->p[k] = (plane_t){m->plane[k][0], m->plane[k][1], m->plane[k][2]};
      if (q->p[k].a != 0 || q->p[k].b != 0) q->sloped |= (unsigned char)(1 << k);
    }
  }
  numsides = COUNT(lump + ML_SIDEDEFS, mapside3_t);
  sides = NEW(numsides, side_t);
  EACH(lump + ML_SIDEDEFS, mapside3_t, m) {
    const int i = AT(m); (void)i;
    Need(m->sector >= 0 && m->sector < numsectors, "side");
    sides[i] = (side_t){m->x, m->y, (short)R_TextureNumForName(m->top), (short)R_TextureNumForName(m->bottom), (short)R_TextureNumForName(m->mid), &sectors[m->sector]};
  }
  acts = Table(lump + ML_BLOCKMAP + 2, sizeof(action_t_), &nacts);
  for (int i = 0; i < nacts; i++) Need(acts[i].act < NACTIONS, "action");
  lines = NEW(numlines, line_t); xl = NEW(numlines, xline_t);
  EACH(lump + ML_LINEDEFS, mapline3_t, m) {
    const int i = AT(m); (void)i;
    Need(m->v1 >= 0 && m->v1 < numvertexes && m->v2 >= 0 && m->v2 < numvertexes && m->side[0] >= 0 && m->side[0] < numsides && m->side[1] >= -1 && m->side[1] < numsides && m->first + m->count <= nacts, "line");
    line_t *l = &lines[i];
    vertex_t *a = l->v1 = &vertexes[m->v1], *b = l->v2 = &vertexes[m->v2];
    l->flags = (short)m->flags; l->special = m->count ? XL_SPECIAL : 0;
    l->dx = b->x - a->x; l->dy = b->y - a->y;
    l->slopetype = !l->dx ? ST_VERTICAL : !l->dy ? ST_HORIZONTAL : (l->dx ^ l->dy) >= 0 ? ST_POSITIVE : ST_NEGATIVE;
    l->bbox[BOXLEFT] = a->x < b->x ? a->x : b->x; l->bbox[BOXRIGHT] = a->x < b->x ? b->x : a->x;
    l->bbox[BOXBOTTOM] = a->y < b->y ? a->y : b->y; l->bbox[BOXTOP] = a->y < b->y ? b->y : a->y;
    l->sidenum[0] = (short)m->side[0]; l->sidenum[1] = (short)m->side[1];
    l->frontsector = sides[m->side[0]].sector; l->backsector = m->side[1] < 0 ? NULL : sides[m->side[1]].sector;
    if (l->backsector) l->flags |= ML_TWOSIDED; else l->flags &= ~ML_TWOSIDED;
    xl[i] = (xline_t){m->id, m->when, m->lock, m->first, m->count};
  }
  numsegs = COUNT(lump + ML_SEGS, int[4]);
  segs = NEW(numsegs, seg_t);
  typedef struct { int v1, v2, line, side; } mapseg3_t;
  EACH(lump + ML_SEGS, mapseg3_t, m) {
    const int i = AT(m); (void)i;
    Need(m->v1 >= 0 && m->v1 < numvertexes && m->v2 >= 0 && m->v2 < numvertexes && m->line >= 0 && m->line < numlines && (m->side == 0 || (m->side == 1 && lines[m->line].sidenum[1] >= 0)), "wall piece");
    line_t *l = &lines[m->line]; seg_t *s = &segs[i];
    s->v1 = &vertexes[m->v1]; s->v2 = &vertexes[m->v2]; s->linedef = l; s->sidedef = &sides[l->sidenum[m->side]];
    s->frontsector = s->sidedef->sector; s->backsector = l->sidenum[m->side ^ 1] < 0 ? NULL : sides[l->sidenum[m->side ^ 1]].sector;
  }
  typedef struct { int count, first, sector; } mapsub3_t;
  numsubsectors = COUNT(lump + ML_SSECTORS, mapsub3_t);
  Need(numsubsectors > 0 && numsubsectors < 0x8000 && numsegs < 0x8000, "floor pieces");
  subsectors = NEW(numsubsectors, subsector_t);
  EACH(lump + ML_SSECTORS, mapsub3_t, m) {
    const int i = AT(m); (void)i;
    Need(m->count > 0 && m->first >= 0 && m->first <= numsegs - m->count, "floor piece");
    subsectors[i].numlines = (short)m->count; subsectors[i].firstline = (short)m->first;
  }
  numnodes = COUNT(lump + ML_NODES, mapnode3_t);
  nodes = NEW(numnodes, node_t);
  EACH(lump + ML_NODES, mapnode3_t, m) {
    const int i = AT(m); (void)i;
    node_t *n = &nodes[i];
    n->x = m->x; n->y = m->y; n->dx = m->dx; n->dy = m->dy;
    for (int k = 0; k < 2; k++) {
      unsigned c = m->child[k];
      Need(c & 0x80000000u ? (c & 0x7fffffff) < (unsigned)numsubsectors : c < (unsigned)i, "node"); /* children first, so walks end */
      n->children[k] = (unsigned short)(c & 0x80000000u ? (c & 0x7fff) | NF_SUBSECTOR : c);
      for (int j = 0; j < 4; j++) n->bbox[k][j] = m->box[k][j] << FRACBITS;
    }
  }
  P_GroupLines();
  rejectmatrix = Z_Malloc((numsectors * numsectors + 7) / 8, PU_LEVEL, 0);

  stacks = Table(lump + ML_BLOCKMAP + 1, sizeof(stack_t_), &nstacks);
  for (int i = 0, last = 0; i < nstacks; i++) {
    const stack_t_ *k = &stacks[i];
    Need(k->target >= last && k->target < numsectors && k->control >= 0 && k->control < numsectors, "stacked floor");
    last = k->target;
    if (!xs[k->target].count++) xs[k->target].first = i;
  }
  char (*nm)[8] = Table(lump + ML_BLOCKMAP + 3, 8, &nnames);
  names = NEW(nnames + 1, short);
  for (int i = 0; i < nnames; i++) names[i] = (short)R_TextureNumForName(nm[i]);
  Z_Free(nm);
  tags = Table(lump + ML_BLOCKMAP + 4, 8, &ntags);
  for (int i = 0; i < ntags; i++) Need(tags[i].sector >= 0 && tags[i].sector < numsectors, "tag");
  deaths = Table(lump + ML_BLOCKMAP + 5, 4, &ndeaths);
  for (int i = 0; i < ndeaths; i++) Need(deaths[i].first + deaths[i].count <= nacts, "script");
  carry = Table(lump + ML_BLOCKMAP + 6, 12, &ncarry);
  for (int i = 0; i < ncarry; i++) Need(carry[i].sector >= 0 && carry[i].sector < numsectors, "conveyor");
  leaf = Table(lump + ML_BLOCKMAP + 7, 40, &nleaf);
  Need(nleaf <= 2, "sliding doors");
  for (int i = 0; i < nleaf; i++) {
    Need(leaf[i].dist > 0 && leaf[i].dist < 256 && leaf[i].speed > 0 && leaf[i].speed < 64 && abs(leaf[i].sx) + abs(leaf[i].sy) == 1, "sliding door");
    slide[i].origin.x = leaf[i].x1 / 2 + leaf[i].x2 / 2; slide[i].origin.y = leaf[i].y1 / 2 + leaf[i].y2 / 2;
  }
  return 1;
}

static int skillbit(void) { return gameskill <= sk_easy ? 1 : gameskill == sk_medium ? 2 : 4; }
void SV_ExtThings(int lump) {
  nspots = 0;
  EACH(lump, mapthing3_t, m) if (m->type == 14 || m->type == 9044) nspots++;
  thingid = NEW(nspots + 1, short); spot = Z_Malloc(nspots * 12 + 4, PU_LEVEL, 0); spotangle = NEW(nspots + 1, angle_t);
  int k = 0;
  EACH(lump, mapthing3_t, m) {
    const int i = AT(m); (void)i;
    if (m->type == 14 || m->type == 9044) {
      thingid[k] = (short)m->id; spot[k][0] = m->x; spot[k][1] = m->y; spot[k][2] = m->z;
      spotangle[k++] = (angle_t)((int64_t)m->angle * 0x100000000LL / 360);
      if (m->type != 14) continue;
    }
    if (!(m->options & skillbit())) continue;
    mapthing_t t = {(short)(m->x >> FRACBITS), (short)(m->y >> FRACBITS), m->angle, (short)m->type, (short)(7 | (m->options & 8 ? MTF_AMBUSH : 0) | (m->options & 16))};
    thinker_t *before = thinkercap.prev;
    P_SpawnMapThing(&t);
    if (thinkercap.prev != before && thinkercap.prev->function.acp1 == (actionf_p1)P_MobjThinker) { /* put it exactly where the map says */
      mobj_t *o = (mobj_t *)thinkercap.prev;
      if (o->player) continue;
      P_UnsetThingPosition(o); o->x = m->x; o->y = m->y; P_SetThingPosition(o);
      const sector_t *s = o->subsector->sector;
      fixed_t f = At(s, 0, o->x, o->y), c = At(s, 1, o->x, o->y);
      o->z = o->flags & MF_SPAWNCEILING ? c - o->height - m->z : f + m->z;
      SV_Span(s, o->x, o->y, o->z, o->height, &o->floorz, &o->ceilingz);
      if (!(o->flags & (MF_NOGRAVITY | MF_SPAWNCEILING)) && o->z < o->floorz) o->z = o->floorz;
      o->angle = (angle_t)((int64_t)m->angle * 0x100000000LL / 360);
      if (m->arg <= ndeaths) o->cq_death = m->arg;
    }
  }
}

/* ---- movers: one kind does doors, lifts and floors */
typedef struct { thinker_t thinker; sector_t *sector; fixed_t speed, low, high; int part, dir, wait, count, kind, back; } mover_t; /* back: on the way home */
enum { MV_ONCE, MV_RETURN, MV_FOREVER, MV_LIFTBOTH }; /* kind */
static void Stop(mover_t *m) { m->sector->specialdata = NULL; P_RemoveThinker(&m->thinker); }
void T_CqMover(mover_t *m) {
  if (m->dir == 0) {
    if (--m->count > 0) return;
    fixed_t h = m->part ? m->sector->ceilingheight : m->sector->floorheight;
    m->dir = h >= m->high ? -1 : 1;
    S_StartSound(&m->sector->soundorg, m->part ? sfx_dorcls : sfx_pstart);
    return;
  }
  fixed_t dest = m->dir > 0 ? m->high : m->low;
  if (m->kind == MV_LIFTBOTH) { /* the leading side goes first so nobody is squeezed */
    fixed_t gap = m->sector->ceilingheight - m->sector->floorheight;
    if (T_MovePlane(m->sector, m->speed, dest + gap, false, 1, m->dir) == crushed) return;
  }
  result_e r = T_MovePlane(m->sector, m->speed, dest, false, m->part, m->dir);
  if (r == crushed) { if (m->kind == MV_RETURN || m->kind == MV_FOREVER) { m->dir = -m->dir; m->back = 0; } return; }
  if (r != pastdest) return;
  if (!m->part) S_StartSound(&m->sector->soundorg, sfx_pstop);
  if (m->kind == MV_FOREVER || (m->kind == MV_RETURN && !m->back)) { m->dir = 0; m->count = m->wait > 0 ? m->wait : 1; m->back = 1; }
  else Stop(m);
}
static void Move(sector_t *s, int part, int dir, fixed_t low, fixed_t high, int speed, int wait, int kind, int sound) {
  if (s->specialdata) { /* using a closing door again opens it */
    mover_t *m = s->specialdata;
    if (part && m->thinker.function.acp1 == (actionf_p1)T_CqMover && m->part && m->kind == MV_RETURN && m->dir < 0 && dir > 0) { m->dir = 1; m->back = 0; }
    return;
  }
  mover_t *m = Z_Malloc(sizeof *m, PU_LEVSPEC, 0);
  P_AddThinker(&m->thinker);
  m->thinker.function.acp1 = (actionf_p1)T_CqMover;
  s->specialdata = m;
  int v = abs(speed) < 1 ? 8 : abs(speed) > 1024 ? 1024 : abs(speed);
  m->sector = s; m->part = part; m->dir = dir; m->low = low; m->high = high; m->speed = v * (FRACUNIT / 8); m->wait = wait; m->kind = kind;
  if (sound) S_StartSound(&s->soundorg, sound);
}

static int NextTagged(int tag, line_t *l, int i) { /* tag 0 = the sector behind the line; -1 ends */
  if (!tag) return i < 0 && l && l->backsector ? 0 : -1;
  for (i++; i < ntags; i++) if (tags[i].tag == tag) return i;
  return -1;
}
static int Busy(int tag) {
  for (int i = 0; i < ntags; i++) if (tags[i].tag == tag && sectors[tags[i].sector].specialdata) return 1;
  return 0;
}
static void SlideOpen(void);
#define SetTexture SV_SetLineTexture
void SetTexture(int id, int back, int where, int tex) { /* where: 0 top, 1 middle, 2 bottom */
  for (int i = 0; i < numlines; i++) {
    if (xl[i].id != id || lines[i].sidenum[back & 1] < 0) continue;
    side_t *s = &sides[lines[i].sidenum[back & 1]];
    *(where == 0 ? &s->toptexture : where == 1 ? &s->midtexture : &s->bottomtexture) = (short)tex;
  }
}
static int Name(int i) { return i >= 0 && i < nnames ? names[i] : 0; }

static int Teleport(mobj_t *m, int id, int tag) {
  if (m->flags & MF_MISSILE) return 0;
  int pick[16], n = 0;
  for (int i = 0; i < nspots && n < 16; i++) {
    if (id ? thingid[i] != id : 0) continue;
    if (tag) {
      int s = (int)(R_PointInSubsector(spot[i][0], spot[i][1])->sector - sectors), ok = 0;
      for (int k = 0; k < ntags; k++) ok |= tags[k].tag == tag && tags[k].sector == s;
      if (!ok) continue;
    } else if (!id) continue;
    pick[n++] = i;
  }
  if (!n) return 0;
  int i = pick[n > 1 ? P_Random() % n : 0];
  fixed_t x = m->x, y = m->y, z = m->z;
  if (!P_TeleportMove(m, spot[i][0], spot[i][1])) return 0;
  m->z = m->floorz;
  if (m->player) { m->player->viewz = m->z + m->player->viewheight; m->reactiontime = 18; }
  S_StartSound(P_SpawnMobj(x, y, z, MT_TFOG), sfx_telept);
  unsigned an = spotangle[i] >> ANGLETOFINESHIFT;
  S_StartSound(P_SpawnMobj(spot[i][0] + 20 * finecosine[an], spot[i][1] + 20 * finesine[an], m->z, MT_TFOG), sfx_telept);
  m->angle = spotangle[i]; m->momx = m->momy = m->momz = 0;
  return 1;
}

/* -> 0 to go on, 1 to wait (run[r] says for what), 2 to stop */
static int Act(const action_t_ *a, line_t *l, mobj_t *m, int side, int r, int *did) {
  int tag = a->tag;
  switch (a->act) {
    case A_TELEPORT: if (m && side == 0) *did |= Teleport(m, a->tag, a->a); return 0;
    case A_EXIT: G_ExitLevel(); *did = 1; return 0;
    case A_SET_TEXTURE: SetTexture(tag, a->b, a->c, Name(a->a)); return 0;
    case A_TEXTURE_WHILE_MOVING:
      SetTexture(tag, 0, 0, Name(a->a));
      for (int i = 0; i < NRUN; i++) if (!restore[i].active || restore[i].id == tag) { restore[i].active = 1; restore[i].id = tag; restore[i].tex = Name(a->b); restore[i].tag = a->c; break; }
      return 0;
    case A_POLY_SLIDE: SlideOpen(); *did = 1; return 0;
    case A_SOUND: if (a->a > 0 && a->a < NUMSFX) S_StartSound(m, a->a); *did = 1; return 0;
    case A_DELAY: run[r].wait = (short)(a->a > 0 && a->a < 32767 ? a->a : 1); return 1;
    case A_WAIT_MOVING: run[r].movetag = (short)tag; return 1;
    case A_IF_NONE_LEFT: /* the big slime this waits for: go on only when none is standing */
      for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next)
        if (t->function.acp1 == (actionf_p1)P_MobjThinker && ((mobj_t *)t)->info->doomednum == 3003 && ((mobj_t *)t)->health > 0) return 2;
      return 0;
    default: break;
  }
  for (int i = NextTagged(tag, l, -1); i >= 0; i = tag ? NextTagged(tag, l, i) : -1) {
    sector_t *s = tag ? &sectors[tags[i].sector] : l->backsector;
    fixed_t f = s->floorheight, c = s->ceilingheight;
    *did = 1;
    switch (a->act) {
      case A_DOOR_OPEN: Move(s, 1, 1, f, P_FindLowestCeilingSurrounding(s) - 4 * FRACUNIT, a->a, 0, MV_ONCE, a->a >= 64 ? sfx_bdopn : sfx_doropn); break;
      case A_DOOR_RAISE: Move(s, 1, 1, f, P_FindLowestCeilingSurrounding(s) - 4 * FRACUNIT, a->a, a->b, MV_RETURN, a->a >= 64 ? sfx_bdopn : sfx_doropn); break;
      case A_DOOR_CLOSE: Move(s, 1, -1, f, c, a->a, 0, MV_ONCE, sfx_dorcls); break;
      case A_FLOOR_LOWER_VALUE: Move(s, 0, -1, f - (a->b & 0x3fff) * FRACUNIT, f, a->a, 0, MV_ONCE, sfx_pstart); break;
      case A_CEILING_LOWER_VALUE: /* together with the floor when both are asked for */
        if (s->specialdata && ((mover_t *)s->specialdata)->thinker.function.acp1 == (actionf_p1)T_CqMover) ((mover_t *)s->specialdata)->kind = MV_LIFTBOTH;
        else Move(s, 1, -1, c - (a->b & 0x3fff) * FRACUNIT, c, a->a, 0, MV_ONCE, sfx_pstart);
        break;
      case A_FLOOR_LOWER_NEAREST: Move(s, 0, -1, P_FindHighestFloorSurrounding(s) < f ? P_FindHighestFloorSurrounding(s) : P_FindLowestFloorSurrounding(s), f, a->a, 0, MV_ONCE, sfx_pstart); break;
      case A_FLOOR_LOWER_LOWEST: Move(s, 0, -1, P_FindLowestFloorSurrounding(s), f, a->a, 0, MV_ONCE, sfx_pstart); break;
      case A_FLOOR_RAISE_NEAREST: Move(s, 0, 1, f, P_FindNextHighestFloor(s, f), a->a, 0, MV_ONCE, sfx_pstart); break;
      case A_ELEVATOR_NEAREST: Move(s, 0, 1, f, P_FindNextHighestFloor(s, f), a->a, 0, MV_LIFTBOTH, sfx_pstart); break;
      case A_PLAT_DOWN: { fixed_t low = P_FindLowestFloorSurrounding(s) + a->c * FRACUNIT; Move(s, 0, -1, low < f ? low : f, f, a->a, a->b, MV_RETURN, sfx_pstart); break; }
      case A_PLAT_UP: { fixed_t up = P_FindHighestFloorSurrounding(s); Move(s, 0, 1, f, up > f ? up : f, a->a, a->b, MV_RETURN, sfx_pstart); break; }
      case A_PLAT_PERPETUAL: Move(s, 0, -1, P_FindLowestFloorSurrounding(s) + a->c * FRACUNIT, P_FindHighestFloorSurrounding(s) > f ? P_FindHighestFloorSurrounding(s) : f, a->a, a->b, MV_FOREVER, sfx_pstart); break;
      case A_LIGHT: s->lightlevel = (short)(a->a < 0 ? 0 : a->a > 255 ? 255 : a->a); break;
      default: break;
    }
  }
  return 0;
}
static int Run(int r, mobj_t *m, int side) {
  int did = 0;
  while (run[r].left > 0) {
    const action_t_ *a = &acts[run[r].next++];
    run[r].left--;
    int k = Act(a, run[r].line, m, side, r, &did);
    if (k == 1) return 1;
    if (k == 2) break;
  }
  run[r].active = 0;
  return did;
}
static int HasKey(const player_t *p, int lock) { /* numbers from the game's LOCKDEFS; either kind of key will do */
  const boolean *c = p->cards;
  return lock == 129 ? c[it_redcard] || c[it_redskull] : lock == 130 ? c[it_bluecard] || c[it_blueskull] : lock == 131 ? c[it_yellowcard] || c[it_yellowskull] : 1;
}
int SV_Trigger(line_t *l, int side, mobj_t *m, int how) {
  xline_t *x = &xl[l - lines];
  if (!(x->when & how) || !x->count || (m->flags & MF_MISSILE)) return 0;
  if (!m->player && !(x->when & XT_MONSTER)) return 0;
  if (how == XT_USE && side && !(x->when & XT_USEBACK)) return 0;
  if (x->lock && (!m->player || !HasKey(m->player, x->lock))) {
    if (m->player) { m->player->message = x->lock == 129 ? DEH_String(PD_REDK) : x->lock == 130 ? DEH_String(PD_BLUEK) : DEH_String(PD_YELLOWK); S_StartSound(m, sfx_oof); }
    return 1;
  }
  int r = 0;
  while (r < NRUN && run[r].active) r++;
  if (r == NRUN) return 0;
  run[r].active = 1; run[r].next = (short)x->first; run[r].left = (short)x->count; run[r].wait = 0; run[r].movetag = 0; run[r].line = l;
  int did = Run(r, m, side);
  if (did && how != XT_CROSS) P_ChangeSwitchTexture(l, x->when & XT_REPEAT);
  if (did && !(x->when & XT_REPEAT)) l->special = 0;
  return 1;
}
/* ---- sliding doors: both leaves of a pair open together, wait, and close unless someone is in the way */
static void SlideBox(int i, int at, fixed_t b[4]) {
  fixed_t dx = leaf[i].sx * at * FRACUNIT, dy = leaf[i].sy * at * FRACUNIT;
  b[0] = leaf[i].x1 + dx; b[1] = leaf[i].y1 + dy; b[2] = leaf[i].x2 + dx; b[3] = leaf[i].y2 + dy;
}
static int InBox(const fixed_t b[4], fixed_t x, fixed_t y, fixed_t r) { return x + r > b[0] && x - r < b[2] && y + r > b[1] && y - r < b[3]; }
int SV_SlideBlocks(const mobj_t *m, fixed_t x, fixed_t y) {
  if (!cq_ext) return 0;
  for (int i = 0; i < nleaf; i++) {
    fixed_t b[4];
    SlideBox(i, slide[i].at, b);
    if (InBox(b, x, y, m->radius) && !InBox(b, m->x, m->y, m->radius)) return 1; /* whoever is in it may leave */
  }
  return 0;
}
int SV_SlideCuts(fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2) {
  if (!cq_ext) return 0;
  for (int i = 0; i < nleaf; i++) {
    fixed_t b[4];
    SlideBox(i, slide[i].at, b);
    double lo = 0, hi = 1, p[2] = {x1, y1}, d[2] = {(double)x2 - x1, (double)y2 - y1};
    int out = 0;
    for (int k = 0; k < 2; k++) {
      if (d[k] == 0) { out |= p[k] <= b[k] || p[k] >= b[k + 2]; continue; }
      double t0 = (b[k] - p[k]) / d[k], t1 = (b[k + 2] - p[k]) / d[k];
      if (t0 > t1) { double t = t0; t0 = t1; t1 = t; }
      if (t0 > lo) lo = t0;
      if (t1 < hi) hi = t1;
    }
    if (!out && lo < hi) return 1;
  }
  return 0;
}
static void SlideOpen(void) {
  for (int i = 0; i < nleaf; i++) {
    if (slide[i].dir != 1 && slide[i].at < leaf[i].dist && !i) S_StartSound(&slide[i].origin, sfx_doropn);
    slide[i].dir = 1; slide[i].wait = leaf[i].wait;
  }
}
int SV_SlideUse(mobj_t *m, fixed_t x2, fixed_t y2) {
  if (!cq_ext || !m->player || !SV_SlideCuts(m->x, m->y, x2, y2)) return 0;
  SlideOpen();
  return 1;
}
static void SlideTick(void) {
  int blocked = 0, closing = 0;
  for (int i = 0; i < nleaf; i++) {
    if (slide[i].dir > 0) {
      slide[i].at += leaf[i].speed;
      if (slide[i].at >= leaf[i].dist) { slide[i].at = leaf[i].dist; if (slide[i].wait-- <= 0) { slide[i].dir = -1; if (!i) S_StartSound(&slide[i].origin, sfx_dorcls); } }
    }
    closing |= slide[i].dir < 0;
  }
  if (closing) {
    for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
      if (t->function.acp1 != (actionf_p1)P_MobjThinker || !(((mobj_t *)t)->flags & MF_SOLID)) continue;
      for (int i = 0; i < nleaf; i++) {
        fixed_t b[4];
        SlideBox(i, slide[i].at > leaf[i].speed ? slide[i].at - leaf[i].speed : 0, b);
        blocked |= InBox(b, ((mobj_t *)t)->x, ((mobj_t *)t)->y, ((mobj_t *)t)->radius);
      }
    }
    if (blocked) SlideOpen();
    else for (int i = 0; i < nleaf; i++) { slide[i].at -= leaf[i].speed; if (slide[i].at <= 0) slide[i].at = slide[i].dir = 0; }
  }
  for (int i = 0; i < 2; i++) sv_slide[i] = (uint8_t)(i < nleaf ? slide[i].at : 0);
}
static void CarryTick(void) {
  for (int i = 0; i < ncarry; i++)
    for (mobj_t *m = sectors[carry[i].sector].thinglist; m; m = m->snext) {
      if (m->z > m->floorz || m->flags & (MF_NOGRAVITY | MF_NOCLIP | MF_SPAWNCEILING)) continue;
      m->momx += carry[i].dx; m->momy += carry[i].dy;
    }
}
void SV_Died(mobj_t *m) {
  int d = m->cq_death, r = 0;
  if (!cq_ext || !d || d > ndeaths) return;
  m->cq_death = 0;
  while (r < NRUN && run[r].active) r++;
  if (r == NRUN) return;
  run[r].active = 1; run[r].next = (short)deaths[d - 1].first; run[r].left = (short)deaths[d - 1].count; run[r].wait = 0; run[r].movetag = 0; run[r].line = NULL;
  Run(r, NULL, 0);
}
void SV_ExtTick(void) {
  if (!cq_ext) return;
  SlideTick(); CarryTick();
  for (int i = 0; i < NRUN; i++) {
    if (run[i].active && run[i].wait > 0 && --run[i].wait == 0) Run(i, NULL, 0);
    else if (run[i].active && run[i].movetag && !Busy(run[i].movetag)) { run[i].movetag = 0; Run(i, NULL, 0); }
    if (restore[i].active && !Busy(restore[i].tag)) { SetTexture(restore[i].id, 0, 0, restore[i].tex); restore[i].active = 0; }
  }
}
