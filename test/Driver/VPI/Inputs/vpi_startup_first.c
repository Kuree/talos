#include "vpi_user.h"

static PLI_INT32 end_compile(p_cb_data callback) {
  vpi_printf("startup first\n");
  return 0;
}

static void startup(void) {
  static s_cb_data callback = {cbEndOfCompile, end_compile};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
