#include "vpi_user.h"

// When top.mid first rises, give the gate top.second rise and fall delays 5
// (IEEE 1800-2023 38.32) from the value change callback on top.mid (38.36.1).
static PLI_INT32 changed(p_cb_data data) {
  static int done;
  if (done || data->value->value.scalar != vpi1)
    return 0;
  done = 1;
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)"top.second", 0);
  s_vpi_time times[2] = {{vpiSimTime, 0, 5, 0}, {vpiSimTime, 0, 5, 0}};
  s_vpi_delay delays = {times, 2, vpiSimTime, 0, 0, 0};
  vpi_put_delays(gate, &delays);
  if (vpi_chk_error(0))
    vpi_printf("put_delays failed\n");
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiScalarVal};
  s_cb_data cb = {cbValueChange, changed,
                  vpi_handle_by_name((PLI_BYTE8 *)"top.mid", 0), &time,
                  &value};
  vpi_register_cb(&cb);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
