#include "sv_vpi_user.h"
#include <stdio.h>

void inspect_wait(void) {
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle processes = vpi_iterate(vpiProcess, top), process;
  while ((process = vpi_scan(processes))) {
    vpiHandle statement = vpi_handle(vpiStmt, process);
    if (!statement || vpi_get(vpiType, statement) != vpiOrderedWait)
      continue;
    vpiHandle conditions = vpi_iterate(vpiCondition, statement), event;
    if (conditions)
      while ((event = vpi_scan(conditions)))
        printf("event=%s\n", vpi_get_str(vpiFullName, event));
    puts("end");
  }
}
