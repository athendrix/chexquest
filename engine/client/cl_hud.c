/* Everything flat: status display, messages, map, menus and the screens between levels. */
#include <stdio.h>
#include <stdlib.h>
#include "cl.h"

static float S; /* pixels per picture pixel */
static int font[96], digits[10], percent, faces[5][8], facedead, keys[6], pagesof = -1;
static int lookpic, looktics;
enum { WHITE = 4, GREY = 96, DARK = 0, RED = 176, GREEN = 112, BLUE = 200, ORANGE = 216, YELLOW = 231 };
static const uint8_t playercolor[4] = {200, 115, 179, 217};

static int Pic(const char *fmt, int a, int b) { char n[16]; snprintf(n, sizeof n, fmt, a, b); return PicNamed(n); }
static void FindPics(void) {
  if (pagesof == LoadedGame()) return;
  pagesof = LoadedGame();
  for (int i = 0; i < 96; i++) font[i] = Pic("STCFN%03d", i + 32, 0);
  for (int i = 0; i < 10; i++) digits[i] = Pic("STTNUM%d", i, 0);
  for (int i = 0; i < 6; i++) keys[i] = Pic("STKEYS%d", i, 0);
  percent = PicNamed("STTPRCNT");
  for (int i = 0; i < 5; i++) {
    for (int k = 0; k < 3; k++) faces[i][k] = Pic("STFST%d%d", i, k);
    faces[i][3] = Pic("STFOUCH%d", i, 0); faces[i][4] = Pic("STFEVL%d", i, 0);
  }
  facedead = PicNamed("STFDEAD0");
}
static float W(int pic) { return pic >= 0 ? pics[pic].w : 0; }
static float H(int pic) { return pic >= 0 ? pics[pic].h : 0; }

static float TextWidth(const char *s, float sc) {
  float w = 0;
  for (; *s; s++) { int c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s; int p = c > 32 && c < 128 ? font[c - 32] : -1; w += (p < 0 ? 4 : W(p)) * sc; }
  return w;
}
static void Text(const char *s, float x, float y, float sc, int alpha) {
  for (; *s; s++) {
    int c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s, p = c > 32 && c < 128 ? font[c - 32] : -1;
    if (p >= 0) DrawStretch(p, x, y, W(p) * sc, H(p) * sc, alpha);
    x += (p < 0 ? 4 : W(p)) * sc;
  }
}
static void Centred(const char *s, float x, float y, float sc, int alpha) { Text(s, x - TextWidth(s, sc) / 2, y, sc, alpha); }
static void CentredPic(int p, float x, float y, float sc) { if (p >= 0) DrawStretch(p, x - W(p) * sc / 2, y, W(p) * sc, H(p) * sc, 255); }
static float Number(int n, float right, float y, float sc) { /* right-aligned; returns the left edge */
  if (n < 0) n = 0;
  do { int p = digits[n % 10]; right -= W(p) * sc; DrawStretch(p, right, y, W(p) * sc, H(p) * sc, 255); n /= 10; } while (n);
  return right;
}
static void PlayerName(int i, char out[24]) { if (vh_player_name(i, out, 24) <= 0) snprintf(out, 24, "Player %d", i + 1); }

static void LevelName(int n, float x, float y, float sc, float room) { /* centred on x, y: a picture if the game has one */
  if (n < 1 || n > levels.count) return;
  const char *t = levels.level[n - 1].name;
  int p = t[0] ? -1 : Pic("WILV0%d", n - 1, 0);
  float w = p >= 0 ? W(p) : TextWidth(t, 1.4f), k = w > 0 ? room / w : 0;
  if (k > sc) k = sc;
  if (p >= 0) DrawStretch(p, x - w * k / 2, y - H(p) * k / 2, w * k, H(p) * k, 255);
  else Centred(t, x, y - 4 * k, 1.4f * k, 255);
}

