/* Chex Quest server: runs the simulation for up to four co-op players and
 * publishes each seat's view. Replicated with rollback, so everything here is
 * a function of the commands. Game flow follows Chocolate Doom's g_game.c (GPL-2.0-or-later). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "valhalla.h"
#include "doomdef.h"
#include "doomstat.h"
#include "g_game.h"
#include "i_system.h"
#include "m_random.h"
#include "p_local.h"
#include "p_setup.h"
#include "p_tick.h"
#include "r_state.h"
#include "s_sound.h"
#include "sounds.h"
#include "w_wad.h"
#include "z_zone.h"
#include "sv.h"
#include "sv_ext.h"
#include "../shared.h"

void P_SpawnPlayer(mapthing_t *mthing);

/* ---- globals the simulation reads */
GameMode_t gamemode = retail;
GameMission_t gamemission = pack_chex;
GameVersion_t gameversion = exe_chex;
skill_t gameskill = sk_easy;
int gameepisode = 1, gamemap = 1, gametic, deathmatch, timelimit, consoleplayer = -1, displayplayer;
boolean netgame, nomonsters, respawnmonsters, paused, menuactive, demoplayback, automapactive, precache, respawnparm, fastparm;
player_t players[MAXPLAYERS];
boolean playeringame[MAXPLAYERS];
wbstartstruct_t wminfo;
int totalkills, totalitems, totalsecret, bodyqueslot;
gameaction_t gameaction;
gamestate_t gamestate = GS_DEMOSCREEN;
char **myargv;
int myargc;
#define BODYQUESIZE 32
static mobj_t *bodyque[BODYQUESIZE];

static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- session state */
static int state = CQS_TITLE, game = -1, generation, title_ticks;
static int pitch[MAXPLAYERS], accept[MAXPLAYERS], heldbuttons[MAXPLAYERS];
static char message[MAXPLAYERS][64];
static int message_tics[MAXPLAYERS];
int cq_friendly_fire;
static int keep_gear = 1;
static player_t levelstart[MAXPLAYERS]; /* what everyone carried in, for starting a level again */

fixed_t SV_Pitch(const player_t *p) { return finetangent[FINEANGLES / 4 + (pitch[p - players] >> 3)]; }

/* Doom keeps plain pointers to things that may be removed (a barrel, a player who
 * leaves). P_RemoveMobj calls this so none outlives the memory. */
void SV_Forget(mobj_t *gone) {
  for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
    if (t->function.acp1 != (actionf_p1)P_MobjThinker) continue;
    mobj_t *m = (mobj_t *)t;
    if (m->target == gone) m->target = NULL;
    if (m->tracer == gone) m->tracer = NULL;
  }
  for (int i = 0; i < numsectors; i++) if (sectors[i].soundtarget == gone) sectors[i].soundtarget = NULL;
  for (int i = 0; i < MAXPLAYERS; i++) if (players[i].attacker == gone) players[i].attacker = NULL;
}

/* ---- sounds: the last few, numbered, so a client that skips a view misses none */
enum { NSOUNDS = 48 };
static cq_sound sounds_[NSOUNDS];
static uint32_t sound_seq;
void S_StartSound(void *origin, int sfx) {
  cq_sound *s = &sounds_[sound_seq % NSOUNDS];
  memset(s, 0, sizeof *s);
  s->seq = ++sound_seq;
  s->sfx = (uint16_t)sfx;
  if (origin) { /* mobj_t and degenmobj_t both start with a thinker and x, y, z */
    s->x = ((degenmobj_t *)origin)->x;
    s->y = ((degenmobj_t *)origin)->y;
  } else s->global = 1;
}
void S_StopSound(mobj_t *m) { (void)m; }
void S_Start(void) {}
void HU_Start(void) {}
void ST_Start(void) {}
void AM_Stop(void) {}

