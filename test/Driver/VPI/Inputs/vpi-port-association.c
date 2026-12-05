#include "vpi_user.h"
#include <stdio.h>

static void printConnection(const char *side, vpiHandle port, int relation) {
  vpiHandle target = vpi_handle(relation, port);
  if (!target) {
    printf(" %s=null:-", side);
    return;
  }
  s_vpi_value value = {.format = vpiBinStrVal};
  printf(" %s=%s:", side, vpi_get_str(vpiType, target));
  vpi_get_value(target, &value);
  printf("%s", value.value.str);
  vpi_free_object(target);
}

void inspect_port(const char *path) {
  vpiHandle module = vpi_handle_by_name((PLI_BYTE8 *)path, NULL);
  vpiHandle ports = vpi_iterate(vpiPort, module);
  vpiHandle port;
  while ((port = vpi_scan(ports))) {
    printf("%s %s", path, vpi_get_str(vpiName, port));
    printf(" explicit=%d byname=%d", vpi_get(vpiExplicitName, port),
           vpi_get(vpiConnByName, port));
    printConnection("high", port, vpiHighConn);
    printConnection("low", port, vpiLowConn);
    puts("");
    vpi_free_object(port);
  }
  vpi_free_object(module);
}