/* ---- in play */
static void Status(void) {
  const cq_view *v = &now.v;
  float w = (float)screenw, h = (float)screenh, m = 6 * S, base = h - m;
  int pain = v->health >= 100 ? 0 : v->health <= 0 ? 4 : (100 - v->health) * 5 / 101, face;
  if ((int)v->leveltime / 18 != looktics) { looktics = (int)v->leveltime / 18; lookpic = (looktics * 7 + looktics / 3) % 3; }
  if (v->health <= 0) face = facedead;
  else if (v->damagecount > 4) face = faces[pain][3];
  else if (v->bonuscount > 2) face = faces[pain][4];
  else face = faces[pain][lookpic];
  float x = m;
  if (face >= 0) { DrawStretch(face, x, base - H(face) * S, W(face) * S, H(face) * S, 255); x += 28 * S; }
  float ny = base - 17 * S;
  float r = x + 42 * S;
  Number(v->health, r, ny, S);
  if (percent >= 0) DrawStretch(percent, r, ny, W(percent) * S, H(percent) * S, 255);
  if (v->armor > 0) {
    r += 62 * S;
    Number(v->armor, r, ny + 4 * S, S * .7f);
    if (percent >= 0) DrawStretch(percent, r, ny + 4 * S, W(percent) * S * .7f, H(percent) * S * .7f, 255);
    Text("armor", r - TextWidth("armor", S * .6f), ny - 5 * S, S * .6f, 255);
  }
  static const int8_t uses[9] = {-1, 0, 1, 0, 3, 2, 2, -1, 1}; /* weapon -> ammo kind */
  int a = v->readyweapon < 9 ? uses[v->readyweapon] : -1;
  if (a >= 0) Number(v->ammo[a], w - m, ny, S);
  float ky = ny - 11 * S, kx = w - m - 8 * S;
  for (int i = 0; i < 3; i++) if (v->cards & (1 << i | 8 << i)) { int k = keys[i]; if (k >= 0) DrawStretch(k, kx, ky, W(k) * S, H(k) * S, 255); kx -= 11 * S; }
  if (v->message[0]) { char t[65]; memcpy(t, v->message, 64); t[64] = 0; Text(t, m, m, S, 255); }
  /* friends */
  float fy = m;
  for (int i = 0; i < CQ_PLAYERS; i++) {
    const cq_mate *q = &v->mates[i];
    if (!q->active || i == v->self) continue;
    char n[24]; PlayerName(i, n);
    float sc = S * .75f, bw = 40 * S;
    Text(n, w - m - TextWidth(n, sc), fy, sc, 255); fy += 7 * S;
    DrawFill(DARK, w - m - bw - S, fy - S * .5f, bw + 2 * S, 3 * S, 160);
    DrawFill(playercolor[i], w - m - bw * (float)(q->health > 100 ? 100 : q->health) / 100, fy, bw * (float)(q->health > 100 ? 100 : q->health) / 100, 2 * S, 255);
    fy += 6 * S;
  }
  if (prefs.crosshair && v->playerstate == 0 && !mapopen) {
    float cx = w / 2, cy = h / 2, t = S < 1.5f ? 1 : S * .7f, l = 3 * S, g = 1.5f * S;
    DrawFill(WHITE, cx - g - l, cy - t / 2, l, t, 170); DrawFill(WHITE, cx + g, cy - t / 2, l, t, 170);
    DrawFill(WHITE, cx - t / 2, cy - g - l, t, l, 170); DrawFill(WHITE, cx - t / 2, cy + g, t, l, 170);
  }
  if (v->playerstate == 1) Centred("Slimed! Press A to try again", w / 2, h * .4f, S * 1.2f, 255);
}
static void Map(void) {
  const cq_view *v = &now.v;
  float w = (float)screenw, h = (float)screenh, z = h / 2200, cx = cam.x, cy = cam.y;
  DrawFill(DARK, 0, 0, w, h, 150);
  for (int i = 0; i < geo.nlines; i++) {
    if (!(mapped && mapped[i]) && !v->powers[4]) continue;
    const gline_t *l = &geo.lines[i];
    if (l->flags & 128) continue; /* marked "not on the map" */
    int c = l->flags & 4 ? (l->special ? YELLOW : GREY) : ORANGE;
    float x0 = w / 2 + ((float)l->x1 - cx) * z, y0 = h / 2 - ((float)l->y1 - cy) * z, x1 = w / 2 + ((float)l->x2 - cx) * z, y1 = h / 2 - ((float)l->y2 - cy) * z;
    if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 > w && x1 > w) || (y0 > h && y1 > h)) continue;
    DrawLine2D(c, x0, y0, x1, y1, S < 1.5f ? 1 : S * .7f);
  }
  for (int i = 0; i < CQ_PLAYERS; i++) {
    const cq_mate *q = &v->mates[i];
    if (!q->active) continue;
    float x = w / 2 + ((float)q->x / 65536 - cx) * z, y = h / 2 - ((float)q->y / 65536 - cy) * z;
    if (i != v->self) { DrawFill(playercolor[i], x - 2 * S, y - 2 * S, 4 * S, 4 * S, 255); continue; }
    float c = cosf(cam.yaw) * 7 * S, s = sinf(cam.yaw) * 7 * S;
    DrawLine2D(WHITE, x - c, y + s, x + c, y - s, S);
    DrawLine2D(WHITE, x + c, y - s, x + s * .5f, y + c * .5f, S);
    DrawLine2D(WHITE, x + c, y - s, x - s * .5f, y - c * .5f, S);
  }
}

