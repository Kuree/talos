#include "vpi_user.h"

static PLI_INT32 end_compile(p_cb_data callback) {
  vpiHandle object = vpi_handle_by_name("vpi_top.value", 0);
  if (!object) {
    vpi_printf("startup lookup failed for vpi_top.value\n");
    return 0;
  }

  s_vpi_value value = {vpiIntVal};
  value.value.integer = 1;
  vpi_put_value(object, &value, 0, vpiNoDelay);
  value.value.integer = 0;
  vpi_get_value(object, &value);
  vpi_release_handle(object);
  vpi_printf("startup first value=%d\n", value.value.integer);
  return 0;
}

static void startup(void) {
  static s_cb_data callback = {cbEndOfCompile, end_compile};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
