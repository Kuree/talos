#include "sv_vpi_user.h"

#include <stdio.h>

static int integer(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static void describe(vpiHandle high) {
  if (!high) {
    printf("NULL\n");
    return;
  }
  if (vpi_get(vpiType, high) == vpiOperation) {
    printf("Operation = %d, ", integer(high));
    printf("%s\n", vpi_get_str(vpiDecompile, high));
    return;
  }
  printf("%s", vpi_get_str(vpiType, high) + 3);
  printf(" %s = %d indices", vpi_get_str(vpiFullName, high), integer(high));
  vpiHandle iterator = vpi_iterate(vpiIndex, high), index;
  while (iterator && (index = vpi_scan(iterator)))
    printf(" %d", integer(index));
  printf(" parent %s", vpi_get_str(vpiName, vpi_handle(vpiParent, high)));
  printf(", %s", vpi_get_str(vpiDecompile, high));
  vpiHandle member = vpi_handle_by_name("top.state.count", NULL);
  printf("%s\n", vpi_compare_objects(high, member) ? " same" : "");
}

void walk(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle modules = vpi_iterate(vpiModule, top), module;
  while ((module = vpi_scan(modules))) {
    vpiHandle port = vpi_scan(vpi_iterate(vpiPort, module));
    printf("%s: ", vpi_get_str(vpiName, module));
    describe(vpi_handle(vpiHighConn, port));
  }
  fflush(stdout);
}