/* ---- menus: title and pause */
static int row, pickgame, picklevel = 1, pickskill = 1, repeat, asking;
static int PickCount(int g) { char p[32]; snprintf(p, sizeof p, "assets/cq%d.lev", g + 1); return g >= 0 && g < CQ_GAMES && vh_asset_size(p) > 0; }
static const char *const pauserows[] = {"Back to the game", "Look speed", "Look up and down", "Aim help", "Rumble", "Crosshair", "Start this level again", "Leave the quest"};
enum { PAUSEROWS = 8 };
static int Wrap(int v, int lo, int hi) { return v < lo ? hi : v > hi ? lo : v; }

void MenuInput(uint32_t buttons, uint32_t hit, int lx, int ly, cq_cmd *c) {
  int dx = 0, dy = 0, title = now.v.state == CQS_TITLE, rows = title ? 4 : PAUSEROWS;
  int hx = lx > 16000 || (buttons & VH_RIGHT) ? 1 : lx < -16000 || (buttons & VH_LEFT) ? -1 : 0, hy = ly > 16000 || (buttons & VH_DOWN) ? 1 : ly < -16000 || (buttons & VH_UP) ? -1 : 0;
  if (!hx && !hy) repeat = 0;
  else if (repeat == 0 || (repeat > 14 && repeat % 5 == 0)) { dx = hx; dy = hx ? 0 : hy; repeat++; } /* first press, then steadily */
  else repeat++;
  if (row >= rows) row = title ? 3 : 0;
  if (dy) { row = Wrap(row + dy, 0, rows - 1); asking = 0; SoundUi(0); }
  int go = (hit & VH_A) != 0;
  if (title) {
    if (hit & VH_START) { row = 3; go = 1; }
    if (go && row != 3) { row++; go = 0; SoundUi(0); }
    if (dx) SoundUi(0);
    if (row == 0 && dx) {
      int g = pickgame;
      do g = Wrap(g + dx, 0, CQ_GAMES - 1); while (!PickCount(g) && g != pickgame);
      pickgame = g; picklevel = 1; LoadGame(g);
    }
    if (row == 1 && dx) picklevel = Wrap(picklevel + dx, 1, levels.count ? levels.count : 1);
    if (row == 2 && dx) pickskill = Wrap(pickskill + dx, 0, 4);
    if (row == 3 && go) { c->buttons |= CQB_START; c->game = (uint8_t)pickgame; c->level = (uint8_t)picklevel; c->skill = (uint8_t)pickskill; SoundUi(1); row = 0; }
    return;
  }
  if (hit & VH_B) { menuopen = 0; asking = 0; SoundUi(1); return; }
  if (go || dx) {
    if (row > 0 && row < 6) SoundUi(0);
    int change = 1;
    switch (row) {
      case 0: if (go) { menuopen = 0; SoundUi(1); } change = 0; break;
      case 1: prefs.look = (int16_t)Wrap(prefs.look + (dx ? dx : 1), 1, 10); break;
      case 2: prefs.invert = !prefs.invert; break;
      case 3: prefs.assist = !prefs.assist; break;
      case 4: prefs.rumble = !prefs.rumble; break;
      case 5: prefs.crosshair = !prefs.crosshair; break;
      default: change = 0; if (go) { if (!asking) asking = 1; else { c->menu |= row == 6 ? CQC_RESTART : CQC_QUIT; menuopen = asking = row = 0; } SoundUi(1); }
    }
    if (change) vh_save_write(0, &prefs, sizeof prefs);
  }
}
static void TitlePicture(const char *name, int dim) { /* 4:3, however wide the screen is */
  float h = (float)screenh, w = h * 4 / 3;
  if (w > (float)screenw) { w = (float)screenw; h = w * 3 / 4; }
  DrawFill(DARK, 0, 0, (float)screenw, (float)screenh, 255);
  DrawStretch(PicNamed(name), ((float)screenw - w) / 2, ((float)screenh - h) / 2, w, h, 255);
  if (dim) DrawFill(DARK, 0, 0, (float)screenw, (float)screenh, dim);
}
static void Title(void) {
  float w = (float)screenw, h = (float)screenh, cx = w / 2, sc = S, y = h - 74 * sc;
  static const char *const skills[] = {"Very easy", "Easy", "Medium", "Hard", "Very hard"}, *const labels[] = {"Quest", "Level", "Slimes", ""};
  TitlePicture("TITLEPIC", 0);
  DrawFill(DARK, cx - 118 * sc, y - 6 * sc, 236 * sc, 74 * sc, 190);
  for (int i = 0; i < 4; i++) {
    float ry = y + (float)i * 16 * sc;
    if (i == row) DrawFill(BLUE, cx - 114 * sc, ry - 3 * sc, 228 * sc, 14 * sc, 150);
    Text(labels[i], cx - 106 * sc, ry, sc, 255);
    char t[32];
    float tx = cx + 30 * sc;
    static const char *const quests[CQ_GAMES] = {"Chex Quest", "Chex Quest 2", "Chex Quest 3", "Bonus Quest"};
    if (i == 0) Centred(quests[pickgame], tx, ry, sc, 255);
    if (i == 1) {
      snprintf(t, sizeof t, "%d", picklevel); Text(t, cx - 62 * sc, ry, sc, 255);
      LevelName(picklevel, tx, ry + 4 * sc, sc * .75f, 130 * sc);
    }
    if (i == 2) Centred(skills[pickskill], tx, ry, sc, 255);
    if (i == 3) Centred("Start", cx, ry, sc, 255);
    if (i < 3 && i == row) { Text("<", cx - 46 * sc, ry, sc, 255); Text(">", cx + 102 * sc, ry, sc, 255); }
  }
}
static void Pause(void) {
  float w = (float)screenw, h = (float)screenh, cx = w / 2, sc = S, y = h / 2 - 74 * sc;
  DrawFill(DARK, 0, 0, w, h, 140);
  CentredPic(PicNamed("M_PAUSE"), cx, y - 4 * sc, sc);
  y += 22 * sc;
  for (int i = 0; i < PAUSEROWS; i++) {
    float ry = y + (float)i * 14 * sc;
    if (i == row) DrawFill(BLUE, cx - 114 * sc, ry - 3 * sc, 228 * sc, 13 * sc, 150);
    Text(i == row && asking ? "Sure? Press A again" : pauserows[i], cx - 106 * sc, ry, sc, 255);
    char t[16] = "";
    if (i == 1) snprintf(t, sizeof t, "%d", prefs.look);
    if (i == 2) snprintf(t, sizeof t, "%s", prefs.invert ? "Flipped" : "Normal");
    if (i == 3) snprintf(t, sizeof t, "%s", prefs.assist ? "On" : "Off");
    if (i == 4) snprintf(t, sizeof t, "%s", prefs.rumble ? "On" : "Off");
    if (i == 5) snprintf(t, sizeof t, "%s", prefs.crosshair ? "On" : "Off");
    Text(t, cx + 106 * sc - TextWidth(t, sc), ry, sc, 255);
  }
  y += PAUSEROWS * 14 * sc + 4 * sc;
  Centred("RT: zorch   LT: steady aim   X: open", cx, y, sc * .7f, 255);
  Centred("Y: next zorcher   Select: map", cx, y + 8 * sc, sc * .7f, 255);
  if (!now.v.paused) Centred("The others are still playing!", cx, y + 17 * sc, sc * .7f, 255);
}

