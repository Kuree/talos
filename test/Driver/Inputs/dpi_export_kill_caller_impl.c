#include "svdpi.h"

extern void sv_kill_self(void);
extern void sv_kill_other(void);

void c_kill_self(void) { sv_kill_self(); }
void c_kill_other(void) { sv_kill_other(); }