/* ---- geometry lookups (r_main.c) */
int R_PointOnSide(fixed_t x, fixed_t y, node_t *n) {
  if (!n->dx) return x <= n->x ? n->dy > 0 : n->dy < 0;
  if (!n->dy) return y <= n->y ? n->dx < 0 : n->dx > 0;
  fixed_t dx = x - n->x, dy = y - n->y;
  if ((n->dy ^ n->dx ^ dx ^ dy) & 0x80000000) return ((n->dy ^ dx) & 0x80000000) != 0;
  return FixedMul(dy, n->dx >> FRACBITS) >= FixedMul(n->dy >> FRACBITS, dx);
}
subsector_t *R_PointInSubsector(fixed_t x, fixed_t y) {
  if (!numnodes) return subsectors;
  int n = numnodes - 1;
  while (!(n & NF_SUBSECTOR)) n = nodes[n].children[R_PointOnSide(x, y, &nodes[n])];
  return &subsectors[n & ~NF_SUBSECTOR];
}
angle_t R_PointToAngle2(fixed_t x1, fixed_t y1, fixed_t x2, fixed_t y2) {
  fixed_t x = x2 - x1, y = y2 - y1;
  if (!x && !y) return 0;
  if (x >= 0) {
    if (y >= 0) return x > y ? tantoangle[SlopeDiv(y, x)] : ANG90 - 1 - tantoangle[SlopeDiv(x, y)];
    y = -y;
    return x > y ? 0u - tantoangle[SlopeDiv(y, x)] : ANG270 + tantoangle[SlopeDiv(x, y)];
  }
  x = -x;
  if (y >= 0) return x > y ? ANG180 - 1 - tantoangle[SlopeDiv(y, x)] : ANG90 + tantoangle[SlopeDiv(x, y)];
  y = -y;
  return x > y ? ANG180 + tantoangle[SlopeDiv(y, x)] : ANG270 - 1 - tantoangle[SlopeDiv(x, y)];
}

/* ---- players */
void G_PlayerReborn(int n) {
  player_t *p = &players[n];
  player_t old = *p;
  memset(p, 0, sizeof *p);
  p->killcount = old.killcount; p->itemcount = old.itemcount; p->secretcount = old.secretcount;
  p->usedown = p->attackdown = true;
  p->playerstate = PST_LIVE;
  p->health = 100;
  p->readyweapon = p->pendingweapon = wp_pistol;
  p->weaponowned[wp_fist] = p->weaponowned[wp_pistol] = true;
  p->ammo[am_clip] = 50;
  for (int i = 0; i < NUMAMMO; i++) p->maxammo[i] = maxammo[i];
  if (keep_gear && netgame && old.playerstate == PST_REBORN) { /* family co-op: nobody loses progress */
    memcpy(p->cards, old.cards, sizeof p->cards);
    memcpy(p->weaponowned, old.weaponowned, sizeof p->weaponowned);
    memcpy(p->maxammo, old.maxammo, sizeof p->maxammo);
    p->backpack = old.backpack;
    for (int i = 0; i < NUMAMMO; i++) if (old.ammo[i] > p->ammo[i]) p->ammo[i] = old.ammo[i];
  }
}
void G_DeathMatchSpawnPlayer(int n) { I_Error("no deathmatch (player %d)", n); }
static mapthing_t *StartFor(int n) { return playerstartsingame[n] ? &playerstarts[n] : &playerstarts[0]; }
static void Spawn(int n) {
  mapthing_t t = *StartFor(n);
  t.type = (short)(n + 1);
  if (players[n].mo) { /* leave the old body where it fell, up to a limit */
    if (bodyqueslot >= BODYQUESIZE) P_RemoveMobj(bodyque[bodyqueslot % BODYQUESIZE]);
    bodyque[bodyqueslot++ % BODYQUESIZE] = players[n].mo;
    players[n].mo->player = NULL;
    players[n].mo->flags &= ~(MF_SOLID | MF_SHOOTABLE);
  }
  pitch[n] = 0;
  P_SpawnPlayer(&t);
  if (generation && leveltime > 1) S_StartSound(players[n].mo, sfx_telept);
}

