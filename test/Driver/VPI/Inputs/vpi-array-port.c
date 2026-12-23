#include "sv_vpi_user.h"
#include <stdio.h>

static void show(const char *what, vpiHandle object) {
  if (!object) {
    printf("%s none\n", what);
    return;
  }
  printf("%s %s", what, vpi_get_str(vpiType, object));
  printf(" %s", vpi_get_str(vpiFullName, object));
  printf(" arraytype=%d size=%d\n", vpi_get(vpiArrayType, object),
         vpi_get(vpiSize, object));
}

void probe(void) {
  static const char *names[] = {"top.q",   "top.u.q", "top.u.v.q", "top.a",
                                "top.u.a", "top.o",   "top.w.o"};
  for (unsigned i = 0; i != sizeof(names) / sizeof(names[0]); ++i)
    show("name", vpi_handle_by_name((PLI_BYTE8 *)names[i], NULL));
  vpiHandle ports = vpi_iterate(
      vpiPort, vpi_handle_by_name((PLI_BYTE8 *)"top.u", NULL));
  for (vpiHandle port; ports && (port = vpi_scan(ports));) {
    printf("port %s\n", vpi_get_str(vpiName, port));
    show("  high", vpi_handle(vpiHighConn, port));
    show("  low", vpi_handle(vpiLowConn, port));
  }
}
