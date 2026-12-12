#include "vpi_user.h"
#include <stdio.h>
#include <stdlib.h>

static vpiHandle signalHandle(char *name) {
  vpiHandle handle = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  if (!handle)
    abort();
  return handle;
}

static void put(char *name, int mode, unsigned delay) {
  s_vpi_time when = {.type = vpiSimTime, .low = delay};
  s_vpi_value value = {.format = vpiScalarVal};
  value.value.scalar = mode == vpiNoDelay ? vpi1 : vpiX;
  vpi_put_value(signalHandle(name), &value, &when, mode);
  s_vpi_error_info info;
  if (vpi_chk_error(&info))
    abort();
}

static PLI_INT32 change(p_cb_data cb) {
  printf("startup %u %s\n", cb->time->low, cb->value->value.str);
  return 0;
}

static PLI_INT32 drive(p_cb_data cb) {
  put("top.deposited", vpiNoDelay, 0);
  // The HDL updates are due at 12. Modified transport cancels them
  // only if its own deadline is earlier.
  put("top.i", vpiInertialDelay, 2);
  put("top.t", vpiTransportDelay, 2);
  put("top.p", vpiPureTransportDelay, 2);
  put("top.later", vpiTransportDelay, 6);
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  s_vpi_value value = {.format = vpiBinStrVal};
  s_vpi_time now = {.type = vpiSimTime};
  s_cb_data watch = {.reason = cbValueChange,
                     .obj = signalHandle("top.startup"),
                     .cb_rtn = change,
                     .value = &value,
                     .time = &now};
  if (!vpi_register_cb(&watch))
    abort();
  put("top.startup", vpiNoDelay, 0);
  s_vpi_time when = {.type = vpiSimTime, .low = 8};
  s_cb_data timer = {.reason = cbAfterDelay, .cb_rtn = drive, .time = &when};
  if (!vpi_register_cb(&timer))
    abort();
  return 0;
}

static void setup(void) {
  s_cb_data data = {.reason = cbStartOfSimulation, .cb_rtn = start};
  if (!vpi_register_cb(&data))
    abort();
}

void (*vlog_startup_routines[])(void) = {setup, NULL};
