#include "svdpi.h"

extern int sv_wait_fork(void);
extern int sv_disable_fork(void);
extern int sv_fork(void);
extern int sv_park(void);
extern int sv_nested(void);
extern int sv_inner(void);

int c_wait_fork(void) { return sv_wait_fork(); }
int c_disable_fork(void) { return sv_disable_fork(); }
int c_fork(void) { return sv_fork(); }
int c_park(void) { return sv_park(); }
int c_nested(void) { return sv_nested(); }
int c_inner(void) { return sv_inner(); }
