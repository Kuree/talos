#include "svdpi.h"
#include <stdio.h>

extern int x_wait(int cycles);
extern int x_block(void);
extern int x_nest(void);

int c_wait(int cycles) {
  int status = x_wait(cycles);
  printf("wait(%d) export=%d api=%d\n", cycles, status, svIsDisabledState());
  return status;
}

int c_block(void) {
  int status = x_block();
  printf("block export=%d api=%d\n", status, svIsDisabledState());
  return status;
}

int c_nest(void) {
  int status = x_nest();
  printf("nest export=%d api=%d\n", status, svIsDisabledState());
  return status;
}
