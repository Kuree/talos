#include "sv_vpi_user.h"

#include <stdio.h>

void inspect_implementation(const char *path) {
  vpiHandle iface = vpi_handle_by_name((PLI_BYTE8 *)path, NULL);
  vpiHandle decls = vpi_iterate(vpiInterfaceTfDecl, iface);
  vpiHandle decl = vpi_scan(decls);
  printf("%s", path);
  if (decl) {
    printf(" access=%d", vpi_get(vpiAccessType, decl));
    vpiHandle tasks = vpi_iterate(vpiTask, decl);
    vpiHandle task;
    while ((task = vpi_scan(tasks))) {
      printf(" %s", vpi_get_str(vpiFullName, task));
      vpi_free_object(task);
    }
    vpi_free_object(decl);
    vpi_scan(decls);
  }
  puts("");
  vpi_free_object(iface);
}
