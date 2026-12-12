#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle child;
static int deposit, hold;
static PLI_INT32 changed(p_cb_data cb) {
  static int once;
  if (cb->user_data)
    printf("child %d\n", cb->value->value.integer);
  else if (!once) {
    once = 1;
    s_vpi_value v = {.format = vpiIntVal, .value.integer = 0};
    vpi_put_value(child, &v, 0, deposit ? vpiNoDelay : vpiForceFlag);
    if (!deposit && !hold)
      vpi_put_value(child, &v, 0, vpiReleaseFlag);
  }
  return 0;
}

void install(int put, int keep) {
  deposit = put;
  hold = keep;
  vpiHandle parent = vpi_handle_by_name(put ? "top.r" : "top.q", 0);
  child = vpi_handle_by_name(put ? "top.w.v" : "top.u.v", 0);
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value v = {.format = vpiIntVal};
  s_cb_data c = {.reason = cbValueChange,
                 .cb_rtn = changed,
                 .time = &time,
                 .value = &v,
                 .obj = parent};
  vpi_register_cb(&c);
  c.obj = child;
  c.user_data = "child";
  vpi_register_cb(&c);
  if (put)
    vpi_put_value(parent, &v, 0, vpiNoDelay);
}
