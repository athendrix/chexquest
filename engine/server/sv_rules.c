/* Rule tables read from the player's own CHEX.EXE by tools/build_data.py. Only
 * numbers are taken; the action functions stay the engine's. Checked, because
 * the file decides array indices. */
#include <stdio.h>
#include <string.h>
#include "valhalla.h"
#include "d_englsh.h"
#include "info.h"
#include "i_system.h"
#include "sounds.h"
#include "doomstat.h"
#include "m_random.h"
#include "p_local.h"
#include "s_sound.h"
#include "sv.h"
#include "sv_ext.h"
#include "r_data.h"

enum { MOBJ_INTS = 23 };
_Static_assert(sizeof(mobjinfo_t) == MOBJ_INTS * 4, "mobjinfo layout");
static struct { int32_t magic, nstates, nmobjs, state[NUMSTATES][6], mobj[NUMMOBJTYPES][MOBJ_INTS]; } r;

static const uint8_t is_state[] = {1, 3, 7, 10, 11, 12, 13, 22}, is_sound[] = {4, 6, 9, 14, 20};

void SV_LoadRules(void) {
  if (vh_asset_read("server/rules.bin", &r, sizeof r) != (int)sizeof r || r.magic != 0x31525143 || r.nstates != NUMSTATES || r.nmobjs != NUMMOBJTYPES)
    I_Error("server/rules.bin is missing or does not match this engine");
  for (int i = 0; i < NUMSTATES; i++) {
    const int32_t *s = r.state[i];
    if (s[0] < 0 || s[0] >= NUMSPRITES || s[3] < 0 || s[3] >= NUMSTATES) I_Error("rules.bin: bad state %d", i);
    states[i].sprite = s[0]; states[i].frame = s[1]; states[i].tics = s[2];
    states[i].nextstate = s[3]; states[i].misc1 = s[4]; states[i].misc2 = s[5];
  }
  for (int i = 0; i < NUMMOBJTYPES; i++) {
    const int32_t *m = r.mobj[i];
    for (unsigned k = 0; k < sizeof is_state; k++) if (m[is_state[k]] < 0 || m[is_state[k]] >= NUMSTATES) I_Error("rules.bin: bad thing %d", i);
    for (unsigned k = 0; k < sizeof is_sound; k++) if (m[is_sound[k]] < 0 || m[is_sound[k]] >= NUMSFX) I_Error("rules.bin: bad sound %d", i);
    __builtin_memcpy(&mobjinfo[i], m, sizeof mobjinfo[i]);
  }
}

/* ---- one game's own things (tools/decorate.py), kept after the engine's. They
 * are looked up first, so a game can also replace one of the engine's. */
int cq_xstates, cq_xmobjs;

int SV_ThingType(int num) {
  for (int i = NUMMOBJTYPES; i < NUMMOBJTYPES + cq_xmobjs; i++) if (mobjinfo[i].doomednum == num) return i;
  for (int i = 0; i < NUMMOBJTYPES; i++) if (mobjinfo[i].doomednum == num) return i;
  return -1;
}
int SV_Kind(int type) {
  if (type < NUMMOBJTYPES) return type;
  switch (mobjinfo[type].doomednum) { case 7: return MT_SPIDER; case 16: return MT_CYBORG; case 3006: return MT_SKULL; }
  return type;
}

/* attacks described by numbers: misc1 is the missile, misc2 dice (low, high, times) */
static int Dice(const mobj_t *a) {
  int m = a->state->misc2, lo = m & 255, hi = m >> 8 & 255, times = m >> 16 & 255;
  return (lo + P_Random() % (hi - lo + 1)) * times;
}
void A_FaceTarget(mobj_t *);
boolean P_CheckMeleeRange(mobj_t *);
static int Swing(mobj_t *a) {
  if (!P_CheckMeleeRange(a)) return 0;
  S_StartSound(a, sfx_claw);
  P_DamageMobj(a->target, a, a, Dice(a));
  return 1;
}
static void X_Melee(mobj_t *a) { if (a->target) { A_FaceTarget(a); Swing(a); } }
static void X_Missile(mobj_t *a) { if (a->target) { A_FaceTarget(a); P_SpawnMissile(a, a->target, a->state->misc1); } }
static void X_Combo(mobj_t *a) { if (a->target) { A_FaceTarget(a); if (!Swing(a)) P_SpawnMissile(a, a->target, a->state->misc1); } }

/* a creature as big as a wall is drawn by the wall: misc1 picture, misc2 line id */
static void X_Wall(mobj_t *a) { for (int back = 0; back < 2; back++) SV_SetLineTexture(a->state->misc2, back, 1, a->state->misc1); }

void A_Look(mobj_t *); void A_Chase(mobj_t *); void A_Pain(mobj_t *); void A_Scream(mobj_t *); void A_XScream(mobj_t *); void A_Fall(mobj_t *);
void A_Explode(mobj_t *); void A_SkullAttack(mobj_t *); void A_Hoof(mobj_t *); void A_Metal(mobj_t *); void A_SpidRefire(mobj_t *);
/* same order as ACTIONS in tools/decorate.py */
static void (*const actions[])(mobj_t *) = {0, A_Look, A_Chase, A_FaceTarget, A_Pain, A_Scream, A_XScream, A_Fall, A_Explode, A_SkullAttack, A_Hoof, A_Metal, A_SpidRefire, X_Melee, X_Combo, X_Missile, X_Wall};
enum { A_WALL = 16 };

