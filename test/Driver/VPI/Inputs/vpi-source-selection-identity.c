#include "sv_vpi_user.h"
#include <stdio.h>
#include <string.h>

static int value(vpiHandle handle) {
  s_vpi_value result = {.format = vpiIntVal};
  vpi_get_value(handle, &result);
  return result.value.integer;
}

static void inspect(vpiHandle scope, const char *name) {
  vpiHandle assignments = vpi_iterate(vpiContAssign, scope);
  for (vpiHandle assignment; (assignment = vpi_scan(assignments));) {
    vpiHandle lhs = vpi_handle(vpiLhs, assignment);
    const char *lhs_name = lhs ? vpi_get_str(vpiName, lhs) : NULL;
    if (!lhs_name || strcmp(lhs_name, name))
      continue;
    vpiHandle select = vpi_handle(vpiRhs, assignment);
    if (!select)
      break;
    printf("%s %s", name, vpi_get_str(vpiType, select));
    const char *local = vpi_get_str(vpiName, select);
    printf(" %s", local ? local : "null");
    const char *full = vpi_get_str(vpiFullName, select);
    printf(" %s", full ? full : "null");
    printf(" index=%d constant=%d value=%d\n",
           value(vpi_handle(vpiIndex, select)),
           vpi_get(vpiConstantSelect, select), value(select));
    return;
  }
  printf("%s unavailable\n", name);
}

void inspect_selects(void) {
  vpiHandle scope = vpi_handle_by_name("top", NULL);
  inspect(scope, "dynamic_up");
  inspect(scope, "constant_down");
  inspect(scope, "param_bit");
}
