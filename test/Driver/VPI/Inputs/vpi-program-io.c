#include "sv_vpi_user.h"

#include <stdio.h>

void inspect_program(void) {
  vpiHandle program = vpi_handle_by_name("top.watch", NULL);
  vpiHandle io = vpi_iterate(vpiIODecl, program);
  vpiHandle clock = vpi_scan(io);
  printf("program %s", vpi_get_str(vpiDefName, program));
  if (clock) {
    printf(" %s direction=%d", vpi_get_str(vpiName, clock),
           vpi_get(vpiDirection, clock));
    vpiHandle pin = vpi_handle(vpiExpr, clock);
    printf(" expr=%s", pin ? vpi_get_str(vpiFullName, pin) : "null");
    if (pin)
      vpi_free_object(pin);
    vpi_free_object(clock);
    vpi_scan(io);
  }
  puts("");
  vpi_free_object(program);
}
