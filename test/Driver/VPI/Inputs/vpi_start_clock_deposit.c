// Deposits 1 on TOP.clk at the start of simulation, before the first time
// slot, and reports whether vpi_put_value succeeded and the design's count at
// the end of simulation.
#include "vpi_user.h"
#include <stdio.h>

static vpiHandle handle(const char *name) {
  char path[128];
  snprintf(path, sizeof path, "$root.%s.%s", TOP, name);
  return vpi_handle_by_name((PLI_BYTE8 *)path, 0);
}

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(handle(name), &value);
  return value.value.integer;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 1;
  vpi_put_value(handle("clk"), &value, 0, vpiNoDelay);
  s_vpi_error_info error;
  printf("start put=%s clk=%d\n", vpi_chk_error(&error) ? "error" : "ok",
         get("clk"));
  return 0;
}

static PLI_INT32 end(p_cb_data data) {
  (void)data;
  printf("end cnt=%d\n", get("cnt"));
  return 0;
}

static void watch(PLI_INT32 reason, PLI_INT32 (*routine)(p_cb_data)) {
  s_cb_data callback = {0};
  callback.reason = reason;
  callback.cb_rtn = routine;
  vpi_register_cb(&callback);
}

static void startup(void) {
  watch(cbStartOfSimulation, start);
  watch(cbEndOfSimulation, end);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
