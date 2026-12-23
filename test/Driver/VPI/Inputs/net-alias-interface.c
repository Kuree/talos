#include "sv_vpi_user.h"
#include <stdio.h>

static void show(const char *label, vpiHandle object) {
  printf(" %s %s", label, object ? vpi_get_str(vpiFullName, object) : "none");
}

void walk(void) {
  const char *names[] = {"top.first", "top.more[1]", "top.first.block"};
  for (int index = 0; index != 3; ++index) {
    vpiHandle scope = vpi_handle_by_name((PLI_BYTE8 *)names[index], NULL);
    vpiHandle statements = vpi_iterate(vpiAliasStmt, scope), statement;
    while (statements && (statement = vpi_scan(statements))) {
      printf("alias");
      show("lhs", vpi_handle(vpiLhs, statement));
      show("rhs", vpi_handle(vpiRhs, statement));
      show("instance", vpi_handle(vpiInstance, statement));
      printf("\n");
    }
  }
  fflush(stdout);
}
