/* Controls: a twin-stick shooter layout, turned into one command a tick. */
#include "cl.h"
static int sprint;
static float turnspeed;
static uint32_t held;

static float Curve(int a, int b, float *out2) { /* round dead zone, gentle near the centre */
  float x = (float)a / 32767, y = (float)b / 32767, r = sqrtf(x * x + y * y);
  if (r < .15f) { *out2 = 0; return 0; }
  float g = (r > 1 ? 1 : r) - .15f, k = g / .85f;
  k = k * (.35f + .65f * k) / r;
  *out2 = y * k;
  return x * k;
}
void InputCommand(cq_cmd *c) {
  vh_pad p;
  if (!vh_input(0, &p)) return;
  uint32_t hit = p.buttons & ~held;
  held = p.buttons;
  float mx, my, lx, ly;
  { /* moving: a plain dead zone, full speed at the rim */
    float x = (float)p.lx / 32767, y = (float)p.ly / 32767, r = sqrtf(x * x + y * y), k = r < .2f ? 0 : ((r > 1 ? 1 : r) - .2f) / .8f / r;
    mx = x * k; my = y * k;
  }
  lx = Curve(p.rx, p.ry, &ly);
  if (hit & VH_L3) sprint = !sprint;
  if (my > -.3f) sprint = 0; /* like the big shooters: sprint ends when you stop going forward */
  int aim = (p.buttons & VH_L2) != 0;
  /* turning speeds up while the stick is held right over, for quick turns without a twitchy centre */
  if (fabsf(lx) > .9f && !aim) turnspeed += .08f; else turnspeed = 0;
  if (turnspeed > 1) turnspeed = 1;
  float rate = 1250 * (1 + .6f * turnspeed) * (aim ? .4f : 1);
  c->forward = (int8_t)(-my * 127); c->side = (int8_t)(mx * 127);
  c->turn = (int16_t)(-lx * rate); c->look = (int16_t)(-ly * 700 * (aim ? .4f : 1));
  if (p.buttons & VH_R2) c->buttons |= CQB_FIRE;
  if (p.buttons & (VH_X | VH_A)) c->buttons |= CQB_USE;
  if (sprint || (!aim && mx * mx + my * my > .8f)) c->buttons |= CQB_RUN;
  if (p.buttons & (VH_Y | VH_R1 | VH_RIGHT)) c->buttons |= CQB_NEXTWEAPON;
  if (p.buttons & (VH_L1 | VH_LEFT)) c->buttons |= CQB_PREVWEAPON;
  if (p.buttons & VH_A) c->buttons |= CQB_ACCEPT;
  if (now.v.state == CQS_TITLE && (hit & VH_START)) { c->buttons |= CQB_START; c->level = 1; c->skill = 1; c->game = p.buttons & VH_B ? 1 : 0; }
}
