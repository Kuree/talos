#include "svdpi.h"

extern int sv_wait(void);

int c_wait(void) { return sv_wait(); }
