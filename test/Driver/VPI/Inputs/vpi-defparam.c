#include "sv_vpi_user.h"
#include <assert.h>
#include <stdio.h>

static int integer(vpiHandle handle) {
  assert(handle);
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(handle, &value);
  return value.value.integer;
}

void probe(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle target = vpi_handle_by_name("top.m.u.P", NULL);
  vpiHandle other = vpi_handle_by_name("top.n.u.P", NULL);
  assert(top && target && other);

  int count = 0, same_target = 0, authored_sum = 0, rhs_value = 0;
  vpiHandle iter = vpi_iterate(vpiDefParam, top);
  for (vpiHandle d; iter && (d = vpi_scan(iter)); ++count) {
    assert(vpi_get(vpiType, d) == vpiDefParam);
    vpiHandle lhs = vpi_handle(vpiLhs, d), rhs = vpi_handle(vpiRhs, d);
    assert(lhs && rhs);
    same_target += vpi_compare_objects(lhs, target);
    authored_sum += vpi_get(vpiType, rhs) == vpiOperation &&
                    vpi_get(vpiOpType, rhs) == vpiAddOp;
    rhs_value = integer(rhs);
  }
  iter = vpi_iterate(vpiParamAssign, vpi_handle_by_name("top.m", NULL));
  vpiHandle actual = iter ? vpi_scan(iter) : NULL;
  assert(actual && !vpi_scan(iter));
  assert(vpi_compare_objects(vpi_handle(vpiLhs, actual), target));
  assert(integer(vpi_handle(vpiRhs, actual)) == 5);
  printf("defparams=%d same-target=%d add=%d rhs=%d values=%d,%d\n",
         count, same_target, authored_sum, rhs_value, integer(target),
         integer(other));
}
