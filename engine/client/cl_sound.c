/* Sounds and music. The server lists its latest sounds with sequence numbers; each is
 * played once, where it happened. */
#include <stdio.h>
#include "cl.h"

enum { MAXSFX = 256, TRACKS = 18, UNITS = 200 /* Doom's full-volume distance is one metre here */ };
enum { SFX_MOVE = 19, SFX_PICK = 23 }; /* places in engine/doom/sounds.c */
static int32_t handle[CQ_GAMES][MAXSFX];
static char music[CQ_GAMES][TRACKS][16];
static uint32_t lastseq, lastgen;
static int synced;

void SoundInit(void) { /* loading is only allowed here, so load every game's */
  static char names[MAXSFX * 16];
  static struct { char file[16]; int32_t handle; } known[1024];
  int nknown = 0;
  for (int g = 0; g < CQ_GAMES; g++) {
    char path[48];
    int32_t h[3];
    for (int i = 0; i < MAXSFX; i++) handle[g][i] = -1;
    snprintf(path, sizeof path, "assets/cq%d.snd", g + 1);
    if (vh_asset_size(path) < 12 || vh_asset_read_at(path, 0, h, 12) != 12 || memcmp(h, "CQS1", 4) || h[1] < 0 || h[1] > MAXSFX || h[2] != TRACKS) continue;
    if (vh_asset_read_at(path, 12, names, (size_t)h[1] * 16) != h[1] * 16 || vh_asset_read_at(path, 12 + h[1] * 16, music[g], sizeof music[g]) != (int)sizeof music[g]) continue;
    for (int i = 0; i < TRACKS; i++) music[g][i][15] = 0;
    for (int i = 0; i < h[1]; i++) {
      char *n = names + i * 16;
      n[15] = 0;
      if (!n[0]) continue;
      int k = 0;
      while (k < nknown && strcmp(known[k].file, n)) k++;
      if (k == nknown) {
        if (nknown == 1024) break;
        snprintf(path, sizeof path, "assets/sfx/%s.wav", n);
        strcpy(known[k].file, n);
        known[k].handle = vh_asset_size(path) > 0 ? vh_sound_load(path) : -1;
        nknown++;
      }
      handle[g][i] = known[k].handle;
    }
  }
}

static void Play(int sfx, float x, float y, float z, int flat, float gain) {
  int g = LoadedGame();
  if (g < 0 || g >= CQ_GAMES) return;
  if (sfx <= 0 || sfx >= MAXSFX || handle[g][sfx] < 0) return;
  vh_sound_event e = {.handle = (uint32_t)handle[g][sfx], .flags = flat ? 1 : 0, .x = x, .y = y, .z = z, .gain = gain, .pitch = 1, .track = 1};
  vh_sound_play(&e);
}
void SoundUi(int up) { Play(up ? SFX_PICK : SFX_MOVE, 0, 0, 0, 1, .5f); }

void SoundUpdate(void) {
  const uint8_t *p = ViewSounds();
  if (!synced || now.v.generation != lastgen) { synced = 1; lastgen = now.v.generation; if (now.v.leveltime > 35) lastseq = now.v.sound_seq; }
  uint32_t top = lastseq;
  for (int i = 0; i < now.v.nsounds; i++) {
    cq_sound s;
    memcpy(&s, p + (size_t)i * sizeof s, sizeof s);
    if ((int32_t)(s.seq - lastseq) <= 0) continue;
    if ((int32_t)(s.seq - top) > 0) top = s.seq;
    float dx = (float)(s.x - now.v.x) / 65536, dy = (float)(s.y - now.v.y) / 65536, d = sqrtf(dx * dx + dy * dy);
    if (s.global || d < 48) Play(s.sfx, 0, 0, 0, 1, .45f);
    else if (d < 1600) Play(s.sfx, (float)s.x / 65536 / UNITS, 0, (float)-s.y / 65536 / UNITS, 0, .6f * (d < 1200 ? 1 : (1600 - d) / 400));
  }
  lastseq = top;
}

void SoundRender(void) {
  /* turn about +y: yaw 0 faces +x, and the listener's own forward is -z */
  float a = cam.yaw - PI / 2;
  vh_listener l = {(float)now.v.x / 65536 / UNITS, 0, (float)-now.v.y / 65536 / UNITS, 0, sinf(a / 2), 0, cosf(a / 2)};
  vh_listener_set(&l);
  int g = now.valid && now.v.state != CQS_TITLE ? LoadedGame() : 0, t = 0;
  if (now.valid && now.v.state == CQS_LEVEL) t = (now.v.level + 14) % 15 + 1;
  else if (now.valid && now.v.state == CQS_INTERMISSION) t = 16;
  else if (now.valid && now.v.state == CQS_FINALE) t = 17;
  if (g < 0 || g >= CQ_GAMES || t >= TRACKS || !music[g][t][0]) { vh_music_stop(0, 300); return; }
  char path[48];
  snprintf(path, sizeof path, "assets/music/%s.opus", music[g][t]);
  vh_music_play(path, 0, 0, VH_MUSIC_LOOP | VH_MUSIC_KEEP);
}
