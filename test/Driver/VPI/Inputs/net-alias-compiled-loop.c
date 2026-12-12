#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle parent, child;

static int get(vpiHandle net) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(net, &value);
  return value.value.integer;
}

static PLI_INT32 changed(p_cb_data cb) {
  static int count;
  s_vpi_time time = {.type = vpiSimTime};
  vpi_get_time(0, &time);
  printf("%u %s %d %d\n", time.low, cb->user_data, get(parent), get(child));
  if (++count == 3) {
    s_vpi_value value = {.format = vpiIntVal, .value.integer = 1};
    vpi_put_value(child, &value, 0, vpiNoDelay);
  }
  return 0;
}

void install(void) {
  static s_vpi_time time = {.type = vpiSimTime};
  static s_vpi_value value = {.format = vpiIntVal};
  parent = vpi_handle_by_name("top.q", 0);
  child = vpi_handle_by_name("top.u.v", 0);
  s_cb_data cb = {.reason = cbValueChange,
                  .cb_rtn = changed,
                  .time = &time,
                  .value = &value,
                  .obj = parent,
                  .user_data = "q"};
  vpi_register_cb(&cb);
  cb.obj = child;
  cb.user_data = "u.v";
  vpi_register_cb(&cb);
}
