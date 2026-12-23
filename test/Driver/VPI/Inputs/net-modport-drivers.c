#include "sv_vpi_user.h"
#include <stdio.h>

static void show(const char *relation, PLI_INT32 selector, const char *name) {
  vpiHandle net = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  vpiHandle objects = vpi_iterate(selector, net), object;
  while (objects && (object = vpi_scan(objects))) {
    PLI_INT32 type = vpi_get(vpiType, object);
    printf("%s of %s: ", relation, name);
    if (type == vpiContAssign || type == vpiPrimTerm) {
      vpiHandle target =
          vpi_handle(type == vpiContAssign ? vpiLhs : vpiExpr, object);
      printf("%s %s\n", type == vpiContAssign ? "assignment to" : "terminal",
             target ? vpi_get_str(vpiFullName, target) : "none");
    } else {
      s_vpi_value value = {vpiBinStrVal};
      vpi_get_value(object, &value);
      printf("%s %s\n", type == vpiPartSelect ? "part-select" : "other",
             value.value.str);
    }
  }
}

void walk(void) {
  const char *names[] = {"top.first.w", "top.first.v", "top.first.u",
                         "top.second.v", "top.second.w"};
  for (int index = 0; index != 5; ++index) {
    show("driver", vpiDriver, names[index]);
    show("load", vpiLoad, names[index]);
  }
  fflush(stdout);
}
