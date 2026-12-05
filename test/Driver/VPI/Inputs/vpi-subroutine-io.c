#include "sv_vpi_user.h"

#include <stdio.h>

void inspect_formals(void) {
  vpiHandle task = vpi_handle_by_name("top.drive", NULL);
  vpiHandle arguments = vpi_iterate(vpiIODecl, task);
  vpiHandle io;
  while ((io = vpi_scan(arguments))) {
    printf("%s direction=%d", vpi_get_str(vpiName, io),
           vpi_get(vpiDirection, io));
    vpiHandle owner = vpi_handle(vpiTaskFunc, io);
    vpiHandle expr = vpi_handle(vpiExpr, io);
    printf(" owner=%d", owner && vpi_compare_objects(owner, task));
    printf(" expr=%s\n", expr ? vpi_get_str(vpiType, expr) : "null");
    if (owner)
      vpi_free_object(owner);
    if (expr)
      vpi_free_object(expr);
    vpi_free_object(io);
  }
  vpi_free_object(task);
}
