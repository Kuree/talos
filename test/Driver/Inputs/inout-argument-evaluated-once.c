#include "svdpi.h"

void native_bump(int *value) { ++*value; }

void native_open(svOpenArrayHandle values) {
  for (int i = svLow(values, 1); i <= svHigh(values, 1); ++i)
    ++*(int *)svGetArrElemPtr1(values, i);
}