/* ---- levels */
void G_ExitLevel(void) { if (gameaction == ga_nothing) gameaction = ga_completed; }
static int secretexit;
void G_SecretExitLevel(void) { G_ExitLevel(); secretexit = 1; }

typedef struct { fixed_t floor, ceiling; short floorpic, ceilingpic, light; } sector0_t;
typedef struct { short top, bottom, mid; } side0_t;
static cq_levels levels;
static int level = 1; /* 1.. in play order; gameepisode and gamemap are Doom's own names for it */
static sector0_t *sector0;
static side0_t *side0;

static void LoadLevel(void) {
  netgame = 0;
  for (int i = 0, n = 0; i < MAXPLAYERS; i++) {
    n += playeringame[i];
    if (n > 1) netgame = 1;
    players[i].mo = NULL;
    if (players[i].playerstate == PST_DEAD) players[i].playerstate = PST_REBORN;
    message_tics[i] = accept[i] = 0;
  }
  memset(playerstartsingame, 0, sizeof playerstartsingame);
  bodyqueslot = 0;
  generation++;
  gameepisode = levels.level[level - 1].episode; gamemap = levels.level[level - 1].map;
  secretexit = 0;
  char path[32];
  snprintf(path, sizeof path, "server/cq%d_%d.wad", game + 1, level);
  SV_OpenLevel(path);
  P_SetupLevel(gameepisode, gamemap, 0, gameskill);
  if (!playerstartsingame[0]) I_Error("level %d has no player start", gamemap);
  for (int i = 0; i < MAXPLAYERS; i++) { levelstart[i] = players[i]; if (playeringame[i]) Spawn(i); }
  sector0 = Z_Malloc(numsectors * (int)sizeof *sector0, PU_LEVEL, 0);
  side0 = Z_Malloc(numsides * (int)sizeof *side0, PU_LEVEL, 0);
  for (int i = 0; i < numsectors; i++)
    sector0[i] = (sector0_t){sectors[i].floorheight, sectors[i].ceilingheight, sectors[i].floorpic, sectors[i].ceilingpic, sectors[i].lightlevel};
  for (int i = 0; i < numsides; i++) side0[i] = (side0_t){sides[i].toptexture, sides[i].bottomtexture, sides[i].midtexture};
  state = CQS_LEVEL;
  gamestate = GS_LEVEL;
  gameaction = ga_nothing;
}
static void RestartLevel(void) {
  for (int i = 0; i < MAXPLAYERS; i++) {
    players[i] = levelstart[i];
    players[i].health = 100;
    players[i].playerstate = PST_LIVE;
    players[i].killcount = players[i].itemcount = players[i].secretcount = 0;
    if (!keep_gear || !players[i].weaponowned[wp_pistol]) { memset(&players[i], 0, sizeof players[i]); G_PlayerReborn(i); }
  }
  LoadLevel();
}
static int HaveGame(int g) {
  char path[32];
  snprintf(path, sizeof path, "server/cq%d.wad", g + 1);
  return g < CQ_GAMES && vh_asset_size(path) > 0;
}
enum { BONUS = 3 }; /* only ever started from the title: a grown-up should look through it first */
static int NextGame(void) { int g = game + 1; while (g < BONUS && !HaveGame(g)) g++; return g < BONUS ? g : CQ_GAMES; }
static void StartGame(int g, int start, int skill) {
  char path[32];
  snprintf(path, sizeof path, "server/cq%d.wad", g + 1);
  if (!HaveGame(g)) return;
  if (g != game) {
    SV_ArenaReset();
    SV_OpenWad(path);
    SV_LoadTextures();
    P_InitSwitchList();
    P_InitPicAnims();
    SV_LoadExtra(g + 1);
    snprintf(path, sizeof path, "server/cq%d.lev", g + 1);
    memset(&levels, 0, sizeof levels);
    int n = (int)vh_asset_read(path, &levels, sizeof levels);
    if (n < 8 || memcmp(levels.magic, "CQL1", 4) || !levels.count || levels.count > CQ_LEVELS || n != 8 + levels.count * (int)sizeof(cq_level)) I_Error("bad level list");
    for (int i = 0; i < levels.count; i++)
      if (levels.level[i].next > levels.count || levels.level[i].secret > levels.count || levels.level[i].episode > 9 || levels.level[i].map > 9) I_Error("bad level list");
    game = g;
  }
  gameskill = (skill_t)skill;
  respawnmonsters = false;
  level = start > levels.count ? 1 : start;
  M_ClearRandom();
  for (int i = 0; i < MAXPLAYERS; i++) { memset(&players[i], 0, sizeof players[i]); G_PlayerReborn(i); }
  LoadLevel();
}
static void FinishLevel(void) {
  gameaction = ga_nothing;
  for (int i = 0; i < MAXPLAYERS; i++) {
    player_t *p = &players[i];
    memset(p->powers, 0, sizeof p->powers);
    memset(p->cards, 0, sizeof p->cards);
    p->extralight = p->fixedcolormap = p->damagecount = p->bonuscount = 0;
    accept[i] = 0;
  }
  state = CQS_INTERMISSION;
  title_ticks = 0;
}

