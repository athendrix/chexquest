/* The services the Doom simulation expects, on top of Valhalla: memory, WAD
 * lumps, texture names. Headless; all state is in linear memory (rollback). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "valhalla.h"
#include "doomstat.h"
#include "i_system.h"
#include "m_argv.h"
#include "r_state.h"
#include "w_wad.h"
#include "z_zone.h"
#include "sv.h"

void I_Error(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  vh_log_n(buf, strlen(buf));
  abort();
}

/* ---- memory: one arena, emptied per level. Freed blocks go to a list per
 * size so level-long games don't grow. */
typedef struct block_s { struct block_s *next; uint32_t cls, pad[2]; } block_t; /* 16 bytes */
_Static_assert(sizeof(block_t) == 16, "block header");
#define ARENA_BYTES (3 << 20) /* measured: see README; every byte is snapshotted for rollback */
static _Alignas(16) uint8_t arena[ARENA_BYTES];
static uint32_t arena_used, arena_level;
static block_t *freelist[64];

#ifdef CQ_NATIVE_TEST /* tests/: real allocations, so the address sanitizer sees misuse */
static struct nblock { struct nblock *next, *prev; int level; } blocks = {&blocks, &blocks, 0};
static void FreeBlock(struct nblock *b) { b->prev->next = b->next; b->next->prev = b->prev; free(b); }
void *Z_Malloc(int size, int tag, void *user) {
  if (size < 0 || size > ARENA_BYTES) I_Error("Z_Malloc: bad size %d", size);
  if (tag < PU_LEVEL && arena_level) I_Error("Z_Malloc: static allocation during a level");
  struct nblock *b = calloc(1, sizeof *b + (size_t)size);
  b->level = arena_level != 0; b->next = blocks.next; b->prev = &blocks; b->next->prev = b; blocks.next = b;
  if (user) *(void **)user = b + 1;
  return b + 1;
}
void Z_Free(void *p) { FreeBlock((struct nblock *)p - 1); }
static void FreeAll(int level_only) {
  for (struct nblock *b = blocks.next, *n; b != &blocks; b = n) { n = b->next; if (b->level || !level_only) FreeBlock(b); }
}
void SV_LevelArena(void) { FreeAll(1); arena_level = 1; }
void SV_ArenaReset(void) { FreeAll(0); arena_level = 0; }
#else
void *Z_Malloc(int size, int tag, void *user) {
  if (size < 0 || size > ARENA_BYTES) I_Error("Z_Malloc: bad size %d", size);
  uint32_t n = ((uint32_t)size + 15) & ~15u, cls = n / 16;
  if (tag < PU_LEVEL && arena_level) I_Error("Z_Malloc: static allocation during a level");
  block_t *b;
  if (cls < 64 && freelist[cls]) {
    b = freelist[cls];
    freelist[cls] = b->next;
  } else {
    if (arena_used + n + sizeof *b > ARENA_BYTES) I_Error("Z_Malloc: out of memory (%d)", size);
    b = (block_t *)(arena + arena_used);
    arena_used += n + sizeof *b;
  }
  b->cls = cls;
  b->next = NULL;
  memset(b + 1, 0, n);
  if (user) *(void **)user = b + 1;
  return b + 1;
}
void Z_Free(void *p) {
  block_t *b = (block_t *)p - 1;
  if (b->cls < 64) { b->next = freelist[b->cls]; freelist[b->cls] = b; }
}
void SV_LevelArena(void) { /* everything allocated from here on dies with the level */
  if (!arena_level) arena_level = arena_used ? arena_used : 16;
  arena_used = arena_level;
  memset(freelist, 0, sizeof freelist);
}
void SV_ArenaReset(void) { arena_used = arena_level = 0; memset(freelist, 0, sizeof freelist); }
#endif
void Z_FreeTags(int lo, int hi) { (void)lo; (void)hi; SV_LevelArena(); }
void Z_CheckHeap(void) {}
void Z_ChangeTag2(void *p, int tag, const char *f, int l) { (void)p; (void)tag; (void)f; (void)l; }

/* ---- WAD: the directory is in memory, lumps are read from the ROM */
typedef struct { int32_t pos, size; char name[8]; } dirent_t;
static dirent_t *dir;
unsigned int numlumps;
static char wadpath[32];

