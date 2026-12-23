#include "sv_vpi_user.h"
#include <stdio.h>

static const char *typeOf(vpiHandle object) {
  return object ? vpi_get_str(vpiType, object) : "none";
}

void ports(void) {
  static const char *const names[] = {"top.whole", "top.part"};
  for (int index = 0; index < 2; ++index) {
    vpiHandle module = vpi_handle_by_name((PLI_BYTE8 *)names[index], 0);
    vpiHandle iterator = vpi_iterate(vpiPort, module), port;
    while (iterator && (port = vpi_scan(iterator))) {
      vpi_printf("%s %d", names[index], vpi_get(vpiPortIndex, port));
      vpi_printf(" %s dir %d", vpi_get_str(vpiName, port),
                 vpi_get(vpiDirection, port));
      vpi_printf(" low %s", typeOf(vpi_handle(vpiLowConn, port)));
      vpi_printf(" high %s\n", typeOf(vpi_handle(vpiHighConn, port)));
    }
  }
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)"top.part.row[0]", 0), &value);
  vpi_printf("row[0] = %d\n", value.value.integer);
}
