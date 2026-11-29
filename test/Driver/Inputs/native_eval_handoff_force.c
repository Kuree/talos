// A VPI client for the transient handoff tests. It forces TOP.f to 9 at the
// start of simulation, which keeps the generated schedule on its transient
// handoff route, where the runtime scheduler calls the eval coordinator, and
// it reports the design's state at the interactive and end-of-simulation
// callbacks. With RELEASE_AT it releases the force at that time; with
// RWSYNC_AT it registers a cbReadWriteSynch for that time slot, which reports
// the state it reads.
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

static unsigned now(void) {
  s_vpi_time time = {vpiSimTime};
  vpi_get_time(0, &time);
  return time.low;
}

static PLI_INT32 report(p_cb_data data) {
  const char *what = data->reason == cbEnterInteractive  ? "enter-interactive"
                     : data->reason == cbExitInteractive ? "exit-interactive"
                     : data->reason == cbReadWriteSynch  ? "rwsync"
                                                         : "eos";
  printf("%s t=%u cnt=%d a=%d d=%d f=%d\n", what, now(), get("cnt"), get("a"),
         get("d"), get("f"));
  fflush(stdout);
  return 0;
}

static PLI_INT32 later(p_cb_data data) {
  (void)data;
#ifdef RELEASE_AT
  s_vpi_value value = {vpiIntVal};
  vpi_put_value(handle("f"), &value, 0, vpiReleaseFlag);
  printf("release t=%u\n", now());
#endif
#ifdef RWSYNC_AT
  static s_vpi_time zero = {vpiSimTime};
  s_cb_data callback = {0};
  callback.reason = cbReadWriteSynch;
  callback.cb_rtn = report;
  callback.time = &zero;
  vpi_register_cb(&callback);
#endif
  fflush(stdout);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 9;
  vpi_put_value(handle("f"), &value, 0, vpiForceFlag);
#if defined(RELEASE_AT) || defined(RWSYNC_AT)
#ifdef RELEASE_AT
  static s_vpi_time at = {vpiSimTime, 0, RELEASE_AT};
#else
  static s_vpi_time at = {vpiSimTime, 0, RWSYNC_AT};
#endif
  s_cb_data callback = {0};
  callback.reason = cbAfterDelay;
  callback.cb_rtn = later;
  callback.time = &at;
  vpi_register_cb(&callback);
#endif
  return 0;
}

static void watch(PLI_INT32 reason) {
  s_cb_data callback = {0};
  callback.reason = reason;
  callback.cb_rtn = report;
  vpi_register_cb(&callback);
}

static void boot(void) {
  s_cb_data callback = {0};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = start;
  vpi_register_cb(&callback);
  watch(cbEnterInteractive);
  watch(cbExitInteractive);
  watch(cbEndOfSimulation);
}

void (*vlog_startup_routines[])(void) = {boot, 0};
