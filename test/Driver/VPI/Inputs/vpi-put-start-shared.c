// Client for vpi-put-start-shared.sv.
#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("change %s=%s\n", vpi_get_str(vpiName, data->obj),
             data->value->value.str);
  return 0;
}

static void watch(char *name) {
  s_vpi_time time = {vpiSuppressTime, 0, 0, 0};
  s_vpi_value value = {vpiHexStrVal, {0}};
  s_cb_data callback = {cbValueChange, changed, vpi_handle_by_name(name, 0),
                        &time, &value, 0, 0};
  assert(vpi_register_cb(&callback));
}

static void put(char *name, char *text) {
  s_vpi_value value = {vpiBinStrVal, {text}};
  vpi_put_value(vpi_handle_by_name(name, 0), &value, 0, vpiNoDelay);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 start(p_cb_data unused) {
  put("top.early", "110"); // before anything else asks for the state
  put("top.port", "1001");
  watch("top.data");
  watch("top.unk");
  watch("top.init");
  put("top.data", "101");
  put("top.unk", "zzzzzzzz");
  put("top.init", "111");
  put("top.comb", "1100011");
  put("top.count", "101000");
  put("top.clk", "1");
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
