#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_loops(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle process = vpi_scan(vpi_iterate(vpiProcess, top));
  vpiHandle statements = vpi_iterate(vpiStmt, vpi_handle(vpiStmt, process));
  vpiHandle locals[2] = {NULL, NULL};
  vpiHandle statement;
  int count = 0;
  while ((statement = vpi_scan(statements))) {
    if (vpi_get(vpiType, statement) != vpiFor || count == 2)
      continue;
    vpiHandle condition = vpi_handle(vpiCondition, statement);
    if (!condition) {
      puts("missing condition");
      continue;
    }
    const char *spelling = vpi_get_str(vpiDecompile, condition);
    puts(spelling ? spelling : "missing condition spelling");
    vpiHandle operands = vpi_iterate(vpiOperand, condition);
    if (operands) {
      locals[count++] = vpi_scan(operands);
      vpi_free_object(operands);
    }
  }
  printf("distinct=%d\n", count == 2 && locals[0] && locals[1] &&
                             !vpi_compare_objects(locals[0], locals[1]));
}
