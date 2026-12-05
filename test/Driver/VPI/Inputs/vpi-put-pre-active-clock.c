// A cocotb-style clock for the vpi-put-pre-active-clock*.sv tests: a time
// callback toggles top.vclk every 5 ns with a zero-delay vpiInertialDelay
// put. With a top.pulse it also writes pulse at once (vpiNoDelay) and always
// uses cbAfterDelay; without one it toggles at 35 from a cbAtStartOfSimTime
// and at 50 from a cbNextSimTime callback. A top.s is watched by a
// cbValueChange callback.
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle vclk, pulse, s;
static int level;

static PLI_INT32 toggle(p_cb_data data);

static void at(PLI_INT32 reason, PLI_UINT32 delay) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, toggle, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 toggle(p_cb_data data) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = level ^= 1;
  if (pulse)
    vpi_put_value(pulse, &value, 0, vpiNoDelay);
  s_vpi_time zero = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vclk, &value, &zero, vpiInertialDelay);
  assert(!vpi_chk_error(0));
  PLI_UINT32 now = data->time->low;
  at(pulse || (now != 30 && now != 45) ? cbAfterDelay
     : now == 30                       ? cbAtStartOfSimTime
                                       : cbNextSimTime,
     5);
  return 0;
}

static PLI_INT32 changed(p_cb_data data) {
  printf("s t=%u s=%d\n", data->time->low, data->value->value.integer);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  vclk = vpi_handle_by_name("top.vclk", 0);
  pulse = vpi_handle_by_name("top.pulse", 0);
  s = vpi_handle_by_name("top.s", 0);
  if (s) {
    s_vpi_time time = {vpiSimTime, 0, 0, 0};
    s_vpi_value value = {vpiIntVal, {0}};
    s_cb_data callback = {cbValueChange, changed, s, &time, &value, 0, 0};
    assert(vpi_register_cb(&callback));
  }
  at(cbAfterDelay, 5);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
