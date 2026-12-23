// Watches top.y, which is computed from top.in. A cbReadWriteSynch at 5, 15
// and 25 writes top.in: with vpiNoDelay, then with a zero-delay
// vpiInertialDelay, then twice with a watch of top.in added in between.
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle in;
static int writes;

static void put(int number, PLI_INT32 mode) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time zero = {vpiSimTime, 0, 0, 0};
  vpi_put_value(in, &value, &zero, mode);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 changed(p_cb_data data) {
  printf("%s=%d at %u\n", data->user_data, data->value->value.integer,
         data->time->low);
  return 0;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static void watch(vpiHandle object, char *name) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, changed, object, &time, &value, 0, name};
  assert(object && vpi_register_cb(&callback));
}

static PLI_INT32 write_in(p_cb_data unused) {
  (void)unused;
  switch (++writes) {
  case 1:
    put(10, vpiNoDelay);
    break;
  case 2:
    put(20, vpiInertialDelay);
    break;
  case 3:
    put(30, vpiNoDelay);
    watch(in, "in");
    put(40, vpiNoDelay);
    break;
  }
  return 0;
}

static PLI_INT32 tick(p_cb_data unused) {
  (void)unused;
  at(cbReadWriteSynch, 0, write_in);
  at(cbAfterDelay, 10, tick);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  in = vpi_handle_by_name("top.in", 0);
  assert(in);
  watch(vpi_handle_by_name("top.y", 0), "y");
  at(cbAfterDelay, 5, tick);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
