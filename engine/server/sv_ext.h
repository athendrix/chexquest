/* Maps with slopes, stacked floors and scripted lines (Chex Quest 3). Off for Doom's own format. */
#ifndef SV_EXT_H
#define SV_EXT_H
#include "doomdef.h"
#include "p_local.h"
#include "r_state.h"
extern int cq_ext;
enum { XL_BLOCKPLAYERS = 512, XL_BLOCKALL = 1024, XL_BLOCKSHOTS = 2048, XL_BLOCKHITSCAN = 4096 };
enum { XT_CROSS = 1, XT_USE = 2, XT_SHOOT = 4, XT_MONSTER = 8, XT_REPEAT = 16, XT_USEBACK = 32, XL_SPECIAL = 1000 };
void SV_ExtThings(int lump);
int SV_ExtLoad(int lump);                       /* 1 = this map is in the wider format and is now loaded */
fixed_t SV_FloorAt(const sector_t *s, fixed_t x, fixed_t y);
fixed_t SV_CeilingAt(const sector_t *s, fixed_t x, fixed_t y);
int SV_Sloped(const sector_t *s);
/* the open space at a point for something at height z, stacked floors included */
void SV_Span(const sector_t *s, fixed_t x, fixed_t y, fixed_t z, fixed_t height, fixed_t *floor, fixed_t *ceiling);
void SV_OpeningAt(line_t *l, fixed_t x, fixed_t y, fixed_t z, fixed_t height); /* sets opentop and friends */
void SV_OpeningNear(line_t *l, const mobj_t *m, fixed_t x, fixed_t y); /* where the line is nearest to x, y */
int SV_BlockLines(int x, int y, boolean (*func)(line_t *));
int SV_Trigger(line_t *l, int side, mobj_t *m, int how);
void SV_Died(mobj_t *m); /* runs the script the map gave this creature, if any */
void SV_ExtTick(void);
#endif
