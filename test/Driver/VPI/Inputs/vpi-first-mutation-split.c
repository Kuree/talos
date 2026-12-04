#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static vpiHandle reset;

static vpiHandle named(const char *name) {
  vpiHandle handle = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  assert(handle);
  return handle;
}

static int read_int(vpiHandle handle) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(handle, &value);
  assert(!vpi_chk_error(0));
  return value.value.integer;
}

static vpiHandle put(vpiHandle handle, int value, int mode, unsigned delay) {
  s_vpi_value bits = {.format = vpiIntVal, .value.integer = value};
  s_vpi_time time = {.type = vpiSimTime, .low = delay};
  vpiHandle event = vpi_put_value(handle, &bits, delay ? &time : 0, mode);
  s_vpi_error_info error;
  if (vpi_chk_error(&error)) {
    fprintf(stderr, "put failed: %s\n", error.message);
    assert(0);
  }
  return event;
}

static void after(unsigned delay, PLI_INT32 (*callback)(p_cb_data)) {
  s_vpi_time time = {.type = vpiSimTime, .low = delay};
  s_cb_data data = {.reason = cbAfterDelay, .cb_rtn = callback, .time = &time};
  assert(vpi_register_cb(&data));
}

static PLI_INT32 readwrite(p_cb_data data) {
  assert(data->time->low == 15);
  assert(read_int(named("tb.count")) == 2);
  assert(read_int(named("tb.pending")) == 0);
  put(reset, 7, vpiNoDelay, 0);
  vpi_printf("read-write with NBA pending\n");
  return 0;
}

static PLI_INT32 force(p_cb_data data) {
  put(reset, 7, vpiForceFlag, 0);
  assert(read_int(reset) == 7);
  return 0;
}

static PLI_INT32 release(p_cb_data data) {
  put(reset, 0, vpiReleaseFlag, 0);
  assert(read_int(reset) == 4);
  vpi_printf("released reset=4\n");
  return 0;
}

static PLI_INT32 part(p_cb_data data) {
  vpiHandle ports = vpi_iterate(vpiPort, named("tb.selection"));
  assert(ports);
  vpiHandle port = vpi_scan(ports);
  assert(port);
  vpiHandle select = vpi_handle(vpiHighConn, port);
  assert(select && vpi_get(vpiType, select) == vpiPartSelect);
  put(select, 3, vpiNoDelay, 0);
  assert(read_int(reset) == 7);
  vpi_printf("part-select reset=7\n");
  return 0;
}

static PLI_INT32 inertial(p_cb_data data) {
  assert(put(reset, 7, vpiInertialDelay | vpiReturnEvent, 5));
  assert(read_int(reset) == 4);
  vpi_printf("inertial enqueued\n");
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  s_vpi_vlog_info args;
  assert(vpi_get_vlog_info(&args));
  reset = named("tb.reset");
  assert(vpi_get(vpiType, reset) == vpiNet);
  for (int i = 0; i < args.argc; ++i) {
    if (!strcmp(args.argv[i], "+startup")) {
      put(named("tb.startup_fail"), 1, vpiNoDelay, 0);
      vpi_printf("startup\n");
    } else if (!strcmp(args.argv[i], "+readwrite")) {
      s_vpi_time time = {.type = vpiSimTime, .low = 15};
      s_cb_data rw = {
          .reason = cbReadWriteSynch, .cb_rtn = readwrite, .time = &time};
      assert(vpi_register_cb(&rw));
    } else if (!strcmp(args.argv[i], "+force")) {
      after(12, force);
      after(18, release);
    } else if (!strcmp(args.argv[i], "+part")) {
      after(12, part);
    } else if (!strcmp(args.argv[i], "+inertial")) {
      after(7, inertial);
    }
  }
  return 0;
}

static void install(void) {
  s_cb_data data = {.reason = cbStartOfSimulation, .cb_rtn = start};
  assert(vpi_register_cb(&data));
}

void (*vlog_startup_routines[])(void) = {install, 0};
