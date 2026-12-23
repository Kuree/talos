// Client for vpi-value-change-registers-time.sv.
#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 timed(p_cb_data data) {
  vpi_printf("%s t=%u\n", data->user_data, data->time->low);
  return 0;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay, char *name) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, timed, 0, &time, 0, 0, name};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("change t=%u gated=%d\n", data->time->low,
             data->value->value.integer);
  if (data->time->low < 45)
    return 0;
  if (data->value->value.integer)
    at(cbAfterDelay, 1, "after");
  else
    at(cbNextSimTime, 0, "next");
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  static s_vpi_time time = {vpiSimTime, 0, 0, 0};
  static s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, changed,
                        vpi_handle_by_name("top.gated", 0), &time, &value, 0,
                        0};
  assert(vpi_register_cb(&callback));
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
