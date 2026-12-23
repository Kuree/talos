// Client for vpi-next-sim-time-periodic.sv.
#include "vpi_user.h"
#include <assert.h>
#include <string.h>

static int left;

static int get(char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name(name, 0), &value);
  return value.value.integer;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 next(p_cb_data data) {
  vpi_printf("next t=%u clk=%d q=%d\n", data->time->low, get("top.clk"),
             get("top.q"));
  if (--left > 0)
    at(cbNextSimTime, 0, next);
  return 0;
}

static PLI_INT32 settled(p_cb_data data) {
  vpi_printf("settled t=%u q=%d\n", data->time->low, get("top.q"));
  left = 1;
  at(cbNextSimTime, 0, next);
  return 0;
}

// Called by the design as it runs a clock edge.
void ask_next(void) {
  left = 2;
  at(cbNextSimTime, 0, next);
}

static PLI_INT32 start(p_cb_data unused) {
  left = 4;
  at(cbNextSimTime, 0, next);
  at(cbReadOnlySynch, 45, settled);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
