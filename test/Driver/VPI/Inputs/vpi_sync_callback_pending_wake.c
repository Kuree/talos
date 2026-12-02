#include "vpi_user.h"
#include <stdio.h>

// IEEE 1800-2023 9.4.2, 38.36.2, Table 4-1: at t=9 a cbAfterDelay
// (Pre-Active) registers a cbReadWriteSynch for the same slot. The observer
// is pending while go rises in that slot's Active region; the posedge
// procedure still runs there, before the Post-NBA callback.
static int get(const char *name) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static unsigned now(void) {
  s_vpi_time time = {.type = vpiSimTime};
  vpi_get_time(0, &time);
  return time.low;
}

static PLI_INT32 readWrite(p_cb_data data) {
  (void)data;
  printf("rwsync t=%u cnt=%d a=%d\n", now(), get("top.cnt"), get("top.a"));
  return 0;
}

static PLI_INT32 preActive(p_cb_data data) {
  (void)data;
  static s_vpi_time zero = {.type = vpiSimTime};
  s_cb_data cb = {
      .reason = cbReadWriteSynch, .cb_rtn = readWrite, .time = &zero};
  vpi_register_cb(&cb);
  printf("pre-active t=%u\n", now());
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  static s_vpi_time nine = {.type = vpiSimTime, .low = 9};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = preActive, .time = &nine};
  vpi_register_cb(&cb);
  return 0;
}

static void boot(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {boot, 0};