void SV_LoadExtra(int game) {
  static struct { char magic[4]; int32_t nstates, nmobjs, nsprites, nnames, data[XSTATES * 7 + XMOBJS * MOBJ_INTS + 2 * 64]; } x;
  char path[32];
  cq_xstates = cq_xmobjs = 0;
  snprintf(path, sizeof path, "server/cq%d.rul", game);
  if (vh_asset_size(path) <= 0) return;
  int n = (int)vh_asset_read(path, &x, sizeof x);
  if (n < 20 || memcmp(x.magic, "CQR2", 4) || x.nnames < 0 || x.nnames > 64 || x.nstates < 0 || x.nstates > XSTATES || x.nmobjs < 0 || x.nmobjs > XMOBJS || x.nsprites < NUMSPRITES || x.nsprites > NUMSPRITES + XSPRITES
      || n != 20 + x.nstates * 28 + x.nmobjs * MOBJ_INTS * 4 + x.nnames * 8) I_Error("%s does not match this engine", path);
  int total = NUMSTATES + x.nstates;
  const int32_t *s = x.data;
  const char *names = (const char *)(x.data + x.nstates * 7 + x.nmobjs * MOBJ_INTS);
  for (int i = 0; i < x.nstates; i++, s += 7) {
    int lo = s[5] & 255, hi = s[5] >> 8 & 255, wall = s[6] == A_WALL;
    if (s[0] < 0 || s[0] >= x.nsprites || s[3] < 0 || s[3] >= total || s[4] < 0 || s[4] >= (wall ? x.nnames : NUMMOBJTYPES) || s[6] < 0 || s[6] >= (int)(sizeof actions / sizeof *actions) || (!wall && lo > hi)) I_Error("%s: bad state %d", path, i);
    states[NUMSTATES + i] = (state_t){.sprite = s[0], .frame = s[1], .tics = s[2], .action = {.acp1 = (actionf_p1)actions[s[6]]}, .nextstate = s[3], .misc1 = wall ? R_CheckTextureNumForName(names + 8 * s[4]) : s[4], .misc2 = s[5]};
    if (states[NUMSTATES + i].misc1 < 0) states[NUMSTATES + i].misc1 = 0;
  }
  for (int i = 0; i < x.nmobjs; i++, s += MOBJ_INTS) {
    for (unsigned k = 0; k < sizeof is_state; k++) if (s[is_state[k]] < 0 || s[is_state[k]] >= total) I_Error("%s: bad thing %d", path, i);
    for (unsigned k = 0; k < sizeof is_sound; k++) if (s[is_sound[k]] < 0 || s[is_sound[k]] >= NUMSFX) I_Error("%s: bad sound %d", path, i);
    memcpy(&mobjinfo[NUMMOBJTYPES + i], s, MOBJ_INTS * 4);
  }
  cq_xstates = x.nstates; cq_xmobjs = x.nmobjs;
}

/* In the order the executable stores them: the order of first use in p_doors.c
 * and p_inter.c. tools/build_data.py writes server/text.bin the same way. */
static const char *const doomtext[] = {
  PD_BLUEO, PD_REDO, PD_YELLOWO, PD_BLUEK, PD_YELLOWK, PD_REDK,
  GOTARMOR, GOTMEGA, GOTHTHBONUS, GOTARMBONUS, GOTSUPER, GOTMSPHERE, GOTBLUECARD, GOTYELWCARD, GOTREDCARD,
  GOTSTIM, GOTMEDINEED, GOTMEDIKIT, GOTINVUL, GOTBERSERK, GOTINVIS, GOTSUIT, GOTMAP, GOTVISOR,
  GOTCLIP, GOTCLIPBOX, GOTROCKET, GOTROCKBOX, GOTCELL, GOTCELLBOX, GOTSHELLS, GOTSHELLBOX, GOTBACKPACK,
  GOTBFG9000, GOTCHAINGUN, GOTCHAINSAW, GOTLAUNCHER, GOTPLASMA, GOTSHOTGUN, GOTSHOTGUN2,
};
enum { NTEXT = sizeof doomtext / sizeof *doomtext };
static char text[NTEXT][64];
void SV_LoadText(void) {
  if (vh_asset_read("server/text.bin", text, sizeof text) != (int)sizeof text) I_Error("server/text.bin is missing");
  for (int i = 0; i < NTEXT; i++) text[i][63] = 0;
}
const char *SV_Text(const char *d) {
  if (!strcmp(d, GOTBLUESKUL)) d = GOTBLUECARD; /* one text for both kinds of key */
  else if (!strcmp(d, GOTYELWSKUL)) d = GOTYELWCARD;
  else if (!strcmp(d, GOTREDSKULL)) d = GOTREDCARD;
  for (int i = 0; i < NTEXT; i++) if (!strcmp(d, doomtext[i])) return text[i];
  return d;
}
