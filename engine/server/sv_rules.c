/* Rule tables read from the player's own CHEX.EXE by tools/build_data.py. Only
 * numbers are taken; the action functions stay the engine's. Checked, because
 * the file decides array indices. */
#include <string.h>
#include "valhalla.h"
#include "d_englsh.h"
#include "info.h"
#include "i_system.h"
#include "sounds.h"
#include "sv.h"

enum { MOBJ_INTS = 23 };
_Static_assert(sizeof(mobjinfo_t) == MOBJ_INTS * 4, "mobjinfo layout");
static struct { int32_t magic, nstates, nmobjs, state[NUMSTATES][6], mobj[NUMMOBJTYPES][MOBJ_INTS]; } r;

void SV_LoadRules(void) {
  if (vh_asset_read("server/rules.bin", &r, sizeof r) != (int)sizeof r || r.magic != 0x31525143 || r.nstates != NUMSTATES || r.nmobjs != NUMMOBJTYPES)
    I_Error("server/rules.bin is missing or does not match this engine");
  for (int i = 0; i < NUMSTATES; i++) {
    const int32_t *s = r.state[i];
    if (s[0] < 0 || s[0] >= NUMSPRITES || s[3] < 0 || s[3] >= NUMSTATES) I_Error("rules.bin: bad state %d", i);
    states[i].sprite = s[0]; states[i].frame = s[1]; states[i].tics = s[2];
    states[i].nextstate = s[3]; states[i].misc1 = s[4]; states[i].misc2 = s[5];
  }
  static const uint8_t is_state[] = {1, 3, 7, 10, 11, 12, 13, 22}, is_sound[] = {4, 6, 9, 14, 20};
  for (int i = 0; i < NUMMOBJTYPES; i++) {
    const int32_t *m = r.mobj[i];
    for (unsigned k = 0; k < sizeof is_state; k++) if (m[is_state[k]] < 0 || m[is_state[k]] >= NUMSTATES) I_Error("rules.bin: bad thing %d", i);
    for (unsigned k = 0; k < sizeof is_sound; k++) if (m[is_sound[k]] < 0 || m[is_sound[k]] >= NUMSFX) I_Error("rules.bin: bad sound %d", i);
    __builtin_memcpy(&mobjinfo[i], m, sizeof mobjinfo[i]);
  }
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
