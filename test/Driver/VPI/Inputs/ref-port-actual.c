#include "sv_vpi_user.h"
#include <stdio.h>

static void ports(const char *name) {
  vpiHandle module = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  vpiHandle iterator = module ? vpi_iterate(vpiPort, module) : 0, port;
  while (iterator && (port = vpi_scan(iterator))) {
    vpiHandle low = vpi_handle(vpiLowConn, port);
    vpiHandle actual = low ? vpi_handle(vpiActual, low) : 0;
    printf("%s.%s:", name, vpi_get_str(vpiName, port));
    if (!actual) {
      printf(" none\n");
      continue;
    }
    s_vpi_value value = {vpiDecStrVal};
    printf(" %s", vpi_get_str(vpiType, actual));
    printf(" %s", vpi_get_str(vpiFullName, actual));
    vpi_get_value(actual, &value);
    printf(" %s\n", value.value.str);
  }
}

void walk(void) {
  ports("top.element");
  ports("top.element.nested");
  ports("top.member");
  ports("top.member.nested");
  ports("top.variable");
  ports("top.variable.nested");
  fflush(stdout);
}