void SV_OpenWad(const char *path) {
  int32_t h[3];
  snprintf(wadpath, sizeof wadpath, "%s", path);
  if (vh_asset_read_at(path, 0, h, 12) != 12) I_Error("missing %s", path);
  if (h[1] <= 0 || h[1] > 65535) I_Error("bad directory in %s", path);
  numlumps = h[1];
  dir = Z_Malloc(numlumps * (int)sizeof *dir, PU_STATIC, 0);
  if (vh_asset_read_at(path, h[2], dir, numlumps * sizeof *dir) != (int64_t)(numlumps * sizeof *dir))
    I_Error("short directory in %s", path);
}
/* Each level is a file of its own: big files are slow to read a piece of. Its lumps are numbered from LV. */
enum { LV = 1 << 17, MAXLV = 32 };
static dirent_t lvdir[MAXLV];
static int nlv;
static char lvpath[32];
void SV_OpenLevel(const char *path) {
  int32_t h[3];
  snprintf(lvpath, sizeof lvpath, "%s", path);
  nlv = 0;
  if (vh_asset_read_at(path, 0, h, 12) != 12) I_Error("missing %s", path);
  if (h[1] <= 0 || h[1] > MAXLV || vh_asset_read_at(path, h[2], lvdir, h[1] * sizeof *lvdir) != (int64_t)(h[1] * sizeof *lvdir)) I_Error("bad directory in %s", path);
  nlv = h[1];
}
static const dirent_t *Entry(lumpindex_t l) {
  if (l >= LV && l < LV + nlv) return &lvdir[l - LV];
  if (l < 0 || (unsigned)l >= numlumps) I_Error("lump %d out of range", l);
  return &dir[l];
}
lumpindex_t W_CheckNumForName(const char *name) {
  for (int i = (int)numlumps - 1; i >= 0; i--)
    if (!strncasecmp(dir[i].name, name, 8)) return i;
  return -1;
}
lumpindex_t W_GetNumForName(const char *name) {
  for (int k = 0; k < nlv; k++) if (!strncasecmp(lvdir[k].name, name, 8)) return LV + k;
  int i = W_CheckNumForName(name);
  if (i < 0) I_Error("no lump %.8s in %s", name, wadpath);
  return i;
}
int W_LumpLength(lumpindex_t l) {
  return Entry(l)->size;
}
void W_ReadLump(lumpindex_t l, void *dst) {
  int n = W_LumpLength(l);
  if (n && vh_asset_read_at(l >= LV ? lvpath : wadpath, Entry(l)->pos, dst, n) != n) I_Error("cannot read lump %d", l);
}
/* A lump in the unused end of the arena, good until the next call. One read each: the
 * console checks a whole chunk of the ROM per read, so many small ones are slow. */
const void *W_Borrow(lumpindex_t l) {
  int n = W_LumpLength(l);
#ifdef CQ_NATIVE_TEST
  static uint8_t *b;
  free(b); b = malloc((size_t)n + 1);
#else
  if (n > ARENA_BYTES - (64 << 10) || arena_used > (uint32_t)(ARENA_BYTES - (64 << 10) - n)) I_Error("no room to read lump %d", l);
  uint8_t *b = arena + ((ARENA_BYTES - n) & ~15);
#endif
  W_ReadLump(l, b);
  return b;
}
void *W_CacheLumpNum(lumpindex_t l, int tag) {
  void *p = Z_Malloc(W_LumpLength(l), arena_level ? PU_LEVEL : tag, 0);
  W_ReadLump(l, p);
  return p;
}
void *W_CacheLumpName(const char *n, int tag) { return W_CacheLumpNum(W_GetNumForName(n), tag); }
void W_ReleaseLumpNum(lumpindex_t l) { (void)l; }
void W_Reload(void) {}
static lumpinfo_t *nolump;
lumpinfo_t **lumpinfo = &nolump; /* only P_SetupLevel's maplumpinfo looks: see sv_setup */

/* ---- texture and flat numbers: names and heights only */
int numtextures, firstflat, numflats, skyflatnum;
fixed_t *textureheight;
int *texturetranslation, *flattranslation;
static char (*texname)[8];

