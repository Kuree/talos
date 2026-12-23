// Watches variables of top and writes them in ways that need an image of
// their own. The plusarg names the scenario.
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *scenario = "";
static int step;

static void put(char *name, int number, PLI_INT32 mode, PLI_UINT32 delay) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpi_put_value(vpi_handle_by_name(name, 0), &value, &time, mode);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 changed(p_cb_data data) {
  printf("%u %s=%d\n", data->time->low, data->user_data,
         data->value->value.integer);
  return 0;
}

static void watch(char *name) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, changed, vpi_handle_by_name(name, 0),
                        &time,         &value,  0,
                        name + 4};
  assert(vpi_register_cb(&callback));
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 next(p_cb_data unused) {
  (void)unused;
  put("top.in", 40, vpiNoDelay, 0);
  return 0;
}

// Runs at 7, 17 and 27, between the clock edges.
static PLI_INT32 tick(p_cb_data unused) {
  (void)unused;
  ++step;
  if (!strcmp(scenario, "+force")) {
    if (step == 1)
      put("top.in", 10, vpiNoDelay, 0);
    if (step == 2)
      put("top.in", 20, vpiForceFlag, 0);
    if (step == 3) {
      put("top.in", 0, vpiReleaseFlag, 0);
      put("top.in", 30, vpiNoDelay, 0);
    }
  } else if (!strcmp(scenario, "+transport")) {
    if (step == 1)
      put("top.in", 10, vpiNoDelay, 0);
    if (step == 2) {
      // The second put removes the first, which is due later.
      put("top.in", 20, vpiTransportDelay, 6);
      put("top.in", 30, vpiTransportDelay, 3);
    }
  } else if (!strcmp(scenario, "+next")) {
    if (step < 3)
      at(cbNextSimTime, 0, next);
    if (step == 2)
      put("top.in", 10, vpiNoDelay, 0);
  } else if (!strcmp(scenario, "+overlap")) {
    if (step == 1)
      put("top.p.lo", 3, vpiNoDelay, 0);
    if (step == 2)
      put("top.p", 0x51, vpiNoDelay, 0);
  }
  at(cbAfterDelay, 10, tick);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  s_vpi_vlog_info info;
  assert(vpi_get_vlog_info(&info));
  for (int i = 1; i < info.argc; ++i)
    if (info.argv[i][0] == '+')
      scenario = info.argv[i];
  watch("top.in");
  watch("top.p");
  watch("top.p.hi");
  watch("top.p.lo");
  watch("top.q");
  at(cbAfterDelay, 7, tick);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
