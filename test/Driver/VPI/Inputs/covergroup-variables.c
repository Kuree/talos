#include "sv_vpi_user.h"
#include <stdio.h>

static void variables(const char *name) {
  vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  vpiHandle iterator = scope ? vpi_iterate(vpiVariables, scope) : 0, variable;
  printf("%s", name);
  while (iterator && (variable = vpi_scan(iterator))) {
    printf(" %s=", vpi_get_str(vpiName, variable));
    printf("%s", vpi_get_str(vpiType, variable));
  }
  printf("\n");
}

static void type(const char *name) {
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  printf("%s %s\n", name, object ? vpi_get_str(vpiType, object) : "none");
}

void walk(void) {
  variables("pack::");
  variables("top");
  variables("top.work");
  type("top.several[1]");
  type("top.record.member");
  fflush(stdout);
}