static void HashNames(void);
void SV_LoadTextures(void) {
  int total = 0, at = 1; /* 0 = "-", no texture, as in Doom's use of texture 0 */
  int l[2] = {W_GetNumForName("TEXTURE1"), W_CheckNumForName("TEXTURE2")};
  int32_t *t[2] = {0, 0};
  for (int k = 0; k < 2; k++)
    if (l[k] >= 0) { t[k] = W_CacheLumpNum(l[k], PU_STATIC); total += t[k][0]; }
  numtextures = total;
  texname = Z_Malloc(total * 8, PU_STATIC, 0);
  textureheight = Z_Malloc(total * 4, PU_STATIC, 0);
  texturetranslation = Z_Malloc((total + 1) * 4, PU_STATIC, 0);
  at = 0;
  for (int k = 0; k < 2; k++)
    for (int i = 0; t[k] && i < t[k][0]; i++, at++) {
      const uint8_t *m = (const uint8_t *)t[k] + t[k][1 + i];
      memcpy(texname[at], m, 8);
      int16_t h;
      memcpy(&h, m + 14, 2);
      textureheight[at] = h << FRACBITS;
      texturetranslation[at] = at;
    }
  firstflat = W_GetNumForName("F_START") + 1;
  numflats = W_GetNumForName("F_END") - firstflat;
  flattranslation = Z_Malloc((numflats + 1) * 4, PU_STATIC, 0);
  for (int i = 0; i < numflats; i++) flattranslation[i] = i;
  HashNames();
  skyflatnum = R_FlatNumForName("F_SKY1");
}
/* names are looked up thousands of times per level: chains by hash, first entry wins as in Doom */
enum { NHASH = 512 };
static short texhead[NHASH], flathead[NHASH], *texnext, *flatnext;
static unsigned Hash(const char *n) {
  unsigned h = 0;
  for (int i = 0; i < 8 && n[i]; i++) h = h * 31 + (unsigned)(n[i] >= 'a' && n[i] <= 'z' ? n[i] - 32 : n[i]);
  return h % NHASH;
}
static void HashNames(void) {
  memset(texhead, -1, sizeof texhead); memset(flathead, -1, sizeof flathead);
  texnext = Z_Malloc((numtextures + 1) * 2, PU_STATIC, 0); flatnext = Z_Malloc((numflats + 1) * 2, PU_STATIC, 0);
  if (numtextures > 32767 || numflats > 32767) I_Error("too many pictures");
  for (int i = numtextures - 1; i >= 0; i--) { unsigned h = Hash(texname[i]); texnext[i] = texhead[h]; texhead[h] = (short)i; }
  for (int i = numflats - 1; i >= 0; i--) { unsigned h = Hash(dir[firstflat + i].name); flatnext[i] = flathead[h]; flathead[h] = (short)i; }
}
int R_CheckTextureNumForName(const char *name) {
  if (name[0] == '-') return 0;
  for (int i = texhead[Hash(name)]; i >= 0; i = texnext[i])
    if (!strncasecmp(texname[i], name, 8)) return i;
  return -1;
}
int R_TextureNumForName(const char *name) {
  int i = R_CheckTextureNumForName(name);
  if (i < 0) { printf("no texture %.8s\n", name); return 0; }
  return i;
}
int R_FlatNumForName(const char *name) {
  for (int i = flathead[Hash(name)]; i >= 0; i = flatnext[i])
    if (!strncasecmp(dir[firstflat + i].name, name, 8)) return i;
  I_Error("no flat %.8s", name);
}
void R_PrecacheLevel(void) {}
void R_InitSprites(const char **n) { (void)n; }

int M_CheckParmWithArgs(const char *c, int n) { (void)c; (void)n; return 0; }
boolean I_GetMemoryValue(unsigned int o, void *v, int size) { (void)o; memset(v, 0, size); return true; }
void I_Tactile(int a, int b, int c) { (void)a; (void)b; (void)c; }

/* values Chocolate Doom takes from DeHackEd or r_main.c */
int validcount = 1;
int deh_max_health = 200, deh_max_armor = 200, deh_green_armor_class = 1, deh_blue_armor_class = 2;
int deh_max_soulsphere = 200, deh_soulsphere_health = 100, deh_megasphere_health = 200;
int deh_bfg_cells_per_shot = 40, deh_species_infighting = 0;
boolean M_StrToInt(const char *s, int *r) { *r = atoi(s); return true; }
int M_CheckParm(const char *c) { (void)c; return 0; }
