#ifndef SV_H
#define SV_H
void SV_OpenWad(const char *path);
void SV_LoadTextures(void);
void SV_LevelArena(void);
void SV_ArenaReset(void);
void SV_LoadRules(void);
void SV_LoadText(void);
void W_ReadPart(int lump, int at, void *dst, int n);
#endif
