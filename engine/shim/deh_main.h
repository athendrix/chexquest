/* No DeHackEd: rules and message text come from the player's own CHEX.EXE. */
#ifndef DEH_MAIN_H
#define DEH_MAIN_H
#include <stdio.h>
const char *SV_Text(const char *doom); /* sv_rules.c: Doom's message -> this game's */
#define DEH_String(x) SV_Text(x)
#define DEH_snprintf snprintf
#endif
