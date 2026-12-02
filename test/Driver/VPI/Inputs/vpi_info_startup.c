#include "vpi_user.h"

static PLI_INT32 startupStatus;
static PLI_INT32 startupArgc;
static char startupLast[64];
static int startupLookupRefused;

static void copyText(char *destination, const char *source) {
  int index = 0;
  for (; source && source[index] && index != 63; ++index)
    destination[index] = source[index];
  destination[index] = 0;
}

static PLI_INT32 report(p_cb_data callback) {
  (void)callback;
  vpi_printf("startup info=%d argc=%d last=%s lookup-refused=%d\n",
             startupStatus, startupArgc, startupLast, startupLookupRefused);
  return 0;
}

static void startup(void) {
  s_vpi_vlog_info info;
  startupStatus = vpi_get_vlog_info(&info);
  if (startupStatus) {
    startupArgc = info.argc;
    copyText(startupLast, info.argc > 0 ? info.argv[info.argc - 1] : 0);
  }
  // The extension covers vpi_get_vlog_info alone: model access still waits
  // for cbEndOfCompile.
  startupLookupRefused = vpi_handle_by_name("top", 0) == 0;
  static s_cb_data callback = {cbEndOfCompile, report};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
