/* Native stress test: the real server under the address and undefined-behaviour
 * sanitizers, with players joining, leaving, dying and changing level at random.
 * usage: stress ROMDIR SEED TICKS */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <execinfo.h>
#include "valhalla.h"
#include "doomstat.h"
#include "p_local.h"
#include "../engine/shared.h"
#include "g_game.h"
#include "../engine/server/sv_ext.h"

static const char *root;
static int active[4];
static cq_cmd cmd[4];
static uint32_t rng;
static uint64_t visited[8];
static int views[4], seen[4], joins, leaves, deaths, levels, forced;
static uint32_t Rand(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static FILE *Open(const char *p) { char b[512]; snprintf(b, sizeof b, "%s/%s", root, p); return fopen(b, "rb"); }
int64_t t_size(const char *p) { FILE *f = Open(p); if (!f) return -1; fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return n; }
int64_t t_read_at(const char *p, uint64_t at, void *d, size_t n) {
  FILE *f = Open(p); if (!f) return -1;
  fseek(f, (long)at, SEEK_SET); size_t r = fread(d, 1, n, f); fclose(f); return (int64_t)r;
}
int64_t t_read(const char *p, void *d, size_t n) { return t_read_at(p, 0, d, n); }
int t_active(int i) { return active[i]; }
int t_command(int i, void *d, size_t n) { memcpy(d, &cmd[i], n < sizeof cmd[i] ? n : sizeof cmd[i]); return sizeof cmd[i]; }
int t_bool(const char *k, int d) { (void)k; return d; }
int64_t t_int(const char *k, int64_t d) { (void)k; return d; }
void t_log(const char *s, size_t n) { fprintf(stderr, "%.*s\n", (int)n, s); }
void t_publish(int i, const void *d, size_t n) {
  const cq_view *v = d;
  size_t want = sizeof *v + v->nmobjs * sizeof(cq_mobj) + v->nsectors * sizeof(cq_sector) + v->nsides * sizeof(cq_side) + v->nsounds * sizeof(cq_sound);
  if (n != want || n > CQ_VIEW_MAX || v->self != i) { fprintf(stderr, "bad view for %d: %zu, expected %zu\n", i, n, want); abort(); }
  views[i]++; seen[v->state]++;
  if (v->state == CQS_LEVEL && v->game < 8 && v->level < 64) visited[v->game] |= 1ull << v->level;
}
void valhalla_server_init(void);
void valhalla_server_tick(void);

static void Stalled(int sig) { void *b[32]; (void)sig; backtrace_symbols_fd(b, backtrace(b, 32), 2); _exit(3); }

static int had_views;
/* Every level of one game: wake everything, let it fight a tough player, then clean up */
static int Sweep(int g, int count) {
  static uint8_t used[NUMSTATES + XSTATES];
  valhalla_server_init(); active[0] = active[1] = 1;
  int woken = 0, zorched = 0, extra = 0;
  for (int l = 1; l <= count; l++) {
    for (int t = 0; t < 900; t++) {
      memset(cmd, 0, sizeof cmd);
      if (t == 2) cmd[0].menu = CQC_QUIT;
      if (t == 6) { cmd[0].buttons = CQB_START; cmd[0].game = (uint8_t)g; cmd[0].level = (uint8_t)l; cmd[0].skill = 3; }
      if (t > 8 && gamestate == GS_LEVEL && players[0].mo) {
        mobj_t *me = players[0].mo; int n = 0;
        players[0].health = me->health = 100;
        if (t % 7 == 0) cmd[0].buttons = CQB_USE;
        for (thinker_t *th = thinkercap.next; th != &thinkercap; th = th->next) {
          if (th->function.acp1 != (actionf_p1)P_MobjThinker) continue;
          mobj_t *m = (mobj_t *)th;
          int at = (int)(m->state - states); if (at < 0 || at >= NUMSTATES + cq_xstates) { fprintf(stderr, "bad state\n"); abort(); }
          used[at] = 1;
          if (m->player || !(m->flags & MF_SHOOTABLE) || m->health <= 0) continue;
          n++;
          if (t == 20) { m->target = me; m->threshold = 100; if (m->info->seestate) { P_SetMobjState(m, m->info->seestate); woken++; } }
          else if (t == 60 + n % 200 && m->info->missilestate) P_SetMobjState(m, m->info->missilestate);
          else if (t == 300 + n % 200 && m->info->meleestate) P_SetMobjState(m, m->info->meleestate);
          else if (t == 550 + n % 100) P_DamageMobj(m, me, me, 5);
          else if (t == 700 + n % 100) { P_DamageMobj(m, me, me, n % 3 ? m->health : 20000); zorched++; }
        }
      }
      alarm(5); valhalla_server_tick();
    }
  }
  /* scripts that run when a boss is beaten: each must end the level or move something */
  for (int l = 1, had = 0; l <= count; l++, had = 0) {
    int moved = 0, ended = 0;
    for (int t = 0; t < 700 && !ended; t++) {
      memset(cmd, 0, sizeof cmd);
      if (t == 2) cmd[0].menu = CQC_QUIT;
      if (t == 6) { cmd[0].buttons = CQB_START; cmd[0].game = (uint8_t)g; cmd[0].level = (uint8_t)l; cmd[0].skill = 2; }
      if (t > 8 && gamestate == GS_LEVEL && players[0].mo) players[0].health = players[0].mo->health = 100;
      if (t == 30) {
        for (thinker_t *th = thinkercap.next; th != &thinkercap; th = th->next)
          if (th->function.acp1 == (actionf_p1)P_MobjThinker && ((mobj_t *)th)->cq_death) { had++; P_DamageMobj((mobj_t *)th, players[0].mo, players[0].mo, 20000); }
        if (!had) break;
      }
      alarm(5); valhalla_server_tick();
      if (t > 30) { for (int i = 0; i < numsectors; i++) moved |= sectors[i].specialdata != NULL; ended = seen[2] + seen[3] > had_views; }
      else had_views = seen[2] + seen[3];
    }
    if (had) printf("sweep boss, level %d: %d beaten, %s\n", l, had, ended ? "level ends" : moved ? "way opens" : "NOTHING HAPPENS");
    if (had && !ended && !moved) return 1;
  }
  /* the sliding doors: shut they stop people, used they open, and they shut again but never on anyone */
  if (g == 2 && count >= 11) {
    int shut = 0, open = 0, held = 0, again = 0;
    for (int t = 0; t < 1200; t++) {
      memset(cmd, 0, sizeof cmd);
      if (t == 2) cmd[0].menu = CQC_QUIT;
      if (t == 6) { cmd[0].buttons = CQB_START; cmd[0].game = 2; cmd[0].level = 11; cmd[0].skill = 0; }
      if (t > 8 && gamestate == GS_LEVEL && players[0].mo) {
        mobj_t *me = players[0].mo; players[0].health = me->health = 100;
        fixed_t x = -960 * FRACUNIT, y = 640 * FRACUNIT, in = -884 * FRACUNIT;
        if (t == 20) { P_TeleportMove(me, x, y); me->angle = 0; shut = SV_SlideBlocks(me, in, y); }
        if (t == 30) SV_SlideUse(me, in, y);
        if (t == 120) { open = sv_slide[0] > 100 && !SV_SlideBlocks(me, in, y); P_TeleportMove(me, in, y); }
        if (t == 700) { held = sv_slide[0] > 0; P_TeleportMove(me, x, y); }
        if (t == 1190) again = !sv_slide[0] && SV_SlideBlocks(me, in, y);
        me->momx = me->momy = 0;
      }
      alarm(5); valhalla_server_tick();
    }
    printf("sweep sliding doors: shut %d, opens %d, waits for people %d, shuts again %d\n", shut, open, held, again);
    if (!shut || !open || !held || !again) return 1;
  }
  for (int i = NUMSTATES; i < NUMSTATES + cq_xstates; i++) extra += used[i];
  printf("sweep game %d: %d/%d levels, %d woken, %d zorched, %d of %d extra states used\n", g + 1, __builtin_popcountll(visited[g]), count, woken, zorched, extra, cq_xstates);
  return __builtin_popcountll(visited[g]) != count;
}
int main(int argc, char **argv) {
  if (argc == 5) { root = argv[1]; signal(SIGALRM, Stalled); return Sweep(atoi(argv[3]) - 1, atoi(argv[4])); }
  if (argc < 4) return 2;
  root = argv[1]; rng = (uint32_t)atoi(argv[2]) * 2654435761u + 1;
  int ticks = atoi(argv[3]), dead[4] = {0}, gen = -1;
  signal(SIGALRM, Stalled);
  valhalla_server_init();
  for (int t = 0; t < ticks; t++) {
    for (int i = 0; i < 4; i++) {
      if (Rand() % 400 == 0) { active[i] ^= 1; if (active[i]) joins++; else leaves++; }
      cq_cmd *c = &cmd[i];
      if (Rand() % 12 == 0) {
        if (Rand() % 8 == 0) for (size_t k = 0; k < sizeof *c; k++) ((uint8_t *)c)[k] = (uint8_t)Rand(); /* hostile */
        else *c = (cq_cmd){(int8_t)(Rand() % 200 - 60), (int8_t)(Rand() % 255 - 127), (int16_t)(Rand() % 3000 - 1500), (int16_t)(Rand() % 800 - 400),
                           (uint8_t)Rand(), (uint8_t)(Rand() % 10), (uint8_t)(Rand() % 3 ? 2 : Rand() % 4), (uint8_t)(1 + Rand() % 54), (uint8_t)(Rand() % 5), 0};
      }
      if (gamestate == GS_LEVEL && playeringame[i] && players[i].mo) {
        if (Rand() % 3000 == 0) P_DamageMobj(players[i].mo, NULL, NULL, 10000);
        if (Rand() % 900 == 0) for (int w = 0; w < NUMWEAPONS; w++) { players[i].weaponowned[w] = true; for (int a = 0; a < NUMAMMO; a++) players[i].ammo[a] = players[i].maxammo[a]; }
        if (players[i].playerstate == PST_DEAD && !dead[i]) deaths++;
        dead[i] = players[i].playerstate == PST_DEAD;
      }
    }
    if (Rand() % 2500 == 0) { G_ExitLevel(); forced++; }
    alarm(5); /* a tick takes well under a millisecond */
    valhalla_server_tick();
    if (gamemap != gen) { gen = gamemap; levels++; }
  }
  printf("seed %s: %d ticks, %d joins, %d leaves, %d deaths, %d level changes; views title %d level %d intermission %d finale %d\n",
         argv[2], ticks, joins, leaves, deaths, levels, seen[0], seen[1], seen[2], seen[3]);
  printf("levels visited:"); for (int g = 0; g < CQ_GAMES; g++) printf(" game %d: %d", g + 1, __builtin_popcountll(visited[g])); puts("");
  return 0;
}
