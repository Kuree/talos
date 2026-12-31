#include "vpi_user.h"

// Each change of a variable of top.a sets the variable of top.b with the same
// index to the new value plus 10.
static vpiHandle from[4], to[4];

static PLI_INT32 change(p_cb_data data) {
  s_vpi_value value = {vpiIntVal};
  int index = (int)(PLI_INT64)data->user_data;
  vpi_get_value(from[index], &value);
  value.value.integer += 10;
  vpi_put_value(to[index], &value, 0, vpiNoDelay);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiSuppressVal};
  vpiHandle a = vpi_handle_by_name((PLI_BYTE8 *)"top.a", 0);
  vpiHandle b = vpi_handle_by_name((PLI_BYTE8 *)"top.b", 0);
  for (PLI_INT64 index = 0; index != 4; ++index) {
    from[index] = vpi_handle_by_index(a, (PLI_INT32)index);
    to[index] = vpi_handle_by_index(b, (PLI_INT32)index);
    s_cb_data callback = {cbValueChange, change, from[index],       &time,
                          &value,        0,      (PLI_BYTE8 *)index};
    vpi_register_cb(&callback);
  }
  return 0;
}

// $add_one(variable)
static PLI_INT32 add_one(PLI_BYTE8 *data) {
  s_vpi_value value = {vpiIntVal};
  vpiHandle arguments = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, 0));
  vpiHandle variable = vpi_scan(arguments);
  vpi_free_object(arguments);
  vpi_get_value(variable, &value);
  value.value.integer += 1;
  vpi_put_value(variable, &value, 0, vpiNoDelay);
  return 0;
}

static void startup(void) {
  static s_vpi_systf_data task = {vpiSysTask, 0, (PLI_BYTE8 *)"$add_one",
                                  add_one};
  vpi_register_systf(&task);
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
