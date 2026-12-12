#include "vpi_user.h"

static PLI_INT32 deposit(p_cb_data cb) {
  s_vpi_value value = {.format = vpiIntVal, .value.integer = 3};
  vpiHandle q = vpi_handle_by_name("top.q", 0);
  vpiHandle w = vpi_handle_by_name("top.w", 0);
  vpi_put_value(vpi_handle_by_index(q, 0), &value, 0, vpiNoDelay);
  vpi_put_value(vpi_handle_by_index(w, 0), &value, 0, vpiNoDelay);
  return 0;
}

static PLI_INT32 setup(p_cb_data cb) {
  s_vpi_time when = {.type = vpiSimTime, .low = 2};
  s_cb_data data = {.reason = cbAfterDelay, .cb_rtn = deposit, .time = &when};
  vpi_register_cb(&data);
  return 0;
}

static void startup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = setup};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
