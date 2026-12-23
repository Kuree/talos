#include "sv_vpi_user.h"
#include <stdio.h>

static void show(const char *label, vpiHandle net) {
  s_vpi_value value = {vpiBinStrVal};
  vpi_get_value(net, &value);
  printf(" %s %s=%s", label, vpi_get_str(vpiFullName, net), value.value.str);
}

void walk(void) {
  const char *names[] = {"top.one", "top.both", "top.renamed", "top.chain"};
  for (int index = 0; index != 4; ++index) {
    vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)names[index], NULL);
    vpiHandle ports = vpi_iterate(vpiPort, scope), port;
    while (ports && (port = vpi_scan(ports))) {
      printf("%s", vpi_get_str(vpiName, port));
      show("low", vpi_handle(vpiLowConn, port));
      show("high", vpi_handle(vpiHighConn, port));
      printf("\n");
    }
  }
  fflush(stdout);
}