/* ---- input */
static void BuildTiccmd(int n, const cq_cmd *c) {
  ticcmd_t *t = &players[n].cmd;
  int run = (c->buttons & CQB_RUN) != 0, pressed = c->buttons & ~heldbuttons[n];
  memset(t, 0, sizeof *t);
  /* Doom's own walk and run speeds, reached in proportion to the stick */
  t->forwardmove = (signed char)(Clamp(c->forward, -127, 127) * (run ? 50 : 25) / 127);
  t->sidemove = (signed char)(Clamp(c->side, -127, 127) * (run ? 40 : 24) / 127);
  t->angleturn = c->turn;
  pitch[n] = Clamp(pitch[n] + c->look, -8192, 8192); /* 45 degrees either way */
  if (c->buttons & CQB_FIRE) t->buttons |= BT_ATTACK;
  if (c->buttons & CQB_USE) t->buttons |= BT_USE;
  int want = -1;
  if (c->weapon >= 1 && c->weapon <= NUMWEAPONS && players[n].weaponowned[c->weapon - 1]) want = c->weapon - 1;
  else if (pressed & (CQB_NEXTWEAPON | CQB_PREVWEAPON)) {
    static const uint8_t order[] = {wp_fist, wp_chainsaw, wp_pistol, wp_shotgun, wp_chaingun, wp_missile, wp_plasma, wp_bfg};
    int cur = players[n].pendingweapon == wp_nochange ? players[n].readyweapon : players[n].pendingweapon, at = 0;
    int dir = pressed & CQB_NEXTWEAPON ? 1 : 7;
    for (int i = 0; i < 8; i++) if (order[i] == cur) at = i;
    for (int i = 0; i < 8; i++) {
      at = (at + dir) & 7;
      const player_t *p = &players[n];
      ammotype_t a = weaponinfo[order[at]].ammo;
      if (p->weaponowned[order[at]] && (a == am_noammo || p->ammo[a] > 0)) { want = order[at]; break; }
    }
  }
  /* set directly: Doom's 3-bit weapon field can't name the slots a wheel can */
  if (want >= 0 && players[n].playerstate == PST_LIVE && want != (int)players[n].readyweapon) players[n].pendingweapon = want;
}

