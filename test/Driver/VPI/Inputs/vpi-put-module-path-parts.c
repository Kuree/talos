#include "vpi_user.h"
#include <assert.h>

static char *names[] = {"top.w4",  "top.v4",   "top.w70",
                        "top.v70", "top.w130", "top.v130"};

static PLI_INT32 put_bit(p_cb_data data) {
  (void)data;
  for (int i = 0; i < 6; ++i) {
    vpiHandle net = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0);
    assert(net);
    vpiHandle bit = vpi_handle_by_index(net, 0);
    assert(bit);
    s_vpi_value value = {vpiScalarVal, {.scalar = vpi1}};
    vpi_put_value(bit, &value, 0, vpiNoDelay);
    assert(!vpi_chk_error(0));
  }
  return 0;
}

static PLI_INT32 put_all(p_cb_data data) {
  (void)data;
  char digits[131];
  for (int i = 0; i < 130; ++i)
    digits[i] = 'x';
  digits[130] = 0;
  for (int i = 0; i < 6; ++i) {
    vpiHandle net = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0);
    assert(net);
    s_vpi_value value = {vpiBinStrVal,
                         {.str = digits + 130 - vpi_get(vpiSize, net)}};
    vpi_put_value(net, &value, 0, vpiNoDelay);
    assert(!vpi_chk_error(0));
  }
  return 0;
}

static void start(void) {
  PLI_INT32 (*calls[])(p_cb_data) = {put_bit, put_all};
  for (int i = 0; i < 2; ++i) {
    s_vpi_time time = {vpiSimTime, 0, i ? 32 : 22, 0};
    s_cb_data call = {cbAfterDelay, calls[i], 0, &time, 0, 0, 0};
    assert(vpi_register_cb(&call));
  }
}

void (*vlog_startup_routines[])(void) = {start, 0};
