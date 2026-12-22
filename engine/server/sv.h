#ifndef SV_H
#define SV_H
void SV_OpenWad(const char *path);
void SV_LoadTextures(void);
void SV_LevelArena(void);
void SV_ArenaReset(void);
void SV_LoadRules(void);
void SV_LoadText(void);
const void *W_Borrow(int lump);
#endif