/* ---- views */
static uint8_t viewbuf[CQ_VIEW_MAX];
static void Publish(void) {
  cq_view *v = (cq_view *)viewbuf;
  memset(v, 0, sizeof *v);
  v->state = (uint8_t)state; v->game = (uint8_t)(game < 0 ? 0 : game); v->level = (uint8_t)level; v->skill = (uint8_t)gameskill;
  v->paused = state == CQS_LEVEL && paused; v->next = levels.count ? (secretexit ? levels.level[level - 1].secret : levels.level[level - 1].next) : 0; v->more = v->next || HaveGame(NextGame());
  v->leveltime = (uint32_t)leveltime; v->sound_seq = sound_seq; v->generation = (uint32_t)generation;
  v->totalkills = (uint16_t)totalkills; v->totalitems = (uint16_t)totalitems; v->totalsecret = (uint16_t)totalsecret;
  v->slide[0] = sv_slide[0]; v->slide[1] = sv_slide[1];
  uint8_t *out = viewbuf + sizeof *v, *end = viewbuf + sizeof viewbuf;
  uint16_t self[MAXPLAYERS] = {0};
  if (game >= 0) {
    for (thinker_t *t = thinkercap.next; t != &thinkercap; t = t->next) {
      if (t->function.acp1 != (actionf_p1)P_MobjThinker) continue;
      mobj_t *m = (mobj_t *)t;
      if (m->player) self[m->player - players] = m->cq_id;
      if ((m->flags & MF_NOSECTOR) || out + sizeof(cq_mobj) > end - 32768) continue;
      cq_mobj o = {m->cq_id, (uint16_t)m->sprite, m->x, m->y, m->z, (uint16_t)(m->angle >> 16),
                   (uint8_t)((m->frame & 0x7f) | (m->frame & FF_FULLBRIGHT ? 0x80 : 0)), 0};
      if (m->flags & MF_SHADOW) o.flags |= CQM_SHADOW;
      o.flags |= (uint8_t)(((m->flags & MF_TRANSLATION) >> MF_TRANSSHIFT) << CQM_COLOR_SHIFT);
      if (m->player) o.flags |= CQM_PLAYER;
      else if ((m->flags & MF_COUNTKILL) && m->health > 0) o.flags |= CQM_TARGET;
      memcpy(out, &o, sizeof o); out += sizeof o; v->nmobjs++;
    }
    for (int i = 0; i < numsectors && out + sizeof(cq_sector) <= end; i++) {
      const sector_t *s = &sectors[i]; const sector0_t *z = &sector0[i];
      if (s->floorheight == z->floor && s->ceilingheight == z->ceiling && s->floorpic == z->floorpic && s->ceilingpic == z->ceilingpic && s->lightlevel == z->light) continue;
      cq_sector o = {(uint16_t)i, s->lightlevel, s->floorheight, s->ceilingheight, (uint16_t)s->floorpic, (uint16_t)s->ceilingpic};
      memcpy(out, &o, sizeof o); out += sizeof o; v->nsectors++;
    }
    for (int i = 0; i < numsides && out + sizeof(cq_side) <= end; i++) {
      const side_t *s = &sides[i]; const side0_t *z = &side0[i];
      if (s->toptexture == z->top && s->bottomtexture == z->bottom && s->midtexture == z->mid) continue;
      cq_side o = {(uint16_t)i, (uint16_t)s->toptexture, (uint16_t)s->bottomtexture, (uint16_t)s->midtexture};
      memcpy(out, &o, sizeof o); out += sizeof o; v->nsides++;
    }
    for (int i = 0; i < NSOUNDS && out + sizeof(cq_sound) <= end; i++) {
      if (!sounds_[i].seq || sounds_[i].seq + NSOUNDS <= sound_seq) continue;
      memcpy(out, &sounds_[i], sizeof sounds_[i]); out += sizeof sounds_[i]; v->nsounds++;
    }
    for (int i = 0; i < MAXPLAYERS; i++) {
      const player_t *p = &players[i];
      v->mates[i] = (cq_mate){(uint8_t)playeringame[i], (uint8_t)Clamp(p->health, 0, 255), (uint8_t)Clamp(p->armorpoints, 0, 255), (uint8_t)p->armortype,
                              (uint8_t)p->readyweapon, (uint8_t)p->playerstate, (uint16_t)p->killcount, (uint16_t)p->itemcount, (uint16_t)p->secretcount,
                              p->mo ? p->mo->x : 0, p->mo ? p->mo->y : 0, (uint8_t)accept[i], {0}};
    }
  }
  for (int n = 0; n < MAXPLAYERS; n++) {
    if (!vh_player_active(n)) continue;
    const player_t *p = &players[n];
    v->self = (uint8_t)n;
    if (game >= 0 && p->mo) {
      v->x = p->mo->x; v->y = p->mo->y; v->viewz = p->viewz; v->angle = p->mo->angle; v->pitch = (int16_t)pitch[n];
      v->health = (int16_t)p->health; v->armor = (int16_t)p->armorpoints; v->armortype = (uint8_t)p->armortype;
      v->weapons = v->cards = 0;
      for (int i = 0; i < NUMWEAPONS; i++) v->weapons |= (uint16_t)((p->weaponowned[i] != 0) << i);
      for (int i = 0; i < NUMCARDS; i++) v->cards |= (uint8_t)((p->cards[i] != 0) << i);
      for (int i = 0; i < NUMAMMO; i++) { v->ammo[i] = (int16_t)p->ammo[i]; v->maxammo[i] = (int16_t)p->maxammo[i]; }
      for (int i = 0; i < NUMPOWERS; i++) v->powers[i] = (int16_t)Clamp(p->powers[i], 0, 32767);
      v->readyweapon = (uint8_t)p->readyweapon; v->extralight = (uint8_t)p->extralight; v->fixedcolormap = (uint8_t)p->fixedcolormap;
      v->damagecount = (uint8_t)Clamp(p->damagecount, 0, 255); v->bonuscount = (uint8_t)Clamp(p->bonuscount, 0, 255); v->playerstate = (uint8_t)p->playerstate;
      for (int i = 0; i < 2; i++) {
        const pspdef_t *s = &p->psprites[i];
        v->psp[i].sprite = s->state ? (uint16_t)s->state->sprite : 0xffff;
        v->psp[i].frame = s->state ? (uint16_t)((s->state->frame & 0x7f) | (s->state->frame & FF_FULLBRIGHT ? 0x80 : 0)) : 0;
        v->psp[i].sx = (int16_t)(s->sx >> FRACBITS); v->psp[i].sy = (int16_t)(s->sy >> FRACBITS);
      }
      v->self_mobj = self[n];
      memcpy(v->message, message[n], sizeof v->message);
    }
    vh_view_publish(n, viewbuf, (size_t)(out - viewbuf));
  }
}

