#include "vpi_user.h"
#include <assert.h>
#include <string.h>

static vpiHandle reset;

static PLI_INT32 before_nba(p_cb_data callback) {
  s_vpi_value value = {.format = vpiScalarVal};
  vpi_get_value(reset, &value);
  assert(value.value.scalar == vpi1);
  vpi_printf("observer read the put at %u\n", callback->time->low);
  return 0;
}

static PLI_INT32 observe(p_cb_data callback) {
  s_vpi_time time = {.type = vpiSimTime, .low = 5};
  s_cb_data lease = {.reason = cbNBASynch, .cb_rtn = before_nba, .time = &time};
  assert(vpi_register_cb(&lease));
  return 0;
}

static PLI_INT32 write_reset(p_cb_data callback) {
  s_vpi_value value = {.format = vpiScalarVal, .value.scalar = vpi1};
  vpi_put_value(reset, &value, 0, vpiNoDelay);
  assert(!vpi_chk_error(0));
  return 0;
}

static PLI_INT32 start(p_cb_data callback) {
  reset = vpi_handle_by_name("tb.reset", 0);
  assert(reset);

  s_vpi_vlog_info arguments;
  assert(vpi_get_vlog_info(&arguments));
  for (int i = 1; i < arguments.argc; ++i) {
    if (!strcmp(arguments.argv[i], "+observe")) {
      s_vpi_time time = {.type = vpiSimTime, .low = 8};
      s_cb_data lease = {.reason = cbAfterDelay, .cb_rtn = observe, .time = &time};
      assert(vpi_register_cb(&lease));
    }
  }

  s_vpi_time time = {.type = vpiSimTime, .low = 12};
  s_cb_data write = {.reason = cbAfterDelay, .cb_rtn = write_reset, .time = &time};
  assert(vpi_register_cb(&write));
  return 0;
}

static void install(void) {
  s_cb_data start_of_simulation = {.reason = cbStartOfSimulation,
                                   .cb_rtn = start};
  assert(vpi_register_cb(&start_of_simulation));
}

void (*vlog_startup_routines[])(void) = {install, 0};
