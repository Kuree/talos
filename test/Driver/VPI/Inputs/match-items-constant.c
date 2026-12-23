#include "sv_vpi_user.h"
#include <stdio.h>

void walk(void) {
  vpiHandle sequence = vpi_handle_by_name("top.s", 0);
  vpiHandle delay = vpi_handle(vpiExpr, sequence);
  printf("%s cycle delay %d\n", vpi_get_str(vpiType, delay),
             vpi_get(vpiOpType, delay) == vpiCycleDelayOp);
  vpiHandle operand, operands = vpi_iterate(vpiOperand, delay);
  while (operands && (operand = vpi_scan(operands))) {
    int items = 0;
    vpiHandle iterator = vpi_iterate(vpiMatchItem, operand);
    while (iterator && vpi_scan(iterator))
      ++items;
    s_vpi_value value = {.format = vpiIntVal};
    if (vpi_get(vpiType, operand) == vpiConstant)
      vpi_get_value(operand, &value);
    printf("%s value %d items %d\n", vpi_get_str(vpiType, operand),
               (int)value.value.integer, items);
  }
  fflush(stdout);
}
