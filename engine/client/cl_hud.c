#include "cl.h"
void DrawHud(void) {
  if (now.v.state == CQS_TITLE) DrawStretch(PicNamed("TITLEPIC"), 0, 0, (float)screenw, (float)screenh, 255);
}
