#include "vpi_user.h"
#include <stdio.h>

static PLI_INT32 changed(p_cb_data cb) {
  if (cb->time->low == 12) {
    s_vpi_value v = {.format = vpiIntVal, .value.integer = 1};
    vpi_put_value(vpi_handle_by_name("top.other", 0), &v, 0, vpiNoDelay);
    printf("put error=%d\n", vpi_chk_error(0));
  }
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  s_vpi_time t = {.type = vpiSimTime};
  s_vpi_value v = {.format = vpiIntVal};
  s_cb_data c = {.reason = cbValueChange,
                 .cb_rtn = changed,
                 .time = &t,
                 .value = &v,
                 .obj = vpi_handle_by_name("top.save", 0)};
  vpi_register_cb(&c);
  return 0;
}

static void setup(void) {
  s_cb_data c = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&c);
}

void (*vlog_startup_routines[])(void) = {setup, 0};
