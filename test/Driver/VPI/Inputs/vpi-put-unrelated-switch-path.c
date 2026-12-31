#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 put_other(p_cb_data cb) {
  (void)cb;
  vpiHandle net = vpi_handle_by_name((PLI_BYTE8 *)"top.other", 0);
  assert(net);
  vpiHandle bit = vpi_handle_by_index(net, 0);
  assert(bit);
  s_vpi_value value = {vpiScalarVal, {.scalar = vpi1}};
  vpi_put_value(bit, &value, 0, vpiNoDelay);
  assert(!vpi_chk_error(0));
  return 0;
}

static void start(void) {
  s_vpi_time time = {vpiSimTime, 0, 12, 0};
  s_cb_data cb = {cbAfterDelay, put_other, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&cb));
}

void (*vlog_startup_routines[])(void) = {start, 0};
