/* Controls: a twin-stick shooter layout, turned into one command a tick.
 *   left stick move (click: sprint)      right stick look (click: look level)
 *   RT zorch    LT steady aim            X or A open, use
 *   Y, RB next zorcher   LB previous     D-pad: slots; up = map
 *   Start menu  Select map */
#include "cl.h"

struct prefs prefs = {0x31505143, 5, 0, 1, 1, 1, {0}};
int menuopen, mapopen;
float aimzoom;
static int sprint, level, washurt, waszorch, first = 1;
static float turnspeed;
static uint32_t held;

void PrefsLoad(void) {
  struct prefs p;
  if (vh_save_read(0, &p, sizeof p) == (int)sizeof p && p.magic == prefs.magic && p.look >= 1 && p.look <= 10) prefs = p;
}

static float Curve(int a, int b, float *out2) { /* round dead zone, gentle near the centre */
  float x = (float)a / 32767, y = (float)b / 32767, r = sqrtf(x * x + y * y);
  if (r < .14f) { *out2 = 0; return 0; }
  float k = ((r > 1 ? 1 : r) - .14f) / .86f;
  k = k * (.35f + .65f * k) / r;
  *out2 = y * k;
  return x * k;
}

/* Gentle help for small thumbs: looking slows down as the aim crosses a slime. */
static float Friction(void) {
  if (!prefs.assist || now.v.state != CQS_LEVEL) return 1;
  float best = 1, yaw = (float)((double)now.v.angle * (2 * 3.14159265358979 / 4294967296.0));
  for (int i = 0; i < now.nmobjs; i++) {
    const cq_mobj *m = &now.mobj[i];
    if (!(m->flags & CQM_TARGET)) continue;
    float dx = (float)(m->x - now.v.x) / 65536, dy = (float)(m->y - now.v.y) / 65536, d = sqrtf(dx * dx + dy * dy);
    if (d > 1200 || d < 1) continue;
    float side = fabsf(dy * cosf(yaw) - dx * sinf(yaw)), ahead = dx * cosf(yaw) + dy * sinf(yaw);
    if (ahead > 0 && side < 34) best = .55f;
  }
  return best;
}

static void Rumble(int ms, int low, int high) {
  if (!prefs.rumble) return;
  vh_haptic_t h = {.kind = VH_HAPTIC_RUMBLE, .duration_ms = (uint16_t)ms, .low = (uint16_t)low, .high = (uint16_t)high};
  vh_haptic(0, &h, sizeof h);
}

void InputCommand(cq_cmd *c) {
  vh_pad p;
  if (!vh_input(0, &p)) return;
  if (first) { held = p.buttons; first = 0; }
  uint32_t hit = p.buttons & ~held;
  held = p.buttons;
  int inlevel = now.valid && now.v.state == CQS_LEVEL;
  if (inlevel && (hit & VH_START)) { menuopen = !menuopen; hit &= ~(uint32_t)VH_START; SoundUi(1); }
  if (now.valid && now.v.state != CQS_LEVEL && now.v.state != CQS_TITLE) menuopen = 0;
  if (menuopen || !now.valid || now.v.state == CQS_TITLE) {
    aimzoom = 0;
    if (now.valid) MenuInput(p.buttons, hit, p.lx, p.ly, c);
    if (menuopen) c->menu |= CQC_MENU;
    return;
  }
  if (!inlevel) { if (p.buttons & (VH_A | VH_START)) c->buttons |= CQB_ACCEPT; return; }
  if (hit & (VH_SELECT | VH_UP)) mapopen = !mapopen;

  float mx, my, lx, ly;
  { /* moving: a plain dead zone, full speed at the rim */
    float x = (float)p.lx / 32767, y = (float)p.ly / 32767, r = sqrtf(x * x + y * y), k = r < .2f ? 0 : ((r > 1 ? 1 : r) - .2f) / .8f / r;
    mx = x * k; my = y * k;
  }
  lx = Curve(p.rx, p.ry, &ly);
  if (hit & VH_L3) sprint = !sprint;
  if (my > -.3f) sprint = 0; /* sprint ends when you stop going forward */
  float aim = (float)(p.lt > (p.buttons & VH_L2 ? 255 : 0) ? p.lt : p.buttons & VH_L2 ? 255 : 0) / 255;
  aimzoom += ((aim > .3f) - aimzoom) * .35f;
  /* turning speeds up while the stick is held right over: quick turns, calm centre */
  if (fabsf(lx) > .9f && aim < .3f) turnspeed += .08f; else turnspeed = 0;
  if (turnspeed > 1) turnspeed = 1;
  float rate = (.4f + .12f * (float)prefs.look) * (1 - .6f * aimzoom) * Friction();
  c->turn = (int16_t)(-lx * 1200 * rate * (1 + .6f * turnspeed));
  float look = -ly * 650 * rate * (prefs.invert ? -1 : 1);
  if (hit & VH_R3) level = 1;
  if (fabsf(ly) > .05f || !now.v.pitch) level = 0;
  if (level) look = (float)-now.v.pitch * (abs(now.v.pitch) < 60 ? 1 : .35f);
  c->look = (int16_t)look;
  /* Doom walks at half its running speed; full stick runs, sprint adds the last of it */
  float speed = aimzoom > .5f ? .5f : sprint ? 1 : .8f;
  c->forward = (int8_t)(-my * 127 * speed); c->side = (int8_t)(mx * 127 * speed);
  c->buttons |= CQB_RUN;
  if (p.buttons & VH_R2) c->buttons |= CQB_FIRE;
  if (p.buttons & (VH_X | VH_A)) c->buttons |= CQB_USE;
  if (p.buttons & (VH_Y | VH_R1 | VH_RIGHT)) c->buttons |= CQB_NEXTWEAPON;
  if (p.buttons & (VH_L1 | VH_LEFT)) c->buttons |= CQB_PREVWEAPON;

  if (now.v.damagecount > washurt) Rumble(120 + now.v.damagecount * 4, 20000 + now.v.damagecount * 400, 12000);
  washurt = now.v.damagecount;
  int zorch = now.v.psp[1].sprite != 0xffff; /* the muzzle flash */
  if (zorch && !waszorch) Rumble(70, 6000, 16000);
  waszorch = zorch;
}
