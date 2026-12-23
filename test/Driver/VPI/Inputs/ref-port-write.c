#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("change %s %s\n", data->user_data, data->value->value.str);
  return 0;
}

static void check(const char *what) {
  s_vpi_error_info info;
  if (vpi_chk_error(&info))
    vpi_printf("%s: %s\n", what, info.message);
}

void put_ports(void) {
  static const char *const names[] = {"top.element.p", "top.member.nested.a",
                                      "top.variable.nested.a"};
  static s_vpi_value format = {vpiDecStrVal};
  static s_vpi_time none = {vpiSuppressTime};
  for (int index = 0; index < 3; ++index) {
    vpiHandle port = vpi_handle_by_name((PLI_BYTE8 *)names[index], 0);
    vpi_printf("%s %s\n", names[index],
               port ? vpi_get_str(vpiType, port) : "none");
    s_cb_data callback = {cbValueChange, changed, port, &none,
                          &format,       0,       (PLI_BYTE8 *)names[index]};
    vpi_register_cb(&callback);
    check("vpi_register_cb");
    s_vpi_value value = {vpiIntVal};
    value.value.integer = 10 + index;
    s_vpi_time delay = {vpiSimTime, 0, index};
    vpi_put_value(port, &value, &delay, index ? vpiInertialDelay : vpiNoDelay);
    check("vpi_put_value");
  }
}

void put_select(void) {
  vpiHandle block = vpi_handle_by_name((PLI_BYTE8 *)"top.statements", 0);
  vpiHandle statements = vpi_iterate(vpiStmt, block);
  vpiHandle select = vpi_handle(vpiLhs, vpi_scan(statements));
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 42;
  vpi_put_value(select, &value, 0, vpiNoDelay);
  s_vpi_error_info info;
  vpi_printf("put %s: %s\n", "list[index]",
             vpi_chk_error(&info) ? info.message : "ok");
}
