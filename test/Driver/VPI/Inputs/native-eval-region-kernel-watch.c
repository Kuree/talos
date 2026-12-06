#include "vpi_user.h"

// Watch top.y from 20 on.
static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("cb y=%d at %u\n", data->value->value.integer, data->time->low);
  return 0;
}

static PLI_INT32 subscribe(p_cb_data data) {
  (void)data;
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, changed,
                        vpi_handle_by_name("top.y", 0), &time, &value};
  vpi_register_cb(&callback);
  vpi_printf("watching y\n");
  return 0;
}

static void start(void) {
  s_vpi_time time = {vpiSimTime, 0, 20, 0};
  s_cb_data callback = {cbAfterDelay, subscribe, 0, &time};
  vpi_free_object(vpi_register_cb(&callback));
}

void (*vlog_startup_routines[])(void) = {start, 0};
