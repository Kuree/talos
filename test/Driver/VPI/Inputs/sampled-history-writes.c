#include <stdlib.h>
#include <string.h>

#include "vpi_user.h"

typedef struct {
  char *name;
  int value;
  int changes;
} request;

static request *make_request(const char *name, int value, int changes) {
  request *result = (request *)malloc(sizeof(request));
  result->name = strdup(name);
  result->value = value;
  result->changes = changes;
  return result;
}

static PLI_INT32 put(p_cb_data data) {
  request *next = (request *)data->user_data;
  s_vpi_value value = {vpiIntVal, {0}};
  if (--next->changes != 0)
    return 0;
  value.value.integer = next->value;
  vpi_put_value(vpi_handle_by_name(next->name, NULL), &value, NULL, vpiNoDelay);
  return 0;
}

// Writes `value` to the variable `name` in the callback `reason` of the time
// step after `delay`.
void put_after(const char *name, int value, int delay, int reason) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_cb_data data;
  memset(&data, 0, sizeof data);
  time.low = delay;
  data.reason = reason;
  data.cb_rtn = put;
  data.time = &time;
  data.user_data = (PLI_BYTE8 *)make_request(name, value, 1);
  vpi_register_cb(&data);
}

// Writes `value` to `name` when `clock` changes for the `changes`-th time.
void put_at_change(const char *clock, const char *name, int value,
                   int changes) {
  s_vpi_time time = {vpiSuppressTime, 0, 0, 0};
  s_vpi_value form = {vpiSuppressVal, {0}};
  s_cb_data data;
  memset(&data, 0, sizeof data);
  data.reason = cbValueChange;
  data.cb_rtn = put;
  data.obj = vpi_handle_by_name((PLI_BYTE8 *)clock, NULL);
  data.time = &time;
  data.value = &form;
  data.user_data = (PLI_BYTE8 *)make_request(name, value, changes);
  vpi_register_cb(&data);
}
