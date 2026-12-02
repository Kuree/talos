// Forces $root.native_eval_inline_finish_vpi_force.f to 9 at the start of
// simulation. An active force keeps the generated schedule on its transient
// handoff route, where the runtime scheduler calls the eval coordinator.
#include "vpi_user.h"

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle handle = vpi_handle_by_name(
      (PLI_BYTE8 *)"$root.native_eval_inline_finish_vpi_force.f", 0);
  if (!handle)
    return 1;
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 9;
  vpi_put_value(handle, &value, 0, vpiForceFlag);
  return 0;
}

static void boot(void) {
  s_cb_data callback = {0};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = start;
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {boot, 0};
