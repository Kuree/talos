#include "vpi_user.h"

// Give top.g rise 3, fall 5 and turn-off 4 at the start of simulation, before
// the gate first evaluates, and rise 1, fall 1 and turn-off 1 at time 20,
// while its output is steady (IEEE 1800-2023 38.32).
static void put_delays(PLI_UINT32 rise, PLI_UINT32 fall, PLI_UINT32 turnoff) {
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)"top.g", 0);
  s_vpi_time times[3] = {{vpiSimTime, 0, rise, 0},
                         {vpiSimTime, 0, fall, 0},
                         {vpiSimTime, 0, turnoff, 0}};
  s_vpi_delay delays = {times, 3, vpiSimTime, 0, 0, 0};
  vpi_put_delays(gate, &delays);
  if (vpi_chk_error(0))
    vpi_printf("put_delays failed\n");
}

static PLI_INT32 later(p_cb_data data) {
  put_delays(1, 1, 1);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  put_delays(3, 5, 4);
  s_vpi_time time = {vpiSimTime, 0, 20, 0};
  s_cb_data cb = {cbAfterDelay, later, 0, &time, 0};
  vpi_register_cb(&cb);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
