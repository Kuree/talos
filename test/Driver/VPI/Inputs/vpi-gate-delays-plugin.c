#include "vpi_user.h"

// Give top.g rise 2 and fall 7 at time 12, then zero delays at time 56 (IEEE
// 1800-2023 38.32).
static void put_delays(PLI_UINT32 rise, PLI_UINT32 fall) {
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)"top.g", 0);
  s_vpi_time times[3] = {{vpiSimTime, 0, rise, 0},
                         {vpiSimTime, 0, fall, 0},
                         {vpiSimTime, 0, 0, 0}};
  s_vpi_delay delays = {times, 3, vpiSimTime, 0, 0, 0};
  vpi_put_delays(gate, &delays);
  if (vpi_chk_error(0))
    vpi_printf("put_delays failed\n");
}

static PLI_INT32 slow(p_cb_data data) {
  put_delays(2, 7);
  return 0;
}

static PLI_INT32 fast(p_cb_data data) {
  put_delays(0, 0);
  return 0;
}

static void after(PLI_INT32 (*routine)(p_cb_data), PLI_UINT32 delay) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data cb = {cbAfterDelay, routine, 0, &time, 0};
  vpi_register_cb(&cb);
}

static PLI_INT32 start(p_cb_data data) {
  after(slow, 12);
  after(fast, 56);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
