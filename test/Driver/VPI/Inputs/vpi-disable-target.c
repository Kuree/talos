#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_disables(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle processes = vpi_iterate(vpiProcess, top), process;
  while ((process = vpi_scan(processes))) {
    vpiHandle body = vpi_handle(vpiStmt, process);
    if (!body || vpi_get(vpiType, body) != vpiBegin)
      continue;
    vpiHandle statements = vpi_iterate(vpiStmt, body), statement;
    while ((statement = vpi_scan(statements))) {
      if (vpi_get(vpiType, statement) != vpiDisable)
        continue;
      vpiHandle target = vpi_handle(vpiExpr, statement);
      if (!target) {
        puts("target=none");
        continue;
      }
      printf("target=%s", vpi_get_str(vpiType, target));
      const char *path = vpi_get_str(vpiFullName, target);
      printf(" %s", path ? path : "missing name");
      vpiHandle named = path ? vpi_handle_by_name(path, NULL) : NULL;
      printf(" same=%d\n", named && vpi_compare_objects(target, named));
    }
  }
}
