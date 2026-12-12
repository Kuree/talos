#include "vpi_user.h"
#include <stdio.h>

static vpiHandle a, b, peer;

static PLI_INT32 changed(p_cb_data cb) {
  if (!peer) {
    peer = cb->obj == a ? b : a;
    s_vpi_value value = {.format = vpiIntVal};
    vpi_get_value(peer, &value);
    printf("%u first %d peer %d\n", cb->time->low, cb->value->value.integer,
           value.value.integer);
    value.value.integer = 0;
    vpi_put_value(peer, &value, NULL, vpiNoDelay);
  } else if (cb->obj == peer) {
    printf("%u peer %d\n", cb->time->low, cb->value->value.integer);
  }
  return 0;
}

static PLI_INT32 setup(p_cb_data cb) {
  static s_vpi_time now = {.type = vpiSimTime};
  static s_vpi_value value = {.format = vpiIntVal};
  a = vpi_handle_by_name("top.a", NULL);
  b = vpi_handle_by_name("top.b", NULL);
  s_cb_data watch = {.reason = cbValueChange,
                     .cb_rtn = changed,
                     .obj = a,
                     .time = &now,
                     .value = &value};
  vpi_register_cb(&watch);
  watch.obj = b;
  vpi_register_cb(&watch);
  return 0;
}

static void startup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = setup};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
