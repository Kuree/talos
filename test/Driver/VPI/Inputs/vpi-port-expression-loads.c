#include "vpi_user.h"
#include <stdio.h>

static int portCount(vpiHandle net, int relation) {
  int count = 0;
  vpiHandle iterator = vpi_iterate(relation, net);
  for (vpiHandle item; iterator && (item = vpi_scan(iterator));) {
    if (vpi_get(vpiType, item) == vpiPort) {
      ++count;
      if (relation == vpiLoad) {
        vpiHandle high = vpi_handle(vpiHighConn, item);
        vpiHandle operands = vpi_iterate(vpiOperand, high);
        vpiHandle operand = vpi_scan(operands);
        printf("input load logical_not=%d operand=%s\n",
               vpi_get(vpiOpType, high) == vpiNotOp,
               vpi_get_str(vpiName, operand));
        vpi_free_object(operand);
        vpi_free_object(operands);
        vpi_free_object(high);
      }
    }
    vpi_free_object(item);
  }
  return count;
}

void inspect_connectivity(void) {
  vpiHandle input = vpi_handle_by_name("top.input_net", NULL);
  int loads = portCount(input, vpiLoad);
  printf("input port loads=%d uses=%d\n", loads, portCount(input, vpiUse));
  vpi_free_object(input);
  vpiHandle output = vpi_handle_by_name("top.output_net", NULL);
  printf("output port drivers=%d\n", portCount(output, vpiDriver));
  vpi_free_object(output);
}
