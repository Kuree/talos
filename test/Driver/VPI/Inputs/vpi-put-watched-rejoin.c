// Acts at each rising edge of the watched top.clk as a testbench does: writes
// inputs at the end of the slot and again in the next one. The plusarg names
// what else it registers.
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *scenario = "";
static int edges;
static vpiHandle clockWatch;

static void put(char *name, int number, PLI_INT32 mode) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name(name, 0), &value, &time, mode);
  assert(!vpi_chk_error(0));
}

static void at(PLI_INT32 reason, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 settled(p_cb_data unused) {
  (void)unused;
  put("top.a", edges, vpiNoDelay);
  put("top.b", 10 * edges, vpiInertialDelay);
  return 0;
}

static PLI_INT32 nextStep(p_cb_data unused) {
  (void)unused;
  put("top.a", 100 + edges, vpiNoDelay);
  return 0;
}

// Runs once the Active region is empty and before the NBA updates.
static PLI_INT32 beforeNBA(p_cb_data unused) {
  (void)unused;
  if (!strcmp(scenario, "+nba") && edges == 2)
    put("top.b", 50, vpiNoDelay);
  return 0;
}

static vpiHandle watch(char *name, PLI_INT32 (*routine)(p_cb_data));

static PLI_INT32 rise(p_cb_data data) {
  if (!data->value->value.integer)
    return 0;
  ++edges;
  at(cbReadWriteSynch, settled);
  if (!strcmp(scenario, "+step"))
    at(cbNextSimTime, nextStep);
  else if (strcmp(scenario, "+anew"))
    at(cbNBASynch, beforeNBA);
  else {
    // Wait for the next edge with a callback of its own.
    vpi_remove_cb(clockWatch);
    clockWatch = watch("top.clk", rise);
  }
  return 0;
}

static PLI_INT32 changed(p_cb_data data) {
  printf("%u q=%d\n", data->time->low, data->value->value.integer);
  return 0;
}

static vpiHandle watch(char *name, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {
      cbValueChange, routine, vpi_handle_by_name(name, 0), &time, &value, 0, 0};
  vpiHandle handle = vpi_register_cb(&callback);
  assert(handle);
  return handle;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  s_vpi_vlog_info info;
  assert(vpi_get_vlog_info(&info));
  for (int i = 1; i < info.argc; ++i)
    if (info.argv[i][0] == '+')
      scenario = info.argv[i];
  clockWatch = watch("top.clk", rise);
  watch("top.q", changed);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
