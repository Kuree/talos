#include "vpi_user.h"

static PLI_INT32 again(p_cb_data data);

// Another callback with the reason of `data` for the current time.
static PLI_INT32 again(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime, 0, 0, 0.0};
  s_cb_data next = {data->reason, again, 0, &time, 0, 0, 0};
  vpi_release_handle(vpi_register_cb(&next));
  return 0;
}

// A million timers, from where on runs are counted, then four callbacks that
// each run 1000 times.
static PLI_INT32 four(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime, 0, 0, 0.0};
  static int runs;
  s_cb_data next = {cbAfterDelay, four, 0, &time, 0, 0, 0};
  int copies = 1;
  ++runs;
  if (runs >= 1000000)
    next.reason = cbReadWriteSynch;
  if (runs == 1000000)
    copies = 4;
  if (runs > 1003996)
    copies = 0;
  (void)data;
  while (copies--)
    vpi_release_handle(vpi_register_cb(&next));
  return 0;
}

static PLI_INT32 toggle(p_cb_data data) {
  s_vpi_value value = {vpiIntVal};
  value.value.integer = !data->value->value.integer;
  vpi_put_value(data->obj, &value, 0, vpiNoDelay);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime, 0, 0, 0.0};
  static s_vpi_value value = {vpiIntVal};
  s_vpi_vlog_info info;
  PLI_INT32 reason = 0;
  int index;
  (void)data;
  vpi_get_vlog_info(&info);
  for (index = 1; index < info.argc; ++index) {
    if (info.argv[index][0] == '+' && info.argv[index][1] == 's')
      reason = cbReadWriteSynch;
    if (info.argv[index][0] == '+' && info.argv[index][1] == 'e')
      reason = cbAtEndOfSimTime;
    if (info.argv[index][0] == '+' && info.argv[index][1] == 'c')
      reason = cbValueChange;
    if (info.argv[index][0] == '+' && info.argv[index][1] == 'f')
      return four(data);
  }
  if (reason == cbValueChange) {
    s_cb_data watch = {cbValueChange, toggle, 0, &time, &value, 0, 0};
    watch.obj = vpi_handle_by_name("top.q", 0);
    vpi_release_handle(vpi_register_cb(&watch));
  } else {
    s_cb_data first = {reason, again, 0, &time, 0, 0, 0};
    vpi_release_handle(vpi_register_cb(&first));
  }
  return 0;
}

static void initialize(void) {
  s_cb_data data = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_release_handle(vpi_register_cb(&data));
}

void (*vlog_startup_routines[])(void) = {initialize, 0};
