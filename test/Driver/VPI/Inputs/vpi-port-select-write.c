#include "vpi_user.h"

static void put(const char *instance, int type, const char *bits,
                const char *root, const char *label) {
  vpiHandle child = vpi_handle_by_name((char *)instance, 0);
  vpiHandle ports = vpi_iterate(vpiPort, child);
  vpiHandle port = vpi_scan(ports);
  vpiHandle select = vpi_handle(vpiHighConn, port);
  vpiHandle object = vpi_handle_by_name((char *)root, 0);
  if (!select || vpi_get(vpiType, select) != type || !object) {
    vpi_printf("%s: missing handle or wrong select type\n", label);
  } else {
    s_vpi_value value = {.format = vpiBinStrVal, .value.str = (char *)bits};
    vpi_put_value(select, &value, 0, vpiNoDelay);
    s_vpi_error_info error;
    if (vpi_chk_error(&error))
      vpi_printf("%s: %s\n", label, error.message);
    else {
      vpi_get_value(object, &value);
      vpi_printf("%s: %s\n", label, value.value.str);
    }
  }
  vpi_release_handle(object);
  vpi_release_handle(select);
  vpi_release_handle(port);
  vpi_release_handle(ports);
  vpi_release_handle(child);
}

static PLI_INT32 write_selects(p_cb_data callback) {
  put("tb.var_part", vpiPartSelect, "1011", "tb.r", "variable part-select");
  put("tb.upper_view.net_bit", vpiNetBit, "1", "tb.w", "net bit-select");
  put("tb.net_part", vpiPartSelect, "1111", "tb.w", "net part-select");
  put("tb.indexed_part", vpiIndexedPartSelect, "0101", "tb.r",
      "indexed part-select");
  put("tb.var_bit", vpiRegBit, "1", "tb.r", "variable bit-select");
  return 0;
}

static void start(void) {
  s_vpi_time time = {.type = vpiSimTime, .low = 2};
  s_cb_data callback = {.reason = cbAfterDelay,
                        .cb_rtn = write_selects,
                        .time = &time};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {start, 0};
