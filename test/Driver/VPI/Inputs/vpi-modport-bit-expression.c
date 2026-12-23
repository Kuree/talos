#include "sv_vpi_user.h"

#include <stdio.h>

void walk(void) {
  vpiHandle interface = vpi_handle_by_name("top.i", NULL);
  vpiHandle modport = vpi_scan(vpi_iterate(vpiModport, interface));
  vpiHandle ports = vpi_iterate(vpiIODecl, modport), port;
  while ((port = vpi_scan(ports))) {
    printf("%s: ", vpi_get_str(vpiName, port));
    vpiHandle expression = vpi_handle(vpiExpr, port);
    if (!expression) {
      printf("NULL\n");
      continue;
    }
    s_vpi_value value = {vpiIntVal};
    vpi_get_value(expression, &value);
    printf("%d bits = %d, ", vpi_get(vpiSize, expression),
           value.value.integer);
    printf("%s\n", vpi_get_str(vpiDecompile, expression));
  }
  fflush(stdout);
}
