/* What the server and the clients say to each other. Little endian, packed.
 * Commands come from other devices: the server treats every field as untrusted. */
#ifndef CQ_SHARED_H
#define CQ_SHARED_H
#include <stdint.h>

enum { CQ_PLAYERS = 4, CQ_GAMES = 4, CQ_LEVELS = 64, CQ_VIEW_MAX = 65536 };

/* cq_cmd.buttons */
enum {
  CQB_FIRE = 1, CQB_USE = 2, CQB_RUN = 4, CQB_JUMP = 8,
  CQB_NEXTWEAPON = 16, CQB_PREVWEAPON = 32, CQB_ACCEPT = 64,
  CQB_START = 128 /* start game `game` at `level`/`skill`; only heeded on the title */
};

#pragma pack(push, 1)
/* server/cqN.lev and assets/cqN.lev: how the levels follow each other */
typedef struct { uint8_t episode, map, next, secret; char name[28]; } cq_level;
typedef struct { char magic[4]; uint16_t count, art; cq_level level[CQ_LEVELS]; } cq_levels;
typedef struct {
  int8_t forward, side; /* -127..127, scaled by the server to Doom's own speed limits */
  int16_t turn;         /* binary angle change this tick, + = left */
  int16_t look;         /* pitch change this tick, + = up */
  uint8_t buttons, weapon; /* weapon: 0 = none, else slot 1..8 */
  uint8_t game, level, skill, menu; /* menu: CQC_ bits */
} cq_cmd;
enum { CQC_MENU = 1 /* this player has the menu open */, CQC_QUIT = 2, CQC_RESTART = 4 };

enum { CQS_TITLE = 0, CQS_LEVEL, CQS_INTERMISSION, CQS_FINALE };

typedef struct {
  uint8_t active, health, armor, armortype, weapon, playerstate;
  uint16_t kills, items, secrets;
  int32_t x, y;
  uint8_t ready, pad[3];
} cq_mate;

typedef struct {
  uint8_t state, game, level, skill, self, paused;
  uint16_t nmobjs, nsectors, nsides, nsounds;
  uint32_t leveltime, sound_seq, generation; /* generation: +1 per level load */
  /* this seat */
  int32_t x, y, viewz;
  uint32_t angle;
  int16_t pitch, health, armor, ammo[4], maxammo[4];
  uint16_t weapons;                    /* bit per weapon owned */
  uint8_t armortype, readyweapon, cards, extralight, fixedcolormap, damagecount, bonuscount, playerstate;
  int16_t powers[6];
  struct { uint16_t sprite, frame; int16_t sx, sy; } psp[2];
  uint16_t self_mobj;                  /* not drawn in first person */
  char message[64];
  uint16_t totalkills, totalitems, totalsecret;
  uint8_t more, next;                  /* more: another level or game follows */
  uint8_t slide[2];                    /* how far the sliding doors have opened */
  cq_mate mates[CQ_PLAYERS];
} cq_view;

typedef struct {
  uint16_t id, sprite;
  int32_t x, y, z;
  uint16_t angle;
  uint8_t frame, flags; /* frame: Doom's frame number, 0x80 = full bright */
} cq_mobj;
enum { CQM_SHADOW = 1, CQM_COLOR_SHIFT = 1 /* two bits: player colour */, CQM_PLAYER = 8, CQM_TARGET = 16 /* a living slime */ };

typedef struct { uint16_t index; int16_t light; int32_t floor, ceiling; uint16_t floorpic, ceilingpic; } cq_sector;
typedef struct { uint16_t index, top, bottom, mid; } cq_side;
typedef struct { uint32_t seq; uint16_t sfx, mobj; int32_t x, y; uint8_t global, pad[3]; } cq_sound;
#pragma pack(pop)
#endif
