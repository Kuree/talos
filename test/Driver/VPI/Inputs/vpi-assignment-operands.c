#include "sv_vpi_user.h"
#include <stdio.h>

static const char *name(vpiHandle object) {
  return object ? vpi_get_str(vpiName, object) : "none";
}

void inspect_assignments(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle processes = vpi_iterate(vpiProcess, top);
  vpiHandle process = vpi_scan(processes);
  vpiHandle statements = vpi_iterate(vpiStmt, vpi_handle(vpiStmt, process));
  vpiHandle statement;
  while ((statement = vpi_scan(statements))) {
    int kind = vpi_get(vpiType, statement);
    if (kind == vpiAssignment && vpi_get(vpiOpType, statement) == vpiAddOp) {
      vpiHandle rhs = vpi_handle(vpiRhs, statement);
      if (!rhs) {
        puts("compound rhs=none");
        continue;
      }
      s_vpi_value value = {.format = vpiIntVal};
      vpi_get_value(rhs, &value);
      printf("compound rhs=%d\n", value.value.integer);
    } else if (kind == vpiAssignStmt || kind == vpiDeassign ||
               kind == vpiForce || kind == vpiRelease) {
      printf("%s", vpi_get_str(vpiType, statement));
      printf(" lhs=%s", name(vpi_handle(vpiLhs, statement)));
      printf(" rhs=%s\n", name(vpi_handle(vpiRhs, statement)));
    }
  }
}