/* ---- between levels */
static void Ready(float y) {
  float cx = (float)screenw / 2;
  int waiting = 0, mine = now.v.mates[now.v.self & 3].ready;
  for (int i = 0; i < CQ_PLAYERS; i++) waiting += now.v.mates[i].active && !now.v.mates[i].ready;
  if (mine && waiting) Centred("Waiting for the others...", cx, y, S, 255);
  else Centred("Press A to go on", cx, y, S, 255);
}
static void Intermission(void) {
  const cq_view *v = &now.v;
  float w = (float)screenw, h = (float)screenh, cx = w / 2, y = 6 * S;
  TitlePicture("WIMAP0", 90);
  LevelName(v->level, cx, y + 6 * S, S, 250 * S); y += 16 * S;
  CentredPic(PicNamed("WIF"), cx, y, S); y += 26 * S;
  Text("Slimes", cx - 20 * S, y, S, 255); Text("Things", cx + 32 * S, y, S, 255); Text("Secrets", cx + 80 * S, y, S, 255); y += 12 * S;
  for (int i = 0; i < CQ_PLAYERS; i++) {
    const cq_mate *q = &v->mates[i];
    if (!q->active) continue;
    char n[24], t[24]; PlayerName(i, n);
    DrawFill(playercolor[i], cx - 122 * S, y, 6 * S, 6 * S, 255);
    Text(n, cx - 112 * S, y, S, 255);
    snprintf(t, sizeof t, "%d", q->kills); Text(t, cx - 10 * S, y, S, 255);
    snprintf(t, sizeof t, "%d", q->items); Text(t, cx + 42 * S, y, S, 255);
    snprintf(t, sizeof t, "%d", q->secrets); Text(t, cx + 92 * S, y, S, 255);
    if (q->ready) Text("OK", cx + 112 * S, y, S, 255);
    y += 11 * S;
  }
  char t[64];
  y += 4 * S;
  snprintf(t, sizeof t, "of %d", v->totalkills); Text(t, cx - 16 * S, y, S * .8f, 255);
  snprintf(t, sizeof t, "of %d", v->totalitems); Text(t, cx + 36 * S, y, S * .8f, 255);
  snprintf(t, sizeof t, "of %d", v->totalsecret); Text(t, cx + 86 * S, y, S * .8f, 255);
  y += 14 * S;
  snprintf(t, sizeof t, "Time %d:%02d", (int)(v->leveltime / 35 / 60), (int)(v->leveltime / 35 % 60)); Centred(t, cx, y, S, 255);
  if (v->next) { CentredPic(PicNamed("WIENTER"), cx, h - 52 * S, S); LevelName(v->next, cx, h - 28 * S, S, 250 * S); }
  Ready(h - 14 * S);
}
static void Finale(void) {
  float cx = (float)screenw / 2, h = (float)screenh;
  TitlePicture("CREDIT", 60);
  Centred("You did it!", cx, h * .4f, S * 2.2f, 255);
  Centred(now.v.more ? "The quest goes on..." : "Every quest is complete!", cx, h * .4f + 26 * S, S * 1.1f, 255);
  Ready(h - 14 * S);
}

void DrawHud(void) {
  FindPics();
  /* menus need about 250 x 170 of these units; small split-screen views get smaller ones */
  S = (float)screenh / 200;
  if (S > (float)screenw / 260) S = (float)screenw / 260;
  if (!now.valid || now.v.state == CQS_TITLE) { Title(); return; }
  if (now.v.state == CQS_INTERMISSION) { Intermission(); return; }
  if (now.v.state == CQS_FINALE) { Finale(); return; }
  if (!geo.nsectors) { DrawFill(DARK, 0, 0, (float)screenw, (float)screenh, 255); Centred("Loading", (float)screenw / 2, (float)screenh / 2, S, 255); return; }
  if (mapopen) Map();
  if (menuopen) Pause(); else Status();
}
