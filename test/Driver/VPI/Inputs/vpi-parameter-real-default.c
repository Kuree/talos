#include "sv_vpi_user.h"
#include "vpi_user.h"

void walk(void) {
  vpiHandle parameter = vpi_handle_by_name("top.Z", 0);
  vpiHandle minus = vpi_handle(vpiExpr, parameter);
  vpiHandle operands = vpi_iterate(vpiOperand, minus);
  vpiHandle operand = vpi_scan(operands);
  s_vpi_value value = {vpiRealVal};
  vpi_get_value(operand, &value);
  // CHECK: operator 1 of 1.500000
  vpi_printf("operator %d of %f\n", vpi_get(vpiOpType, minus),
             value.value.real);
  vpi_get_value(parameter, &value);
  // CHECK-NEXT: value -1.500000
  vpi_printf("value %f\n", value.value.real);
}