VH_EXPORT(valhalla_server_init) void valhalla_server_init(void) { SV_LoadRules(); SV_LoadText(); }

VH_EXPORT(valhalla_server_tick) void valhalla_server_tick(void) {
  cq_cmd cmd[MAXPLAYERS];
  int nactive = 0, naccept = 0, nmenu = 0, quit = 0, restart = 0;
  cq_friendly_fire = vh_setting_bool("friendly_fire", 0);
  keep_gear = vh_setting_bool("keep_gear", 1);
  for (int i = 0; i < MAXPLAYERS; i++) {
    int on = vh_player_active(i);
    memset(&cmd[i], 0, sizeof cmd[i]);
    if (on && vh_command(i, &cmd[i], sizeof cmd[i]) != (int)sizeof cmd[i]) memset(&cmd[i], 0, sizeof cmd[i]);
    if (on && !playeringame[i]) { /* drop in, at any time */
      playeringame[i] = true;
      heldbuttons[i] = 0xff;
      G_PlayerReborn(i);
      if (state == CQS_LEVEL) { netgame = nactive > 0 || netgame; Spawn(i); }
    } else if (!on && playeringame[i]) { /* drop out: the body leaves with them */
      playeringame[i] = false;
      if (state == CQS_LEVEL && players[i].mo) { players[i].mo->player = NULL; P_RemoveMobj(players[i].mo); }
      players[i].mo = NULL;
    }
    nactive += on;
    if ((cmd[i].buttons & ~heldbuttons[i]) & CQB_ACCEPT) accept[i] = 1;
    naccept += on && accept[i];
    nmenu += on && (cmd[i].menu & CQC_MENU);
    quit |= on && (cmd[i].menu & CQC_QUIT);
    restart |= on && (cmd[i].menu & CQC_RESTART);
  }
  gametic++;
  if (state == CQS_TITLE) {
    int q = (int)vh_setting_int("quick_start", 0);
    if (q >= 1 && q <= CQ_GAMES && nactive && generation == 0) StartGame(q - 1, Clamp((int)vh_setting_int("quick_level", 1), 1, CQ_LEVELS), sk_easy);
    for (int i = 0; i < MAXPLAYERS && state == CQS_TITLE; i++)
      if ((cmd[i].buttons & ~heldbuttons[i] & CQB_START) && cmd[i].game < CQ_GAMES && cmd[i].level >= 1 && cmd[i].level <= CQ_LEVELS && cmd[i].skill <= sk_nightmare) {
        StartGame(cmd[i].game, cmd[i].level, cmd[i].skill);
        break;
      }
  } else if (quit) {
    state = CQS_TITLE;
    gamestate = GS_DEMOSCREEN;
  } else if (state == CQS_LEVEL && restart) RestartLevel();
  else if (state == CQS_LEVEL && nactive && nmenu == nactive) paused = true; /* everyone is in the menu */
  else if (state == CQS_LEVEL) {
    paused = false;
    for (int i = 0; i < MAXPLAYERS; i++) {
      if (!playeringame[i]) continue;
      BuildTiccmd(i, &cmd[i]);
      if (players[i].playerstate == PST_REBORN) {
        if (!netgame) { RestartLevel(); break; } /* alone: start the level again, as Doom does */
        G_PlayerReborn(i);
        Spawn(i);
      }
    }
    if (nactive) P_Ticker(); /* an empty level waits for someone to come back */
    for (int i = 0; i < MAXPLAYERS; i++) {
      if (players[i].message) { snprintf(message[i], sizeof message[i], "%s", players[i].message); message_tics[i] = 4 * TICRATE; players[i].message = NULL; }
      else if (message_tics[i] && !--message_tics[i]) message[i][0] = 0;
    }
    int64_t limit = vh_setting_int("level_seconds", 0);
    if (limit > 0 && leveltime >= limit * TICRATE) G_ExitLevel();
    if (gameaction == ga_completed) FinishLevel();
  } else if (++title_ticks > TICRATE && nactive && naccept == nactive) { /* everyone is ready */
    int next = levels.level[level - 1].next;
    if (secretexit) next = levels.level[level - 1].secret;
    if (state == CQS_INTERMISSION && next) { /* health to at least full: a fresh start for tired players */
      level = next;
      for (int i = 0; i < MAXPLAYERS; i++) {
        players[i].killcount = players[i].itemcount = players[i].secretcount = 0;
        if (players[i].health < 100) players[i].health = 100;
      }
      LoadLevel();
    }
    else if (state == CQS_INTERMISSION) { state = CQS_FINALE; title_ticks = 0; memset(accept, 0, sizeof accept); }
    else if (HaveGame(NextGame())) StartGame(NextGame(), 1, gameskill); /* one long quest */
    else { state = CQS_TITLE; gamestate = GS_DEMOSCREEN; }
  }
  for (int i = 0; i < MAXPLAYERS; i++) heldbuttons[i] = cmd[i].buttons;
  Publish();
}
