#include "svdpi.h"

extern int sv_kill_caller(void);
extern int sv_wait(void);
extern int sv_nested(void);
extern int sv_exit(void);

int c_kill_caller(void) { return sv_kill_caller(); }
int c_wait(void) { return sv_wait(); }
int c_nested(void) { return sv_nested(); }
int c_exit(void) { return sv_exit(); }
