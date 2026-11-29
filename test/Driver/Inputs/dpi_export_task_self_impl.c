#include "svdpi.h"

extern int sv_task(void);
extern int sv_kill_self(void);

int c_task(void) { return sv_task(); }
int c_kill_self(void) { return sv_kill_self(); }
