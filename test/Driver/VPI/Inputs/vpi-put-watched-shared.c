// Watches top.clk, top.in, top.y and top.q, and writes top.clk and top.in
// itself. The plusarg names the scenario.
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static vpiHandle clk, in, in_watch;
static int ticks, removes;

static void put(vpiHandle object, int number) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  vpi_put_value(object, &value, 0, vpiNoDelay);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 changed(p_cb_data data) {
  printf("%u %s=%d\n", data->time->low, data->user_data,
         data->value->value.integer);
  return 0;
}

static vpiHandle watch(char *name) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, changed, vpi_handle_by_name(name, 0),
                        &time,         &value,  0,
                        name + 4};
  vpiHandle handle = vpi_register_cb(&callback);
  assert(handle);
  return handle;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

// Drives the next clock level and, with each falling edge, the next data.
static PLI_INT32 tick(p_cb_data unused) {
  (void)unused;
  put(clk, ++ticks & 1);
  if (!(ticks & 1))
    put(in, 10 * ticks);
  // Its own change is dropped with the callback that watched it; the other
  // callbacks see theirs.
  if (removes && ticks == 4) {
    assert(vpi_remove_cb(in_watch));
    put(in, 99);
  }
  at(cbAfterDelay, 5, tick);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  s_vpi_vlog_info info;
  assert(vpi_get_vlog_info(&info));
  for (int i = 1; i < info.argc; ++i)
    removes |= !strcmp(info.argv[i], "+remove");
  clk = vpi_handle_by_name("top.clk", 0);
  in = vpi_handle_by_name("top.in", 0);
  watch("top.clk");
  in_watch = watch("top.in");
  watch("top.y");
  watch("top.q");
  at(cbAfterDelay, 5, tick);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
