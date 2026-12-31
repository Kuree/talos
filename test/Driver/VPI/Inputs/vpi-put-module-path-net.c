#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 put(p_cb_data data) {
  (void)data;
  char *names[] = {"top.u.p", "top.u.q", "top.u.r", "top.u.s", "top.u.w",
                   "top.u.x", "top.u.y", "top.u.z", "top.u.b"};
  PLI_INT32 modes[] = {vpiInertialDelay, vpiTransportDelay,
                       vpiPureTransportDelay, vpiNoDelay};
  s_vpi_time delay = {vpiSimTime, 0, 2, 0};
  for (int i = 0; i < 9; ++i) {
    vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0);
    assert(object);
    s_vpi_value value = {vpiIntVal, {.integer = i == 8}};
    vpi_put_value(object, &value, &delay, i == 8 ? vpiNoDelay : modes[i % 4]);
    assert(!vpi_chk_error(0));
  }
  return 0;
}

static void start(void) {
  s_vpi_time time = {vpiSimTime, 0, 22, 0};
  s_cb_data call = {cbAfterDelay, put, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&call));
}

void (*vlog_startup_routines[])(void) = {start, 0};
